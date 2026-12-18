//! T-IR reader for product replay, matching the C++ bundle model reader.

use crate::common::SourceLocation;
use crate::expression::TypedExpression;
use crate::tir::{
    TIREquation, TIRHistoryGuard, TIRInitialValue, TIRModule, TIRProperty, TIRSequence,
    TIRSequenceTerm, TIRSequenceTransition,
};
use q3aformal_four_state::PackedValue;
use q3aformal_json::JsonValue;

/// Reads T-IR versions 0.3, 0.4, and 0.5 for replay and bundle verification.
///
/// This intentionally mirrors the current C++ replay reader: it reconstructs
/// properties, source locations, history guards, equations, and 0.5 initial
/// values. It does not deserialize elaboration-only parameter metadata or
/// development-only four-state annotations that the C++ reader also omits.
pub fn parse_tir_model_for_replay(content: &str) -> Result<TIRModule, String> {
    let root = q3aformal_json::parse(content).map_err(|error| error.to_string())?;
    let schema_version = field(&root, "schema_version")?.string()?.to_owned();
    if !matches!(
        schema_version.as_str(),
        "Q3A-TIR-0.3" | "Q3A-TIR-0.4" | "Q3A-TIR-0.5"
    ) {
        return Err("bundle T-IR schema is unsupported for replay".to_owned());
    }

    let mut module = TIRModule {
        schema_version: schema_version.clone(),
        semantic_profile: field(&root, "semantic_profile")?.string()?.to_owned(),
        input_hash: field(&root, "input_sha256")?.string()?.to_owned(),
        name: field(&root, "top_module")?.string()?.to_owned(),
        ..TIRModule::default()
    };

    for signal_value in field(&root, "signals")?.array()? {
        module.signals.push(crate::tir::TIRSignal {
            name: field(signal_value, "name")?.string()?.to_owned(),
            width: field(signal_value, "width")?.number()?,
            is_signed: field(signal_value, "signed")?.boolean()?,
            role: field(signal_value, "role")?.string()?.to_owned(),
            location: parse_source_location(field(signal_value, "source")?)?,
            ..crate::tir::TIRSignal::default()
        });
    }

    for clock in field(&root, "clocks")?.array()? {
        module.clocks.push(clock.string()?.to_owned());
    }

    for guard_value in field(&root, "history_guards")?.array()? {
        let mut guard = TIRHistoryGuard {
            clock: field(guard_value, "clock")?.string()?.to_owned(),
            delay: field(guard_value, "delay")?.number()?,
            valid_signal: field(guard_value, "valid_signal")?.string()?.to_owned(),
            ..TIRHistoryGuard::default()
        };
        if schema_version == "Q3A-TIR-0.5"
            && (field(guard_value, "initially_valid")?.boolean()?
                || field(guard_value, "state_chain_initial_value")?.string()? != "0"
                || field(guard_value, "valid_after_samples")?.number()? != guard.delay
                || field(guard_value, "reset_behavior")?.string()? != "retains_across_reset")
        {
            return Err("unsupported sampled-history initialization or reset metadata".to_owned());
        }
        for state in field(guard_value, "state_chain")?.array()? {
            guard.state_chain.push(state.string()?.to_owned());
        }
        module.history_guards.push(guard);
    }

    if schema_version == "Q3A-TIR-0.5" {
        for initial_value in field(&root, "initial_values")?.array()? {
            let signal_name = field(initial_value, "signal")?.string()?.to_owned();
            let signal = module
                .signals
                .iter()
                .find(|candidate| candidate.name == signal_name)
                .ok_or_else(|| "bundle initial value references an unknown signal".to_owned())?;
            let width = usize::try_from(signal.width).map_err(|_| {
                "bundle initial value signal width exceeds platform size".to_owned()
            })?;
            let serialized_value = field(initial_value, "value")?;
            let value = match serialized_value {
                JsonValue::Unsigned(number) => {
                    PackedValue::parse_unsigned(width, &number.to_string(), 10)
                }
                JsonValue::String(digits) => {
                    if !digits.starts_with("0x") {
                        return Err(
                            "bundle initial value string must use a 0x hexadecimal prefix"
                                .to_owned(),
                        );
                    }
                    PackedValue::parse_unsigned(width, &digits[2..], 16)
                }
                _ => return Err(serialized_value.string().unwrap_err()),
            }
            .map_err(|error| error.to_string())?;
            module.initial_values.push(TIRInitialValue::new_packed(
                signal_name,
                value,
                parse_source_location(field(initial_value, "source")?)?,
            ));
        }
    }

    for property_value in field(&root, "properties")?.array()? {
        let mut property = TIRProperty {
            name: field(property_value, "name")?.string()?.to_owned(),
            kind: field(property_value, "kind")?.string()?.to_owned(),
            clock: field(property_value, "clock")?.string()?.to_owned(),
            implication: field(property_value, "implication")?.string()?.to_owned(),
            history_guard_delay: field(property_value, "history_guard_delay")?.number()?,
            location: parse_source_location(field(property_value, "source")?)?,
            antecedent: parse_tir_sequence(field(property_value, "antecedent")?)?,
            ..TIRProperty::default()
        };
        let history_guard = field(property_value, "history_guard_signal")?;
        if !history_guard.is_null() {
            property.history_guard_signal = history_guard.string()?.to_owned();
        }
        if matches!(schema_version.as_str(), "Q3A-TIR-0.4" | "Q3A-TIR-0.5") {
            property.split_history_guards =
                field(property_value, "split_history_guards")?.boolean()?;
            property.antecedent_history_guard_delay =
                field(property_value, "antecedent_history_guard_delay")?.number()?;
            let antecedent_guard = field(property_value, "antecedent_history_guard_signal")?;
            if !antecedent_guard.is_null() {
                property.antecedent_history_guard_signal = antecedent_guard.string()?.to_owned();
            }
            property.consequent_history_guard_delay =
                field(property_value, "consequent_history_guard_delay")?.number()?;
            let consequent_guard = field(property_value, "consequent_history_guard_signal")?;
            if !consequent_guard.is_null() {
                property.consequent_history_guard_signal = consequent_guard.string()?.to_owned();
            }
        }
        let consequent = field(property_value, "consequent")?;
        if !consequent.is_null() {
            property.consequent = Some(parse_tir_sequence(consequent)?);
        }
        module.properties.push(property);
    }

    parse_equations(
        field(&root, "combinational_equations")?,
        &mut module.combinational_equations,
    )?;
    parse_equations(
        field(&root, "next_state_equations")?,
        &mut module.next_state_equations,
    )?;
    Ok(module)
}

fn field<'a>(value: &'a JsonValue, key: &str) -> Result<&'a JsonValue, String> {
    value.at(key).map_err(|error| error.to_string())
}

fn parse_source_location(value: &JsonValue) -> Result<SourceLocation, String> {
    let line = field(value, "line")?.number()?;
    let column = field(value, "column")?.number()?;
    Ok(SourceLocation {
        file: field(value, "file")?.string()?.to_owned(),
        line: usize::try_from(line)
            .map_err(|_| "bundle source line exceeds platform size".to_owned())?,
        column: usize::try_from(column)
            .map_err(|_| "bundle source column exceeds platform size".to_owned())?,
        byte_offset: 0,
    })
}

fn parse_tir_expression(value: &JsonValue) -> Result<TypedExpression, String> {
    let mut expression = TypedExpression {
        kind: field(value, "kind")?.string()?.to_owned(),
        value: field(value, "value")?.string()?.to_owned(),
        width: field(value, "width")?.number()?,
        is_signed: field(value, "signed")?.boolean()?,
        location: parse_source_location(field(value, "source")?)?,
        ..TypedExpression::default()
    };
    for operand in field(value, "operands")?.array()? {
        expression.operands.push(parse_tir_expression(operand)?);
    }
    Ok(expression)
}

fn parse_tir_sequence(value: &JsonValue) -> Result<TIRSequence, String> {
    let mut sequence = TIRSequence::default();
    for term_value in field(value, "terms")?.array()? {
        sequence.terms.push(TIRSequenceTerm {
            delay_from_previous: field(term_value, "delay_from_previous")?.number()?,
            repeat_min: field(term_value, "repeat_min")?.number()?,
            repeat_max: field(term_value, "repeat_max")?.number()?,
            location: parse_source_location(field(term_value, "source")?)?,
            predicate: parse_tir_expression(field(term_value, "predicate")?)?,
        });
    }
    let automaton = field(value, "automaton")?;
    sequence.automaton.state_count = field(automaton, "state_count")?.number()?;
    sequence.automaton.start_state = field(automaton, "start_state")?.number()?;
    sequence.automaton.accepting_state = field(automaton, "accepting_state")?.number()?;
    for transition_value in field(automaton, "transitions")?.array()? {
        sequence.automaton.transitions.push(TIRSequenceTransition {
            source_state: field(transition_value, "source_state")?.number()?,
            target_state: field(transition_value, "target_state")?.number()?,
            delay_cycles: field(transition_value, "delay_cycles")?.number()?,
            repeat_min: field(transition_value, "repeat_min")?.number()?,
            repeat_max: field(transition_value, "repeat_max")?.number()?,
            predicate: parse_tir_expression(field(transition_value, "predicate")?)?,
            location: parse_source_location(field(transition_value, "source")?)?,
        });
    }
    Ok(sequence)
}

fn parse_equations(values: &JsonValue, equations: &mut Vec<TIREquation>) -> Result<(), String> {
    for equation_value in values.array()? {
        equations.push(TIREquation {
            target: field(equation_value, "target")?.string()?.to_owned(),
            target_width: field(equation_value, "target_width")?.number()?,
            location: parse_source_location(field(equation_value, "source")?)?,
            expression: parse_tir_expression(field(equation_value, "expression")?)?,
            ..TIREquation::default()
        });
    }
    Ok(())
}
