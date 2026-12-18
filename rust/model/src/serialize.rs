//! Byte-stable T-IR JSON writer compatible with the current C++ serializer.

use crate::expression::TypedExpression;
use crate::tir::{
    TIREquation, TIRHistoryGuard, TIRModule, TIRProperty, TIRSequence, TIRSequenceTransition,
};
use q3aformal_four_state::PackedValue;

/// Serializes a model with its embedded CNF encoding, matching
/// `lowering::serialize_tir` in the C++ reference.
pub fn serialize_tir(module: &TIRModule) -> String {
    serialize_tir_with_encoding(module, &module.cnf_encoding)
}

/// Serializes a model with a caller-supplied CNF encoding, matching
/// `lowering::write_tir` in the C++ reference.
pub fn serialize_tir_with_encoding(module: &TIRModule, cnf_encoding: &str) -> String {
    let mut output = String::new();
    output.push_str("{\"schema_version\":");
    append_json_string(&mut output, &module.schema_version);
    output.push_str(",\"semantic_profile\":");
    append_json_string(&mut output, &module.semantic_profile);
    output.push_str(",\"input_sha256\":");
    append_json_string(&mut output, &module.input_hash);
    output.push_str(",\"top_module\":");
    append_json_string(&mut output, &module.name);
    if !cnf_encoding.is_empty() {
        // The C++ writer inserts this internal encoding token directly. It is
        // not user text; preserving that behavior keeps model fingerprints
        // byte-compatible with existing releases.
        output.push_str(",\"cnf_encoding\":\"");
        output.push_str(cnf_encoding);
        output.push('\"');
    }

    output.push_str(",\"signals\":[");
    for (index, signal) in module.signals.iter().enumerate() {
        comma(&mut output, index);
        output.push_str("{\"name\":");
        append_json_string(&mut output, &signal.name);
        output.push_str(",\"width\":");
        output.push_str(&signal.width.to_string());
        output.push_str(",\"signed\":");
        append_bool(&mut output, signal.is_signed);
        output.push_str(",\"role\":");
        append_json_string(&mut output, &signal.role);
        output.push_str(",\"source\":{");
        append_location_fields(
            &mut output,
            &signal.location.file,
            signal.location.line,
            signal.location.column,
        );
        output.push_str("}}");
    }

    output.push_str("],\"parameters\":[");
    for (index, parameter) in module.parameters.iter().enumerate() {
        comma(&mut output, index);
        output.push_str("{\"name\":");
        append_json_string(&mut output, &parameter.name);
        output.push_str(",\"kind\":");
        append_json_string(&mut output, &parameter.kind);
        output.push_str(",\"value\":");
        if parameter.array_elements.is_some() {
            output.push_str("null");
        } else if let Some(wide) = &parameter.wide_value {
            append_json_string(
                &mut output,
                &integral_value_text(parameter.value, parameter.is_signed, Some(wide)),
            );
        } else {
            output.push_str(&integral_value_text(
                parameter.value,
                parameter.is_signed,
                None,
            ));
        }
        output.push_str(",\"width\":");
        output.push_str(&parameter.width.to_string());
        output.push_str(",\"signed\":");
        append_bool(&mut output, parameter.is_signed);
        if let Some(elements) = &parameter.array_elements {
            output.push_str(",\"array_elements\":[");
            for (element_index, element) in elements.iter().enumerate() {
                comma(&mut output, element_index);
                append_json_string(&mut output, &packed_literal_text(element, false));
            }
            output.push(']');
        }
        output.push_str(",\"source\":{");
        append_location_fields(
            &mut output,
            &parameter.location.file,
            parameter.location.line,
            parameter.location.column,
        );
        output.push_str("}}");
    }

    if !module.four_state_async_resets.is_empty() {
        output.push_str("],\"four_state_async_resets\":[");
        for (index, (reset, active_high)) in module.four_state_async_resets.iter().enumerate() {
            comma(&mut output, index);
            output.push_str("{\"input\":");
            append_json_string(&mut output, reset);
            output.push_str(",\"active_high\":");
            append_bool(&mut output, *active_high);
            output.push_str(",\"interval_input\":");
            append_json_string(&mut output, &four_state_reset_marker(reset));
            output.push('}');
        }
    }

    output.push_str("],\"clocks\":[");
    for (index, clock) in module.clocks.iter().enumerate() {
        comma(&mut output, index);
        append_json_string(&mut output, clock);
    }
    if module.four_state_mixed_edges() {
        output.push_str("],\"four_state_sampling_edge\":\"mixed\",\"history_guards\":[");
    } else if module.four_state_falling_edge {
        output.push_str("],\"four_state_sampling_edge\":\"negedge\",\"history_guards\":[");
    } else {
        output.push_str("],\"history_guards\":[");
    }
    for (index, guard) in module.history_guards.iter().enumerate() {
        comma(&mut output, index);
        append_history_guard(&mut output, guard);
    }

    output.push_str("],\"initial_values\":[");
    for (index, initial) in module.initial_values.iter().enumerate() {
        comma(&mut output, index);
        output.push_str("{\"signal\":");
        append_json_string(&mut output, &initial.signal);
        output.push_str(",\"value\":");
        if initial.value.width() <= 64 {
            output.push_str(&initial.value.decimal());
        } else {
            append_json_string(&mut output, &format!("0x{}", initial.value.hex()));
        }
        output.push_str(",\"source\":{");
        append_location_fields(
            &mut output,
            &initial.location.file,
            initial.location.line,
            initial.location.column,
        );
        output.push_str("}}");
    }

    output.push_str("],\"properties\":[");
    for (index, property) in module.properties.iter().enumerate() {
        comma(&mut output, index);
        append_property(&mut output, module, property);
    }

    output.push_str("],\"initial_state\":\"");
    output.push_str(if module.initial_values.is_empty() {
        "unconstrained"
    } else {
        "partially_constrained"
    });
    output.push_str("\",\"combinational_equations\":[");
    for (index, equation) in module.combinational_equations.iter().enumerate() {
        comma(&mut output, index);
        append_equation(&mut output, equation, false);
    }
    output.push_str("],\"next_state_equations\":[");
    for (index, equation) in module.next_state_equations.iter().enumerate() {
        comma(&mut output, index);
        append_equation(&mut output, equation, module.four_state_mixed_edges());
    }
    output.push_str("]}");
    output
}

fn append_history_guard(output: &mut String, guard: &TIRHistoryGuard) {
    output.push_str("{\"clock\":");
    append_json_string(output, &guard.clock);
    output.push_str(",\"delay\":");
    output.push_str(&guard.delay.to_string());
    output.push_str(
        ",\"initially_valid\":false,\"state_chain_initial_value\":\"0\",\"valid_after_samples\":",
    );
    output.push_str(&guard.delay.to_string());
    output.push_str(",\"reset_behavior\":\"retains_across_reset\",\"valid_signal\":");
    append_json_string(output, &guard.valid_signal);
    output.push_str(",\"state_chain\":[");
    for (index, stage) in guard.state_chain.iter().enumerate() {
        comma(output, index);
        append_json_string(output, stage);
    }
    output.push_str("]}");
}

fn append_property(output: &mut String, module: &TIRModule, property: &TIRProperty) {
    output.push_str("{\"name\":");
    append_json_string(output, &property.name);
    output.push_str(",\"kind\":");
    append_json_string(output, &property.kind);
    output.push_str(",\"clock\":");
    append_json_string(output, &property.clock);
    if module.four_state_mixed_edges() {
        output.push_str(",\"sampling_edge\":");
        append_json_string(
            output,
            if property.falling_edge {
                "negedge"
            } else {
                "posedge"
            },
        );
    }
    output.push_str(",\"implication\":");
    append_json_string(output, &property.implication);
    output.push_str(",\"history_guard_delay\":");
    output.push_str(&property.history_guard_delay.to_string());
    output.push_str(",\"history_guard_signal\":");
    append_optional_string(output, &property.history_guard_signal);
    output.push_str(",\"split_history_guards\":");
    append_bool(output, property.split_history_guards);
    output.push_str(",\"antecedent_history_guard_delay\":");
    output.push_str(&property.antecedent_history_guard_delay.to_string());
    output.push_str(",\"antecedent_history_guard_signal\":");
    append_optional_string(output, &property.antecedent_history_guard_signal);
    output.push_str(",\"consequent_history_guard_delay\":");
    output.push_str(&property.consequent_history_guard_delay.to_string());
    output.push_str(",\"consequent_history_guard_signal\":");
    append_optional_string(output, &property.consequent_history_guard_signal);
    output.push_str(",\"source\":{");
    append_location_fields(
        output,
        &property.location.file,
        property.location.line,
        property.location.column,
    );
    output.push_str("},\"antecedent\":");
    append_sequence(output, &property.antecedent);
    output.push_str(",\"consequent\":");
    if let Some(sequence) = &property.consequent {
        append_sequence(output, sequence);
    } else {
        output.push_str("null");
    }
    output.push('}');
}

fn append_sequence(output: &mut String, sequence: &TIRSequence) {
    output.push_str("{\"terms\":[");
    for (index, term) in sequence.terms.iter().enumerate() {
        comma(output, index);
        output.push_str("{\"delay_from_previous\":");
        output.push_str(&term.delay_from_previous.to_string());
        output.push_str(",\"repeat_min\":");
        output.push_str(&term.repeat_min.to_string());
        output.push_str(",\"repeat_max\":");
        output.push_str(&term.repeat_max.to_string());
        output.push_str(",\"source\":{");
        append_location_fields(
            output,
            &term.location.file,
            term.location.line,
            term.location.column,
        );
        output.push_str("},\"predicate\":");
        append_expression(output, &term.predicate);
        output.push('}');
    }
    output.push_str("],\"automaton\":{\"state_count\":");
    output.push_str(&sequence.automaton.state_count.to_string());
    output.push_str(",\"start_state\":");
    output.push_str(&sequence.automaton.start_state.to_string());
    output.push_str(",\"accepting_state\":");
    output.push_str(&sequence.automaton.accepting_state.to_string());
    output.push_str(",\"transitions\":[");
    for (index, transition) in sequence.automaton.transitions.iter().enumerate() {
        comma(output, index);
        append_transition(output, transition);
    }
    output.push_str("]}}");
}

fn append_transition(output: &mut String, transition: &TIRSequenceTransition) {
    output.push_str("{\"source_state\":");
    output.push_str(&transition.source_state.to_string());
    output.push_str(",\"target_state\":");
    output.push_str(&transition.target_state.to_string());
    output.push_str(",\"delay_cycles\":");
    output.push_str(&transition.delay_cycles.to_string());
    output.push_str(",\"repeat_min\":");
    output.push_str(&transition.repeat_min.to_string());
    output.push_str(",\"repeat_max\":");
    output.push_str(&transition.repeat_max.to_string());
    output.push_str(",\"predicate\":");
    append_expression(output, &transition.predicate);
    output.push_str(",\"source\":{");
    append_location_fields(
        output,
        &transition.location.file,
        transition.location.line,
        transition.location.column,
    );
    output.push_str("}}");
}

fn append_expression(output: &mut String, expression: &TypedExpression) {
    output.push_str("{\"kind\":");
    append_json_string(output, &expression.kind);
    output.push_str(",\"value\":");
    append_json_string(output, &expression.value);
    output.push_str(",\"width\":");
    output.push_str(&expression.width.to_string());
    output.push_str(",\"signed\":");
    append_bool(output, expression.is_signed);
    output.push_str(",\"source\":{");
    append_location_fields(
        output,
        &expression.location.file,
        expression.location.line,
        expression.location.column,
    );
    output.push_str("},\"operands\":[");
    for (index, operand) in expression.operands.iter().enumerate() {
        comma(output, index);
        append_expression(output, operand);
    }
    output.push_str("]}");
}

fn append_equation(output: &mut String, equation: &TIREquation, mixed_edges: bool) {
    output.push_str("{\"target\":");
    append_json_string(output, &equation.target);
    output.push_str(",\"target_width\":");
    output.push_str(&equation.target_width.to_string());
    if mixed_edges {
        output.push_str(",\"sampling_edge\":");
        append_json_string(
            output,
            if equation.falling_edge {
                "negedge"
            } else {
                "posedge"
            },
        );
        if let Some(reset) = &equation.four_state_async_reset {
            output.push_str(",\"async_reset\":");
            append_json_string(output, &reset.signal);
        }
    }
    output.push_str(",\"source\":{");
    append_location_fields(
        output,
        &equation.location.file,
        equation.location.line,
        equation.location.column,
    );
    output.push_str("},\"expression\":");
    append_expression(output, &equation.expression);
    output.push('}');
}

fn append_location_fields(output: &mut String, file: &str, line: usize, column: usize) {
    output.push_str("\"file\":");
    append_json_string(output, file);
    output.push_str(",\"line\":");
    output.push_str(&line.to_string());
    output.push_str(",\"column\":");
    output.push_str(&column.to_string());
}

fn append_json_string(output: &mut String, value: &str) {
    output.push('"');
    for character in value.chars() {
        match character {
            '"' | '\\' => {
                output.push('\\');
                output.push(character);
            }
            '\u{8}' => output.push_str("\\b"),
            '\u{c}' => output.push_str("\\f"),
            '\n' => output.push_str("\\n"),
            '\r' => output.push_str("\\r"),
            '\t' => output.push_str("\\t"),
            value if value <= '\u{1f}' => {
                const HEX: &[u8; 16] = b"0123456789abcdef";
                let byte = value as u8;
                output.push_str("\\u00");
                output.push(HEX[(byte >> 4) as usize] as char);
                output.push(HEX[(byte & 0xf) as usize] as char);
            }
            value => output.push(value),
        }
    }
    output.push('"');
}

fn append_optional_string(output: &mut String, value: &str) {
    if value.is_empty() {
        output.push_str("null");
    } else {
        append_json_string(output, value);
    }
}

fn append_bool(output: &mut String, value: bool) {
    output.push_str(if value { "true" } else { "false" });
}

fn comma(output: &mut String, index: usize) {
    if index != 0 {
        output.push(',');
    }
}

fn four_state_reset_marker(reset: &str) -> String {
    format!("__q3a_async_reset_between_{reset}")
}

fn integral_value_text(value: i64, is_signed: bool, wide_value: Option<&PackedValue>) -> String {
    if let Some(wide) = wide_value {
        if is_signed
            && wide
                .bit(wide.width() - 1)
                .expect("packed value has positive width")
        {
            let zero = PackedValue::new(wide.width(), 0).expect("packed value has valid width");
            let magnitude = zero
                .add(wide, true)
                .expect("same-width subtraction is valid");
            return format!("-{}", magnitude.decimal());
        }
        return wide.decimal();
    }
    if is_signed {
        value.to_string()
    } else {
        (value as u64).to_string()
    }
}

fn packed_literal_text(value: &PackedValue, is_signed: bool) -> String {
    let base = if is_signed { "'sh" } else { "'h" };
    format!("{}{base}{}", value.width(), value.hex())
}
