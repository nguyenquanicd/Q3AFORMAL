//! Independent two-state evaluator for validating decoded bounded witnesses.
//!
//! This module intentionally does not call the CNF encoder. It checks that a
//! reported trace satisfies the T-IR initialization and transition equations
//! and that the selected direct assertion fails at the reported first frame.

use q3aformal_model::{
    TIRModule, TIRProperty, TIRSequence, TypedExpression, antecedent_history_guard,
    consequent_history_guard,
};
use std::collections::{BTreeSet, HashMap};

pub(super) fn supports_counterexample_replay(module: &TIRModule, property_name: &str) -> bool {
    supports_direct_property_replay(module, property_name, false)
}

pub(super) fn supports_cover_witness_replay(module: &TIRModule, property_name: &str) -> bool {
    supports_direct_property_replay(module, property_name, true)
}

fn supports_direct_property_replay(
    module: &TIRModule,
    property_name: &str,
    cover_goal: bool,
) -> bool {
    let Some(property) = module
        .properties
        .iter()
        .find(|property| property.name == property_name)
    else {
        return false;
    };
    if module.clocks.len() != 1
        || module.clocks[0] != property.clock
        || module
            .signals
            .iter()
            .any(|signal| signal.width == 0 || signal.width > 64)
        || module
            .initial_values
            .iter()
            .any(|initial| initial.value.to_uint64().is_err())
        || !replay_window(module, property, cover_goal).is_ok_and(|window| {
            window.is_some()
                || direct_property_predicate(property, cover_goal)
                    .is_ok_and(|predicate| expression_is_supported(predicate, module))
        })
        || super::validate_history_chain(module).is_err()
        || super::bounded_history_guard(module, property).is_err()
        || module
            .properties
            .iter()
            .filter(|item| item.kind == "assume")
            .any(|item| super::bounded_assumption_window(module, item).is_err())
    {
        return false;
    }
    module.combinational_equations.iter().all(|equation| {
        replay_signed_parameter_assignment(&equation.expression).is_some()
            || expression_is_supported(&equation.expression, module)
    }) && module
        .next_state_equations
        .iter()
        .all(|equation| expression_is_supported(&equation.expression, module))
}

pub(super) fn expression_is_supported(expression: &TypedExpression, module: &TIRModule) -> bool {
    if !(1..=64).contains(&expression.width) {
        return false;
    }
    match expression.kind.as_str() {
        "signal" | "history_ref" => {
            expression.operands.is_empty()
                && module.signals.iter().any(|signal| {
                    signal.name == expression.value
                        && signal.width == expression.width
                        && (expression.kind != "history_ref" || signal.role == "history_data")
                })
        }
        "literal" | "constant" => {
            expression.operands.is_empty()
                && usize::try_from(expression.width)
                    .ok()
                    .is_some_and(|width| parse_literal(&expression.value, width).is_ok())
        }
        "concatenation" => {
            valid_concatenation(expression)
                && expression
                    .operands
                    .iter()
                    .all(|operand| expression_is_supported(operand, module))
        }
        "select" => {
            packed_select(expression).is_some_and(|(base, _)| expression_is_supported(base, module))
        }
        "casez_match" => {
            expression.width == 1
                && expression.value == "masked-equality"
                && expression.operands.len() == 3
                && expression.operands.iter().all(|operand| {
                    operand.width == expression.operands[0].width
                        && expression_is_supported(operand, module)
                })
        }
        "unary" => {
            expression.operands.len() == 1
                && matches!(expression.value.as_str(), "!" | "~" | "+" | "&" | "|" | "^")
                && expression_is_supported(&expression.operands[0], module)
        }
        "binary" if matches!(expression.value.as_str(), "<<" | ">>" | "<<<" | ">>>") => {
            replay_shift_operands(expression).is_ok_and(|(base, distance)| {
                expression_is_supported(base, module) && expression_is_supported(distance, module)
            })
        }
        "binary" if expression.value == "**" => {
            module.semantic_profile == "Q3A-P0-R0.10"
                && packed_power_operands(expression).is_some_and(|(base, exponent)| {
                    expression_is_supported(base, module)
                        && expression_is_supported(exponent, module)
                })
        }
        "binary" => {
            expression.operands.len() == 2
                && matches!(
                    expression.value.as_str(),
                    "&&" | "||"
                        | "&"
                        | "|"
                        | "^"
                        | "~^"
                        | "^~"
                        | "=="
                        | "!="
                        | "<"
                        | "<="
                        | ">"
                        | ">="
                        | "+"
                        | "-"
                        | "*"
                        | "/"
                        | "%"
                )
                && expression
                    .operands
                    .iter()
                    .all(|operand| expression_is_supported(operand, module))
        }
        "conditional" => {
            expression.operands.len() == 3
                && expression
                    .operands
                    .iter()
                    .all(|operand| expression_is_supported(operand, module))
        }
        "assignment_resize" => {
            expression.operands.len() == 1
                && expression_is_supported(&expression.operands[0], module)
        }
        _ => false,
    }
}

fn valid_concatenation(expression: &TypedExpression) -> bool {
    expression.value == "{}"
        && !expression.operands.is_empty()
        && expression.operands.iter().try_fold(0_u64, |sum, operand| {
            (1..=64).contains(&operand.width).then_some(())?;
            sum.checked_add(operand.width)
        }) == Some(expression.width)
}

fn packed_select(expression: &TypedExpression) -> Option<(&TypedExpression, u32)> {
    let [base, offset] = expression.operands.as_slice() else {
        return None;
    };
    if !matches!(expression.value.as_str(), "part" | "bit")
        || (expression.value == "bit" && expression.width != 1)
        || offset.kind != "constant"
        || !offset.operands.is_empty()
        || !(1..=64).contains(&base.width)
    {
        return None;
    }
    let offset: u32 = offset.value.parse().ok()?;
    (u64::from(offset).checked_add(expression.width)? <= base.width).then_some((base, offset))
}

fn replay_shift_operands(
    expression: &TypedExpression,
) -> Result<(&TypedExpression, &TypedExpression), String> {
    let [base, distance] = expression.operands.as_slice() else {
        return Err("shift requires two operands".into());
    };
    if expression.width != base.width
        || expression.is_signed
        || base.is_signed
        || !(1..=64).contains(&distance.width)
        || !distance.operands.is_empty()
    {
        return Err("unsupported unsigned packed shift".into());
    }
    if matches!(distance.kind.as_str(), "constant" | "literal") {
        let parsed = parse_literal(&distance.value, distance.width as usize)?;
        if distance.is_signed && (parsed >> (distance.width - 1)) != 0 {
            return Err("negative fixed shift distance".into());
        }
    } else if distance.kind != "signal" || distance.is_signed {
        return Err("unsupported shift distance".into());
    }
    Ok((base, distance))
}

pub(super) fn packed_power_operands(
    expression: &TypedExpression,
) -> Option<(&TypedExpression, &TypedExpression)> {
    let [base, exponent] = expression.operands.as_slice() else {
        return None;
    };
    (!expression.is_signed
        && !base.is_signed
        && base.kind == "signal"
        && (1..=16).contains(&base.width)
        && base.width == expression.width
        && !exponent.is_signed
        && matches!(exponent.kind.as_str(), "signal" | "literal")
        && (1..=8).contains(&exponent.width))
    .then_some((base, exponent))
}

pub(super) fn validate_counterexample(
    module: &TIRModule,
    property_name: &str,
    trace: &[Vec<u64>],
    candidate_frame: u64,
) -> Result<(), String> {
    validate_direct_goal(module, property_name, trace, candidate_frame, false)
}

pub(super) fn validate_cover_witness(
    module: &TIRModule,
    property_name: &str,
    trace: &[Vec<u64>],
    candidate_frame: u64,
) -> Result<(), String> {
    validate_direct_goal(module, property_name, trace, candidate_frame, true)
}

pub(super) fn validate_induction_base(
    module: &TIRModule,
    property_name: &str,
    trace: &[Vec<u64>],
    depth: u64,
) -> Result<u64, String> {
    first_induction_failure(module, property_name, trace, depth, true)?
        .ok_or_else(|| "induction base trace does not violate the assertion".to_owned())
}

pub(super) fn validate_induction_step(
    module: &TIRModule,
    property_name: &str,
    trace: &[Vec<u64>],
    depth: u64,
) -> Result<(), String> {
    match first_induction_failure(module, property_name, trace, depth, false)? {
        Some(frame) if frame == depth => Ok(()),
        Some(frame) => Err(format!(
            "induction-step hypothesis is false at frame {frame}"
        )),
        None => Err("induction-step target is not false at the final frame".to_owned()),
    }
}

fn first_induction_failure(
    module: &TIRModule,
    property_name: &str,
    trace: &[Vec<u64>],
    depth: u64,
    base: bool,
) -> Result<Option<u64>, String> {
    let property = module
        .properties
        .iter()
        .find(|property| property.name == property_name)
        .ok_or_else(|| format!("property '{property_name}' is missing from the model"))?;
    let horizon =
        super::induction_assertion_horizon(module, property).map_err(|error| error.to_string())?;
    let attempts = depth
        .checked_add(u64::from(!base))
        .and_then(|count| usize::try_from(count).ok())
        .ok_or_else(|| "induction depth exceeds platform limits".to_owned())?;
    if depth == 0 || attempts.checked_add(horizon as usize) != Some(trace.len()) {
        return Err("induction trace has an invalid frame count".to_owned());
    }
    let signals = validate_induction_environment(module, trace, base)?;
    first_complete_sequence_failure(property, attempts, trace, &signals)
        .map(|frame| frame.map(|start| start as u64))
}

fn validate_induction_environment<'a>(
    module: &'a TIRModule,
    trace: &[Vec<u64>],
    base: bool,
) -> Result<HashMap<&'a str, usize>, String> {
    let signals = validate_trace_model(module, trace, base)?;
    if !base {
        super::validate_history_chain(module).map_err(|error| error.to_string())?;
    }
    for assumption in module
        .properties
        .iter()
        .filter(|item| item.kind == "assume")
    {
        let window = super::bounded_assumption_window(module, assumption)
            .map_err(|error| error.to_string())?;
        // Induction only starts assumptions whose maximum horizon fits.
        // BMC also constrains a short match in an otherwise open attempt.
        let attempts = trace.len().saturating_sub(window.horizon);
        if let Some(start) = first_complete_sequence_failure(assumption, attempts, trace, &signals)?
        {
            return Err(format!(
                "assumption '{}' is false at frame {start}",
                assumption.name
            ));
        }
    }
    Ok(signals)
}

fn first_complete_sequence_failure(
    property: &TIRProperty,
    attempts: usize,
    trace: &[Vec<u64>],
    signals: &HashMap<&str, usize>,
) -> Result<Option<usize>, String> {
    let antecedent_guard = history_guard_index(antecedent_history_guard(property), signals)?;
    let consequent_guard = history_guard_index(consequent_history_guard(property), signals)?;
    let delay = usize::from(property.implication == "nonoverlapped");
    let mut remaining = super::MAX_SEQUENCE_PREDICATE_EVALUATIONS;
    for start in 0..attempts {
        if antecedent_guard.is_some_and(|guard| trace[start][guard] == 0) {
            continue;
        }
        let antecedent =
            sequence_ends(&property.antecedent, start, trace, signals, &mut remaining)?;
        if let Some(consequent) = &property.consequent {
            for end in antecedent {
                let sample = end + delay;
                if consequent_guard.is_some_and(|guard| trace[sample][guard] == 0) {
                    continue;
                }
                if sequence_ends(consequent, sample, trace, signals, &mut remaining)?.is_empty() {
                    return Ok(Some(start));
                }
            }
        } else if antecedent.is_empty() {
            return Ok(Some(start));
        }
    }
    Ok(None)
}

fn validate_direct_goal(
    module: &TIRModule,
    property_name: &str,
    trace: &[Vec<u64>],
    candidate_frame: u64,
    cover_goal: bool,
) -> Result<(), String> {
    if trace.is_empty() || candidate_frame as usize >= trace.len() {
        return Err("candidate frame is outside the decoded trace".to_owned());
    }
    let property = module
        .properties
        .iter()
        .find(|property| property.name == property_name)
        .ok_or_else(|| format!("property '{property_name}' is missing from the model"))?;
    let window = replay_window(module, property, cover_goal)?;
    let predicate = if window.is_none() {
        Some(direct_property_predicate(property, cover_goal)?)
    } else {
        None
    };
    let signal_indices = validate_bounded_environment(module, trace)?;
    let guard =
        super::bounded_history_guard(module, property).map_err(|error| error.to_string())?;

    let first_goal = if let Some(goal) = window {
        first_sequence_goal(property, goal, trace, &signal_indices)?
    } else {
        let predicate = predicate.expect("direct predicate was qualified");
        let mut first = None;
        for (sample, frame) in trace.iter().enumerate() {
            if guard.is_some_and(|name| frame[signal_indices[name]] == 0) {
                continue;
            }
            if (evaluate(predicate, frame, &signal_indices)? != 0) == cover_goal {
                first = Some(sample);
                break;
            }
        }
        first
    };
    if first_goal != Some(candidate_frame as usize) {
        return Err(if cover_goal {
            format!("reported cover frame {candidate_frame} is not the first matching cover sample")
        } else {
            format!(
                "reported failure frame {candidate_frame} is not the first failing assertion sample"
            )
        });
    }
    Ok(())
}

pub(super) fn validate_bounded_environment<'a>(
    module: &'a TIRModule,
    trace: &[Vec<u64>],
) -> Result<HashMap<&'a str, usize>, String> {
    let signal_indices = validate_trace_model(module, trace, true)?;
    for assumption in module
        .properties
        .iter()
        .filter(|item| item.kind == "assume")
    {
        let window = super::bounded_assumption_window(module, assumption)
            .map_err(|error| error.to_string())?;
        let direct = if assumption.consequent.is_none() {
            super::single_sample_predicate(&assumption.antecedent)
        } else {
            None
        };
        let failure = if let Some(expression) = direct {
            let mut failure = None;
            let guard = history_guard_index(antecedent_history_guard(assumption), &signal_indices)?;
            for (sample, frame) in trace.iter().enumerate() {
                if !guard.is_some_and(|index| frame[index] == 0)
                    && evaluate(expression, frame, &signal_indices)? == 0
                {
                    failure = Some(sample);
                    break;
                }
            }
            failure
        } else {
            // Ordinary BMC considers each antecedent match with a closed
            // consequent, including short matches in a partially open tail.
            first_sequence_failure(assumption, window, trace, &signal_indices)?
        };
        if let Some(index) = failure {
            return Err(format!(
                "assumption '{}' is false at frame {index}",
                assumption.name
            ));
        }
    }
    Ok(signal_indices)
}

fn validate_trace_model<'a>(
    module: &'a TIRModule,
    trace: &[Vec<u64>],
    require_initial_values: bool,
) -> Result<HashMap<&'a str, usize>, String> {
    if trace.is_empty() {
        return Err("decoded trace must contain at least one frame".to_owned());
    }
    let mut signal_indices = HashMap::with_capacity(module.signals.len());
    for (index, signal) in module.signals.iter().enumerate() {
        if signal_indices.insert(signal.name.as_str(), index).is_some() {
            return Err(format!("duplicate signal '{}'", signal.name));
        }
    }
    for (frame_index, frame) in trace.iter().enumerate() {
        if frame.len() != module.signals.len() {
            return Err(format!("frame {frame_index} has the wrong signal count"));
        }
        for (signal, value) in module.signals.iter().zip(frame) {
            if signal.width == 0 || signal.width > 64 || value & !width_mask(signal.width) != 0 {
                return Err(format!(
                    "frame {frame_index} signal '{}' has a value outside its declared width",
                    signal.name
                ));
            }
        }
    }
    if require_initial_values {
        super::validate_history_chain(module).map_err(|error| error.to_string())?;
        for guard in &module.history_guards {
            for state in &guard.state_chain {
                if trace[0][signal_indices[state.as_str()]] != 0 {
                    return Err(format!(
                        "frame 0 history validity state '{state}' must be zero"
                    ));
                }
            }
        }
        for initial in &module.initial_values {
            let index = *signal_indices.get(initial.signal.as_str()).ok_or_else(|| {
                format!("initial value names unknown signal '{}'", initial.signal)
            })?;
            let expected = initial
                .value
                .to_uint64()
                .map_err(|_| format!("initial value for '{}' is not two-state", initial.signal))?;
            if trace[0][index] != expected {
                return Err(format!(
                    "frame 0 signal '{}' is {}, expected initial value {}",
                    initial.signal, trace[0][index], expected
                ));
            }
        }
    }
    for (frame_index, frame) in trace.iter().enumerate() {
        for equation in &module.combinational_equations {
            let target = *signal_indices
                .get(equation.target.as_str())
                .ok_or_else(|| format!("combinational target '{}' is missing", equation.target))?;
            let expected = match replay_signed_parameter_assignment(&equation.expression) {
                Some(value) => value,
                None => evaluate(&equation.expression, frame, &signal_indices)?,
            };
            if frame[target] != expected {
                return Err(format!(
                    "frame {frame_index} combinational signal '{}' is {}, expected {}",
                    equation.target, frame[target], expected
                ));
            }
        }
        if frame_index + 1 < trace.len() {
            let next_frame = &trace[frame_index + 1];
            for equation in &module.next_state_equations {
                let target = *signal_indices
                    .get(equation.target.as_str())
                    .ok_or_else(|| format!("next-state target '{}' is missing", equation.target))?;
                let expected = evaluate(&equation.expression, frame, &signal_indices)?;
                if next_frame[target] != expected {
                    return Err(format!(
                        "frame {} next-state signal '{}' is {}, expected {}",
                        frame_index + 1,
                        equation.target,
                        next_frame[target],
                        expected
                    ));
                }
            }
        }
    }
    Ok(signal_indices)
}

fn replay_window(
    module: &TIRModule,
    property: &TIRProperty,
    cover_goal: bool,
) -> Result<Option<super::BoundedSequenceGoal>, String> {
    if cover_goal {
        super::bounded_cover_sequence(module, property).map_err(|error| error.to_string())
    } else {
        super::bounded_sequence_window(module, property)
            .map(|window| window.map(super::BoundedSequenceGoal::Assertion))
            .map_err(|error| error.to_string())
    }
}

pub(super) fn first_sequence_goal(
    property: &TIRProperty,
    goal: super::BoundedSequenceGoal,
    trace: &[Vec<u64>],
    signals: &HashMap<&str, usize>,
) -> Result<Option<usize>, String> {
    match goal {
        super::BoundedSequenceGoal::Assertion(window) => {
            first_sequence_failure(property, window, trace, signals)
        }
        super::BoundedSequenceGoal::Cover => {
            if let Some(consequent) = &property.consequent {
                let delay = super::cover_implication_delay(property)
                    .ok_or_else(|| "invalid implication cover".to_owned())?;
                return first_implication_cover(property, consequent, delay, trace, signals);
            }
            let guard = history_guard_index(antecedent_history_guard(property), signals)?;
            let mut remaining = super::MAX_SEQUENCE_PREDICATE_EVALUATIONS;
            for start in 0..trace.len() {
                if guard.is_some_and(|index| trace[start][index] == 0) {
                    continue;
                }
                // Keep attempt order even when a later attempt could finish
                // first. The reported sample is the matching attempt's end.
                if let Some(&end) =
                    sequence_ends(&property.antecedent, start, trace, signals, &mut remaining)?
                        .first()
                {
                    return Ok(Some(end));
                }
            }
            Ok(None)
        }
    }
}

fn first_implication_cover(
    property: &TIRProperty,
    consequent: &TIRSequence,
    delay: usize,
    trace: &[Vec<u64>],
    signals: &HashMap<&str, usize>,
) -> Result<Option<usize>, String> {
    let antecedent_guard = history_guard_index(antecedent_history_guard(property), signals)?;
    let consequent_guard = history_guard_index(consequent_history_guard(property), signals)?;
    let mut remaining = super::MAX_SEQUENCE_PREDICATE_EVALUATIONS;
    let mut consequent_endpoints = HashMap::new();
    let last_start = trace.len().saturating_sub(delay);
    for start in 0..last_start {
        if antecedent_guard.is_some_and(|index| trace[start][index] == 0) {
            continue;
        }
        for antecedent_end in sequence_ends(
            &property.antecedent,
            start,
            &trace[..last_start],
            signals,
            &mut remaining,
        )? {
            let consequent_start = antecedent_end + delay;
            if consequent_guard.is_some_and(|index| trace[consequent_start][index] == 0) {
                continue;
            }
            // One consequent can belong to several antecedent attempts. Its
            // earliest complete match is the same for each of those attempts.
            let end = match consequent_endpoints.entry(consequent_start) {
                std::collections::hash_map::Entry::Occupied(entry) => *entry.get(),
                std::collections::hash_map::Entry::Vacant(entry) => *entry.insert(
                    sequence_ends(consequent, consequent_start, trace, signals, &mut remaining)?
                        .first()
                        .copied(),
                ),
            };
            if end.is_some() {
                return Ok(end);
            }
        }
    }
    Ok(None)
}

fn first_sequence_failure(
    property: &TIRProperty,
    window: super::BoundedAssertionWindow,
    trace: &[Vec<u64>],
    signals: &HashMap<&str, usize>,
) -> Result<Option<usize>, String> {
    let antecedent_guard = history_guard_index(antecedent_history_guard(property), signals)?;
    let consequent_guard = history_guard_index(consequent_history_guard(property), signals)?;
    let mut remaining = super::MAX_SEQUENCE_PREDICATE_EVALUATIONS;
    if let Some(consequent) = &property.consequent {
        let last_end = trace
            .len()
            .saturating_sub(window.implication_delay + window.consequent_horizon);
        let mut checked_consequents = HashMap::new();
        for start in 0..last_end {
            if antecedent_guard.is_some_and(|index| trace[start][index] == 0) {
                continue;
            }
            for end in sequence_ends(
                &property.antecedent,
                start,
                &trace[..last_end],
                signals,
                &mut remaining,
            )? {
                let sample = end + window.implication_delay;
                if consequent_guard.is_some_and(|index| trace[sample][index] == 0) {
                    continue;
                }
                let matches = match checked_consequents.entry(sample) {
                    std::collections::hash_map::Entry::Occupied(entry) => *entry.get(),
                    std::collections::hash_map::Entry::Vacant(entry) => *entry.insert(
                        !sequence_ends(consequent, sample, trace, signals, &mut remaining)?
                            .is_empty(),
                    ),
                };
                if !matches {
                    return Ok(Some(sample));
                }
            }
        }
    } else {
        for start in 0..trace.len().saturating_sub(window.horizon) {
            if antecedent_guard.is_some_and(|index| trace[start][index] == 0) {
                continue;
            }
            if sequence_ends(&property.antecedent, start, trace, signals, &mut remaining)?
                .is_empty()
            {
                return Ok(Some(start));
            }
        }
    }
    Ok(None)
}

fn history_guard_index(
    name: &str,
    signals: &HashMap<&str, usize>,
) -> Result<Option<usize>, String> {
    if name.is_empty() {
        return Ok(None);
    }
    signals
        .get(name)
        .copied()
        .map(Some)
        .ok_or_else(|| format!("history guard '{name}' is missing from the model"))
}

fn sequence_ends(
    sequence: &TIRSequence,
    start: usize,
    trace: &[Vec<u64>],
    signals: &HashMap<&str, usize>,
    remaining: &mut u64,
) -> Result<BTreeSet<usize>, String> {
    let mut matched = BTreeSet::from([start]);
    for term in &sequence.terms {
        let mut next = BTreeSet::new();
        for previous in matched {
            let first = previous + term.delay_from_previous as usize;
            let count = trace
                .len()
                .saturating_sub(first)
                .min(term.repeat_max as usize);
            if count < term.repeat_min as usize {
                continue;
            }
            for (offset, frame) in trace[first..first + count].iter().enumerate() {
                *remaining = remaining.checked_sub(1).ok_or_else(|| {
                    "sequence predicate replay exceeds the Rust BMC budget".to_owned()
                })?;
                if evaluate(&term.predicate, frame, signals)? == 0 {
                    break;
                }
                if offset + 1 >= term.repeat_min as usize {
                    next.insert(first + offset);
                }
            }
            if next.len() > super::MAX_SEQUENCE_ENDPOINTS {
                return Err("sequence replay endpoint count exceeds the Rust BMC budget".to_owned());
            }
        }
        matched = next;
    }
    Ok(matched)
}

fn direct_property_predicate(
    property: &TIRProperty,
    cover_goal: bool,
) -> Result<&TypedExpression, String> {
    let expected_kind = if cover_goal { "cover" } else { "assert" };
    if property.kind != expected_kind
        || !matches!(property.implication.as_str(), "" | "sequence")
        || property.consequent.is_some()
        || property.antecedent.terms.len() != 1
        || property.antecedent.terms[0].delay_from_previous != 0
        || property.antecedent.terms[0].repeat_min != 1
        || property.antecedent.terms[0].repeat_max != 1
    {
        return Err(
            "property is outside the direct single-sample assertion/cover subset".to_owned(),
        );
    }
    let predicate = &property.antecedent.terms[0].predicate;
    if predicate.width != 1 {
        return Err("property predicate is not one bit wide".to_owned());
    }
    Ok(predicate)
}

fn replay_signed_parameter_assignment(expression: &TypedExpression) -> Option<u64> {
    let constant = match (expression.kind.as_str(), expression.operands.as_slice()) {
        ("constant", []) => expression,
        ("assignment_resize", [operand])
            if expression.value == "assignment" && !expression.is_signed =>
        {
            operand
        }
        _ => return None,
    };
    if !constant.is_signed
        || constant.kind != "constant"
        || constant.width != 32
        || !constant.operands.is_empty()
        || !(1..=64).contains(&expression.width)
    {
        return None;
    }
    let integer: i32 = constant.value.parse().ok()?;
    let low = u64::from(u32::from_le_bytes(integer.to_le_bytes()));
    let mask = width_mask(expression.width);
    Some(if integer < 0 && expression.width > 32 {
        low | (mask & !u64::from(u32::MAX))
    } else {
        low & mask
    })
}

fn evaluate(
    expression: &TypedExpression,
    frame: &[u64],
    signals: &HashMap<&str, usize>,
) -> Result<u64, String> {
    let width = usize::try_from(expression.width)
        .ok()
        .filter(|width| (1..=64).contains(width))
        .ok_or_else(|| "expression width is outside 1 through 64".to_owned())?;
    let mask = width_mask(width as u64);
    match expression.kind.as_str() {
        "signal" | "history_ref" => signals
            .get(expression.value.as_str())
            .and_then(|index| frame.get(*index))
            .map(|value| value & mask)
            .ok_or_else(|| {
                format!(
                    "expression references unknown signal '{}'",
                    expression.value
                )
            }),
        "literal" | "constant" => parse_literal(&expression.value, width),
        "concatenation" if valid_concatenation(expression) => {
            let mut result = 0_u64;
            let mut shift = 0_u64;
            for operand in expression.operands.iter().rev() {
                result |= evaluate(operand, frame, signals)? << shift;
                shift += operand.width;
            }
            Ok(result)
        }
        "select" => {
            let (base, offset) = packed_select(expression)
                .ok_or("packed select requires an in-range constant offset")?;
            Ok((evaluate(base, frame, signals)? >> offset) & mask)
        }
        "casez_match"
            if expression.value == "masked-equality"
                && width == 1
                && expression.operands.len() == 3 =>
        {
            let selector_width = expression.operands[0].width;
            if !(1..=64).contains(&selector_width)
                || expression.operands[1].width != selector_width
                || expression.operands[2].width != selector_width
            {
                return Err("casez selector, pattern, and mask widths must match".to_owned());
            }
            let selector = evaluate(&expression.operands[0], frame, signals)?;
            let pattern = evaluate(&expression.operands[1], frame, signals)?;
            let mask = evaluate(&expression.operands[2], frame, signals)?;
            Ok(u64::from(((selector ^ pattern) & mask) == 0))
        }
        "unary" if expression.operands.len() == 1 => {
            let operand = evaluate(&expression.operands[0], frame, signals)?;
            match expression.value.as_str() {
                "!" => Ok(u64::from(operand == 0)),
                "~" => Ok(!operand & mask),
                "+" => Ok(operand & mask),
                "&" => Ok(u64::from(operand == mask)),
                "|" => Ok(u64::from(operand != 0)),
                "^" => Ok(u64::from((operand & mask).count_ones() % 2 == 1)),
                _ => Err(format!("unsupported unary operator '{}'", expression.value)),
            }
        }
        "binary" if matches!(expression.value.as_str(), "<<" | ">>" | "<<<" | ">>>") => {
            let (base, distance) = replay_shift_operands(expression)?;
            let value = evaluate(base, frame, signals)?;
            let distance = evaluate(distance, frame, signals)?.min(64) as u32;
            match expression.value.as_str() {
                "<<" | "<<<" => Ok(value.checked_shl(distance).unwrap_or(0) & mask),
                _ => Ok(value.checked_shr(distance).unwrap_or(0)),
            }
        }
        "binary" if expression.operands.len() == 2 => {
            let left = evaluate(&expression.operands[0], frame, signals)?;
            let right = evaluate(&expression.operands[1], frame, signals)?;
            match expression.value.as_str() {
                "&&" => Ok(u64::from(left != 0 && right != 0)),
                "||" => Ok(u64::from(left != 0 || right != 0)),
                "&" => Ok(left & right & mask),
                "|" => Ok((left | right) & mask),
                "^" => Ok((left ^ right) & mask),
                "~^" | "^~" => Ok(!(left ^ right) & mask),
                "==" => Ok(u64::from(left == right)),
                "!=" => Ok(u64::from(left != right)),
                "<" => Ok(u64::from(left < right)),
                "<=" => Ok(u64::from(left <= right)),
                ">" => Ok(u64::from(left > right)),
                ">=" => Ok(u64::from(left >= right)),
                "+" => Ok(left.wrapping_add(right) & mask),
                "-" => Ok(left.wrapping_sub(right) & mask),
                "*" => Ok(left.wrapping_mul(right) & mask),
                "**" if packed_power_operands(expression).is_some() => {
                    Ok(left.wrapping_pow(right as u32) & mask)
                }
                "/" => Ok(left.checked_div(right).unwrap_or(mask)),
                "%" => Ok(left.checked_rem(right).unwrap_or(left & mask)),
                _ => Err(format!(
                    "unsupported binary operator '{}'",
                    expression.value
                )),
            }
        }
        "conditional" if expression.operands.len() == 3 => {
            let condition = evaluate(&expression.operands[0], frame, signals)? != 0;
            let selected = if condition { 1 } else { 2 };
            Ok(evaluate(&expression.operands[selected], frame, signals)? & mask)
        }
        "assignment_resize" if expression.operands.len() == 1 => {
            Ok(evaluate(&expression.operands[0], frame, signals)? & mask)
        }
        _ => Err(format!("unsupported expression kind '{}'", expression.kind)),
    }
}

fn parse_literal(text: &str, width: usize) -> Result<u64, String> {
    let mask = width_mask(width as u64);
    let normalized = text.to_ascii_lowercase();
    if normalized == "'0" {
        return Ok(0);
    }
    if normalized == "'1" {
        return Ok(mask);
    }
    let (literal_width, radix, digits) = if let Some(apostrophe) = normalized.find('\'') {
        let literal_width = normalized[..apostrophe]
            .parse::<usize>()
            .map_err(|_| "malformed literal width".to_owned())?;
        let base = normalized
            .as_bytes()
            .get(apostrophe + 1)
            .copied()
            .ok_or_else(|| "missing literal base".to_owned())?;
        let radix = match base {
            b'b' => 2,
            b'o' => 8,
            b'd' => 10,
            b'h' => 16,
            _ => return Err("unsupported literal base".to_owned()),
        };
        (
            literal_width,
            radix,
            normalized
                .get(apostrophe + 2..)
                .ok_or_else(|| "malformed literal digits".to_owned())?,
        )
    } else {
        (width, 10, normalized.as_str())
    };
    if literal_width != width {
        return Err("literal width disagrees with expression width".to_owned());
    }
    let mut value = 0_u64;
    let mut saw_digit = false;
    for digit in digits.bytes().filter(|digit| *digit != b'_') {
        let number = match digit {
            b'0'..=b'9' => u32::from(digit - b'0'),
            b'a'..=b'f' => u32::from(digit - b'a' + 10),
            _ => return Err("literal has an unknown or invalid digit".to_owned()),
        };
        if number >= radix {
            return Err("literal digit is outside its radix".to_owned());
        }
        value = value
            .checked_mul(u64::from(radix))
            .and_then(|current| current.checked_add(u64::from(number)))
            .ok_or_else(|| "literal value exceeds 64 bits".to_owned())?;
        saw_digit = true;
    }
    if !saw_digit || value & !mask != 0 {
        return Err("literal value is malformed or exceeds its width".to_owned());
    }
    Ok(value)
}

const fn width_mask(width: u64) -> u64 {
    if width >= 64 {
        u64::MAX
    } else if width == 0 {
        0
    } else {
        (1_u64 << width) - 1
    }
}

#[cfg(test)]
mod tests {
    use super::validate_counterexample;
    use q3aformal_four_state::PackedValue;
    use q3aformal_model::{
        SourceLocation, TIREquation, TIRInitialValue, TIRModule, TIRProperty, TIRSequence,
        TIRSequenceAutomaton, TIRSequenceTerm, TIRSequenceTransition, TIRSignal, TypedExpression,
    };

    fn signal(name: &str, role: &str) -> TIRSignal {
        TIRSignal {
            name: name.to_owned(),
            width: 1,
            role: role.to_owned(),
            ..TIRSignal::default()
        }
    }

    fn packed_signal(name: &str, role: &str, width: u64) -> TIRSignal {
        TIRSignal {
            name: name.to_owned(),
            width,
            role: role.to_owned(),
            ..TIRSignal::default()
        }
    }

    fn property(predicate: TypedExpression) -> TIRProperty {
        let mut antecedent = TIRSequence::default();
        antecedent.terms.push(TIRSequenceTerm {
            predicate,
            ..TIRSequenceTerm::default()
        });
        TIRProperty {
            name: "p_safe".to_owned(),
            kind: "assert".to_owned(),
            clock: "clk".to_owned(),
            implication: "sequence".to_owned(),
            antecedent,
            ..TIRProperty::default()
        }
    }

    fn signal_expression(name: &str) -> TypedExpression {
        TypedExpression {
            kind: "signal".to_owned(),
            value: name.to_owned(),
            width: 1,
            ..TypedExpression::default()
        }
    }

    fn constant(value: bool) -> TypedExpression {
        TypedExpression {
            kind: "literal".to_owned(),
            value: if value { "1'b1" } else { "1'b0" }.to_owned(),
            width: 1,
            ..TypedExpression::default()
        }
    }

    fn masked_casez_match() -> TypedExpression {
        TypedExpression {
            kind: "casez_match".to_owned(),
            value: "masked-equality".to_owned(),
            width: 1,
            operands: vec![
                TypedExpression {
                    kind: "signal".to_owned(),
                    value: "sel".to_owned(),
                    width: 4,
                    ..TypedExpression::default()
                },
                TypedExpression {
                    kind: "literal".to_owned(),
                    value: "8".to_owned(),
                    width: 4,
                    ..TypedExpression::default()
                },
                TypedExpression {
                    kind: "literal".to_owned(),
                    value: "12".to_owned(),
                    width: 4,
                    ..TypedExpression::default()
                },
            ],
            ..TypedExpression::default()
        }
    }

    fn toggle_model() -> TIRModule {
        let mut module = TIRModule {
            name: "toggle".to_owned(),
            semantic_profile: "Q3A-P0-R0.9.1".to_owned(),
            clocks: vec!["clk".to_owned()],
            signals: vec![signal("clk", "input"), signal("q", "state")],
            ..TIRModule::default()
        };
        module.initial_values.push(TIRInitialValue::new_packed(
            "q".to_owned(),
            PackedValue::new(1, 0).unwrap(),
            SourceLocation::default(),
        ));
        module.next_state_equations.push(TIREquation {
            target: "q".to_owned(),
            target_width: 1,
            expression: constant(true),
            ..TIREquation::default()
        });
        module
    }

    #[test]
    fn cover_implication_requires_a_real_match_within_the_trace() {
        let cover = property(signal_expression("req"));
        let consequent = TIRSequence {
            terms: vec![
                TIRSequenceTerm {
                    delay_from_previous: 1,
                    repeat_max: 3,
                    predicate: constant(true),
                    ..TIRSequenceTerm::default()
                },
                TIRSequenceTerm {
                    predicate: signal_expression("ack"),
                    ..TIRSequenceTerm::default()
                },
            ],
            ..TIRSequence::default()
        };
        let signals = super::HashMap::from([("req", 0), ("ack", 1)]);
        let trace = [vec![1, 0], vec![0, 1], vec![0, 1]];
        let endpoint = |delta, trace: &[Vec<u64>]| {
            super::first_implication_cover(&cover, &consequent, delta, trace, &signals).unwrap()
        };
        assert_eq!(endpoint(0, &trace[..2]), Some(1));
        assert_eq!(endpoint(1, &trace[..2]), None);
        assert_eq!(endpoint(1, &trace), Some(2));
        assert_eq!(endpoint(0, &[vec![0, 0], vec![0, 1]]), None);
    }

    #[test]
    fn implication_replay_checks_each_guard_at_its_own_start_sample() {
        let mut assertion = property(constant(true));
        assertion.implication = "nonoverlapped".to_owned();
        assertion.split_history_guards = true;
        assertion.antecedent_history_guard_signal = "antecedent_valid".to_owned();
        assertion.consequent_history_guard_signal = "consequent_valid".to_owned();
        assertion.antecedent.terms[0].delay_from_previous = 1;
        let mut consequent = property(constant(false)).antecedent;
        consequent.terms[0].delay_from_previous = 1;
        assertion.consequent = Some(consequent);
        let signals = super::HashMap::from([("antecedent_valid", 0), ("consequent_valid", 1)]);
        let first = |antecedent_start, consequent_start, frames| {
            let trace = (0..frames)
                .map(|frame| {
                    vec![
                        u64::from(frame >= antecedent_start),
                        u64::from(frame >= consequent_start),
                    ]
                })
                .collect::<Vec<_>>();
            super::first_sequence_failure(
                &assertion,
                crate::BoundedAssertionWindow {
                    implication_delay: 1,
                    consequent_horizon: 1,
                    horizon: 3,
                },
                &trace,
                &signals,
            )
            .unwrap()
        };
        assert_eq!(first(0, 0, 6), Some(2));
        assert_eq!(first(1, 0, 6), Some(3));
        assert_eq!(first(0, 4, 6), Some(4));
        assert_eq!(first(0, 4, 5), None);
    }

    #[test]
    fn temporal_assumptions_check_closed_matches_even_with_longer_pending_matches() {
        let req = signal_expression("req");
        let mut assume = TIRProperty {
            name: "ack_follows_req".to_owned(),
            kind: "assume".to_owned(),
            clock: "clk".to_owned(),
            implication: "nonoverlapped".to_owned(),
            antecedent: TIRSequence {
                terms: vec![TIRSequenceTerm {
                    predicate: req.clone(),
                    repeat_max: 2,
                    ..TIRSequenceTerm::default()
                }],
                automaton: TIRSequenceAutomaton {
                    state_count: 2,
                    accepting_state: 1,
                    transitions: vec![TIRSequenceTransition {
                        predicate: req,
                        target_state: 1,
                        repeat_max: 2,
                        ..TIRSequenceTransition::default()
                    }],
                    ..TIRSequenceAutomaton::default()
                },
                path_lengths: vec![1],
            },
            consequent: Some(property(signal_expression("ack")).antecedent),
            ..TIRProperty::default()
        };
        let mut module = TIRModule {
            clocks: vec!["clk".to_owned()],
            signals: vec![
                signal("clk", "input"),
                signal("req", "input"),
                signal("ack", "input"),
            ],
            properties: vec![assume.clone()],
            ..TIRModule::default()
        };
        let pending = [vec![0, 1, 0]];
        assert!(super::validate_bounded_environment(&module, &pending).is_ok());
        let failed = [vec![0, 1, 0], vec![0, 1, 0]];
        let error = super::validate_bounded_environment(&module, &failed).unwrap_err();
        assert!(error.contains("assumption 'ack_follows_req' is false at frame 1"));
        // Induction leaves this whole attempt open until both possible
        // consequent starts are in the trace, unlike ordinary BMC.
        let closed = [failed[0].clone(), failed[1].clone(), vec![0, 0, 1]];
        for initialized in [true, false] {
            assert!(super::validate_induction_environment(&module, &failed, initialized).is_ok());
            let error =
                super::validate_induction_environment(&module, &closed, initialized).unwrap_err();
            assert!(error.contains("assumption 'ack_follows_req' is false at frame 0"));
        }
        let matched = [vec![0, 1, 0], vec![0, 1, 1]];
        assert!(super::validate_bounded_environment(&module, &matched).is_ok());

        // A standalone sequence checks only attempts whose full horizon fits.
        assume.implication = "sequence".to_owned();
        assume.consequent = None;
        module.properties[0] = assume;
        let missing = [vec![0, 0, 0], vec![0, 1, 0]];
        assert!(super::validate_bounded_environment(&module, &missing[..1]).is_ok());
        let error = super::validate_bounded_environment(&module, &missing).unwrap_err();
        assert!(error.contains("is false at frame 0"));
        let satisfied = [vec![0, 1, 0], vec![0, 0, 0]];
        assert!(super::validate_bounded_environment(&module, &satisfied).is_ok());
    }

    #[test]
    fn sampled_assumptions_check_only_valid_and_complete_attempts() {
        let implication =
            include_str!("../../source-manager/fixtures/lower-history-implication/reference.json");
        let direct = include_str!("../../source-manager/fixtures/pdr-pipeline-tir.json");
        for (serialized, name, frame) in [
            (direct, "p_bad", 2),
            (implication, "p_ante", 2),
            (implication, "p_cons", 1),
            (implication, "p_sequence", 0),
        ] {
            let mut module = q3aformal_model::parse_tir_model_for_replay(serialized).unwrap();
            let bound = if name == "p_sequence" { 2 } else { frame };
            let result =
                super::super::check_direct_assertion(&module, name, bound, Default::default())
                    .unwrap();
            assert_eq!(result.counterexample_frame, Some(frame), "{name}");
            let trace = result.counterexample_trace;
            module
                .properties
                .iter_mut()
                .find(|property| property.name == name)
                .unwrap()
                .kind = "assume".to_owned();
            assert!(
                super::validate_bounded_environment(&module, &trace[..bound as usize]).is_ok(),
                "{name}"
            );
            let error = super::validate_bounded_environment(&module, &trace).unwrap_err();
            assert!(
                error.contains(&format!("assumption '{name}' is false at frame {frame}")),
                "{error}"
            );
        }
    }

    #[test]
    fn accepts_a_trace_that_satisfies_initial_and_next_state_equations() {
        let mut module = toggle_model();
        module.properties.push(property(TypedExpression {
            kind: "unary".to_owned(),
            value: "!".to_owned(),
            width: 1,
            operands: vec![signal_expression("q")],
            ..TypedExpression::default()
        }));
        assert!(validate_counterexample(&module, "p_safe", &[vec![0, 0], vec![0, 1]], 1).is_ok());
    }

    #[test]
    fn rejects_initial_value_mismatch() {
        let mut module = toggle_model();
        module.properties.push(property(signal_expression("q")));
        let error = validate_counterexample(&module, "p_safe", &[vec![0, 1]], 0).unwrap_err();
        assert!(error.contains("initial value"));
    }

    #[test]
    fn rejects_a_trace_that_violates_the_next_state_equation() {
        let mut module = toggle_model();
        module.properties.push(property(signal_expression("q")));
        let error =
            validate_counterexample(&module, "p_safe", &[vec![0, 0], vec![0, 0]], 1).unwrap_err();
        assert!(error.contains("next-state"));
    }

    #[test]
    fn replays_multi_bit_casez_next_state_and_rejects_an_invalid_selector_match() {
        let mut module = TIRModule {
            name: "casez_state".to_owned(),
            semantic_profile: "Q3A-P0-R0.9.1".to_owned(),
            clocks: vec!["clk".to_owned()],
            signals: vec![
                signal("clk", "input"),
                packed_signal("sel", "input", 4),
                signal("q", "state"),
            ],
            ..TIRModule::default()
        };
        module.next_state_equations.push(TIREquation {
            target: "q".to_owned(),
            target_width: 1,
            expression: masked_casez_match(),
            ..TIREquation::default()
        });
        module.properties.push(property(constant(false)));

        assert!(
            validate_counterexample(&module, "p_safe", &[vec![0, 8, 0], vec![0, 8, 1]], 0).is_ok()
        );
        let error = validate_counterexample(&module, "p_safe", &[vec![0, 0, 0], vec![0, 0, 1]], 0)
            .unwrap_err();
        assert!(error.contains("next-state"));
    }

    #[test]
    fn replays_packed_multiply_and_rejects_an_incorrect_output() {
        let mut module = TIRModule {
            name: "multiply_output".to_owned(),
            semantic_profile: "Q3A-P0-R0.10".to_owned(),
            clocks: vec!["clk".to_owned()],
            signals: vec![
                signal("clk", "input"),
                packed_signal("a", "input", 3),
                packed_signal("b", "input", 3),
                packed_signal("p", "output", 3),
            ],
            ..TIRModule::default()
        };
        let product = TypedExpression {
            kind: "binary".to_owned(),
            value: "*".to_owned(),
            width: 3,
            operands: vec![
                TypedExpression {
                    kind: "signal".to_owned(),
                    value: "a".to_owned(),
                    width: 3,
                    ..TypedExpression::default()
                },
                TypedExpression {
                    kind: "signal".to_owned(),
                    value: "b".to_owned(),
                    width: 3,
                    ..TypedExpression::default()
                },
            ],
            ..TypedExpression::default()
        };
        module.combinational_equations.push(TIREquation {
            target: "p".to_owned(),
            target_width: 3,
            expression: product,
            ..TIREquation::default()
        });
        module.properties.push(property(TypedExpression {
            kind: "binary".to_owned(),
            value: "==".to_owned(),
            width: 1,
            operands: vec![
                TypedExpression {
                    kind: "signal".to_owned(),
                    value: "p".to_owned(),
                    width: 3,
                    ..TypedExpression::default()
                },
                TypedExpression {
                    kind: "literal".to_owned(),
                    value: "3'b000".to_owned(),
                    width: 3,
                    ..TypedExpression::default()
                },
            ],
            ..TypedExpression::default()
        }));

        assert!(validate_counterexample(&module, "p_safe", &[vec![0, 2, 3, 6]], 0).is_ok());
        let error = validate_counterexample(&module, "p_safe", &[vec![0, 2, 3, 7]], 0).unwrap_err();
        assert!(error.contains("combinational"));
    }

    #[test]
    fn rejects_a_trace_that_violates_a_combinational_equation() {
        let mut module = TIRModule {
            name: "constant_output".to_owned(),
            semantic_profile: "Q3A-P0-R0.9.1".to_owned(),
            clocks: vec!["clk".to_owned()],
            signals: vec![signal("clk", "input"), signal("ready", "output")],
            ..TIRModule::default()
        };
        module.combinational_equations.push(TIREquation {
            target: "ready".to_owned(),
            target_width: 1,
            expression: constant(false),
            ..TIREquation::default()
        });
        module.properties.push(property(TypedExpression {
            kind: "unary".to_owned(),
            value: "!".to_owned(),
            width: 1,
            operands: vec![signal_expression("ready")],
            ..TypedExpression::default()
        }));
        let error = validate_counterexample(&module, "p_safe", &[vec![0, 1]], 0).unwrap_err();
        assert!(error.contains("combinational"));
    }

    #[test]
    fn rejects_a_non_first_assertion_failure_frame() {
        let mut module = TIRModule {
            name: "held_low".to_owned(),
            semantic_profile: "Q3A-P0-R0.9.1".to_owned(),
            clocks: vec!["clk".to_owned()],
            signals: vec![signal("clk", "input"), signal("q", "state")],
            ..TIRModule::default()
        };
        module.initial_values.push(TIRInitialValue::new_packed(
            "q".to_owned(),
            PackedValue::new(1, 0).unwrap(),
            SourceLocation::default(),
        ));
        module.next_state_equations.push(TIREquation {
            target: "q".to_owned(),
            target_width: 1,
            expression: constant(false),
            ..TIREquation::default()
        });
        module.properties.push(property(signal_expression("q")));
        let error =
            validate_counterexample(&module, "p_safe", &[vec![0, 0], vec![0, 0]], 1).unwrap_err();
        assert!(error.contains("first failing"));
    }

    #[test]
    fn induction_replay_reports_attempt_start_and_checks_the_complete_horizon() {
        let model = q3aformal_model::parse_tir_model_for_replay(include_str!(
            "../../source-manager/fixtures/lower-hierarchy-fixed-temporal/reference.json"
        ))
        .unwrap();
        let frames = |values: [u64; 4]| values.map(|a| vec![0, a, a]);
        let trace = frames([0, 1, 1, 0]);
        assert_eq!(
            super::validate_induction_base(&model, "p_hold", &trace, 2),
            Ok(1)
        );
        assert_eq!(
            super::validate_induction_step(&model, "p_hold", &trace, 1),
            Ok(())
        );
        assert!(
            super::validate_induction_step(&model, "p_hold", &trace[..3], 1)
                .unwrap_err()
                .contains("frame count")
        );
        assert!(
            super::validate_induction_step(&model, "p_hold", &frames([1, 1, 0, 0]), 1)
                .unwrap_err()
                .contains("hypothesis is false at frame 0")
        );
    }
}
