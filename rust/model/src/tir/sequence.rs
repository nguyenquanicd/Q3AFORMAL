use super::property::TIRProperty;
use crate::common::SourceLocation;
use crate::expression::TypedExpression;
use std::fmt;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct TIRSequenceTerm {
    pub delay_from_previous: u64,
    pub repeat_min: u64,
    pub repeat_max: u64,
    pub predicate: TypedExpression,
    pub location: SourceLocation,
}

impl TIRSequenceTerm {
    pub fn new() -> Self {
        Self::default()
    }
}

impl Default for TIRSequenceTerm {
    fn default() -> Self {
        Self {
            delay_from_previous: 0,
            repeat_min: 1,
            repeat_max: 1,
            predicate: TypedExpression::default(),
            location: SourceLocation::default(),
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct TIRSequenceTransition {
    pub source_state: u64,
    pub target_state: u64,
    pub delay_cycles: u64,
    pub repeat_min: u64,
    pub repeat_max: u64,
    pub predicate: TypedExpression,
    pub location: SourceLocation,
}

impl TIRSequenceTransition {
    pub fn new() -> Self {
        Self::default()
    }
}

impl Default for TIRSequenceTransition {
    fn default() -> Self {
        Self {
            source_state: 0,
            target_state: 0,
            delay_cycles: 0,
            repeat_min: 1,
            repeat_max: 1,
            predicate: TypedExpression::default(),
            location: SourceLocation::default(),
        }
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct TIRSequenceAutomaton {
    pub state_count: u64,
    pub start_state: u64,
    pub accepting_state: u64,
    pub transitions: Vec<TIRSequenceTransition>,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct TIRSequence {
    pub terms: Vec<TIRSequenceTerm>,
    pub automaton: TIRSequenceAutomaton,
    /// Construction metadata retained independently of serialized automata.
    pub path_lengths: Vec<usize>,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct TIRSequencePath {
    pub begin: usize,
    pub end: usize,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct SequenceShapeError {
    message: String,
}

impl SequenceShapeError {
    fn new(message: impl Into<String>) -> Self {
        Self {
            message: message.into(),
        }
    }
}

impl fmt::Display for SequenceShapeError {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(&self.message)
    }
}

impl std::error::Error for SequenceShapeError {}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct TIRCoverWindow {
    pub minimum: u64,
    pub maximum: u64,
}

/// Split the serialized linear-path sequence automaton into its path ranges.
/// The representation uses transitions in path order; each transition to the
/// accepting state terminates one path and restarts at state zero.
pub fn sequence_paths(sequence: &TIRSequence) -> Result<Vec<TIRSequencePath>, SequenceShapeError> {
    let automaton = &sequence.automaton;
    if sequence.terms.is_empty()
        || sequence.terms.len() != automaton.transitions.len()
        || automaton.start_state != 0
        || automaton.accepting_state == 0
        || automaton.accepting_state > sequence.terms.len() as u64
        || automaton.state_count != automaton.accepting_state + 1
    {
        return Err(SequenceShapeError::new(
            "invalid sequence start, accepting state or term count",
        ));
    }
    let mut paths = Vec::new();
    let mut from = 0_u64;
    let mut next_internal = 1_u64;
    let mut begin = 0_usize;
    for (index, edge) in automaton.transitions.iter().enumerate() {
        if edge.source_state != from {
            return Err(SequenceShapeError::new(
                "invalid sequence automaton path order",
            ));
        }
        if edge.target_state == automaton.accepting_state {
            paths.push(TIRSequencePath {
                begin,
                end: index + 1,
            });
            begin = index + 1;
            from = 0;
        } else {
            if edge.target_state != next_internal || next_internal >= automaton.accepting_state {
                return Err(SequenceShapeError::new(
                    "invalid sequence automaton path order",
                ));
            }
            from = next_internal;
            next_internal = next_internal
                .checked_add(1)
                .ok_or_else(|| SequenceShapeError::new("sequence state count overflows"))?;
        }
    }
    if begin != sequence.terms.len() || next_internal != automaton.accepting_state {
        return Err(SequenceShapeError::new(
            "incomplete sequence automaton path",
        ));
    }
    Ok(paths)
}

/// Validate transition/term identity and compute the largest finite sample
/// offset. When `maximum_paths` is set, also reject sequences whose bounded
/// repetition choices would exceed that path count.
pub fn sequence_maximum_offset(
    sequence: &TIRSequence,
    maximum_paths: Option<u64>,
) -> Result<u64, SequenceShapeError> {
    let mut maximum = 0_u64;
    let mut total_paths = 0_u64;
    for path in sequence_paths(sequence)? {
        let mut offset = 0_u64;
        let mut expansions = 1_u64;
        for index in path.begin..path.end {
            let edge = &sequence.automaton.transitions[index];
            let term = &sequence.terms[index];
            if edge.repeat_min == 0
                || edge.repeat_max < edge.repeat_min
                || edge.delay_cycles != term.delay_from_previous
                || edge.repeat_min != term.repeat_min
                || edge.repeat_max != term.repeat_max
                || edge.predicate.width != 1
                || expression_semantic_key(&edge.predicate)
                    != expression_semantic_key(&term.predicate)
            {
                return Err(SequenceShapeError::new(
                    "sequence term and automaton transition disagree",
                ));
            }
            if let Some(cap) = maximum_paths {
                let choices = edge
                    .repeat_max
                    .checked_sub(edge.repeat_min)
                    .and_then(|difference| difference.checked_add(1))
                    .ok_or_else(|| SequenceShapeError::new("sequence path count overflows"))?;
                if expansions > cap / choices {
                    return Err(SequenceShapeError::new(format!(
                        "sequence expansion exceeds {cap} paths"
                    )));
                }
                expansions = expansions
                    .checked_mul(choices)
                    .ok_or_else(|| SequenceShapeError::new("sequence path count overflows"))?;
            }
            let repetitions = edge.repeat_max - 1;
            offset = offset
                .checked_add(edge.delay_cycles)
                .and_then(|value| value.checked_add(repetitions))
                .ok_or_else(|| {
                    SequenceShapeError::new("sequence offset overflows the supported range")
                })?;
        }
        if let Some(cap) = maximum_paths {
            total_paths = total_paths
                .checked_add(expansions)
                .filter(|total| *total <= cap)
                .ok_or_else(|| {
                    SequenceShapeError::new(format!("sequence expansion exceeds {cap} paths"))
                })?;
        }
        maximum = maximum.max(offset);
    }
    Ok(maximum)
}

/// C++-compatible semantic key that excludes source locations and lowering-only metadata.
pub fn expression_semantic_key(expression: &TypedExpression) -> String {
    let mut key = format!(
        "{}:{}:{}:{}(",
        expression.kind,
        expression.value,
        expression.width,
        if expression.is_signed { "s" } else { "u" }
    );
    for operand in &expression.operands {
        key.push_str(&expression_semantic_key(operand));
        key.push(';');
    }
    key.push(')');
    key
}

/// Return the maximum horizon accepted by the bounded scalar-sequence profile.
pub fn bounded_scalar_sequence_horizon(sequence: &TIRSequence) -> Option<u64> {
    sequence_maximum_offset(sequence, None)
        .ok()
        .filter(|horizon| *horizon <= 10_000)
}

/// Whether every term in this sequence is sampled on the same frame.
pub fn is_same_sample_sequence(sequence: &TIRSequence) -> bool {
    bounded_scalar_sequence_horizon(sequence) == Some(0)
        && sequence.automaton.state_count == sequence.terms.len() as u64 + 1
}

/// Return a fixed horizon only for a single linear path with exact repetition
/// counts on every term, matching the compact sequence-monitor eligibility rule.
pub fn fixed_sequence_horizon(sequence: &TIRSequence) -> Option<u64> {
    let horizon = bounded_scalar_sequence_horizon(sequence)?;
    if sequence_paths(sequence).ok()?.len() != 1
        || sequence
            .terms
            .iter()
            .any(|term| term.repeat_min != term.repeat_max)
    {
        return None;
    }
    Some(horizon)
}

/// Recognize the compact three-term bounded cover window used by the PDR
/// sequence monitor. Other cover shapes return `None` for general lowering.
pub fn cover_window(property: &TIRProperty) -> Option<TIRCoverWindow> {
    const MAXIMUM_COMPACT_COVER_OFFSET: u64 = 1024;
    let sequence = &property.antecedent;
    if property.kind != "cover"
        || property.consequent.is_some()
        || sequence.terms.len() != 3
        || sequence_paths(sequence).ok()?.len() != 1
    {
        return None;
    }
    let first = &sequence.terms[0];
    let gap = &sequence.terms[1];
    let last = &sequence.terms[2];
    let scalar = |term: &TIRSequenceTerm| {
        term.delay_from_previous == 0 && term.repeat_min == 1 && term.repeat_max == 1
    };
    if !scalar(first)
        || !scalar(last)
        || gap.repeat_min != 1
        || gap.repeat_max <= 1
        || gap.predicate.kind != "literal"
        || gap.predicate.value != "1'b1"
        || gap.delay_from_previous > MAXIMUM_COMPACT_COVER_OFFSET
        || gap.repeat_max - 1 > MAXIMUM_COMPACT_COVER_OFFSET - gap.delay_from_previous
    {
        return None;
    }
    Some(TIRCoverWindow {
        minimum: gap.delay_from_previous,
        maximum: gap.delay_from_previous + gap.repeat_max - 1,
    })
}

/// Select the history guard attached to the antecedent operand, preserving
/// the legacy property-wide field when operand-specific guards are absent.
pub fn antecedent_history_guard(property: &TIRProperty) -> &str {
    if property.split_history_guards {
        &property.antecedent_history_guard_signal
    } else {
        &property.history_guard_signal
    }
}

/// Select the history guard attached to the consequent operand, preserving
/// the legacy property-wide field when operand-specific guards are absent.
pub fn consequent_history_guard(property: &TIRProperty) -> &str {
    if property.split_history_guards {
        &property.consequent_history_guard_signal
    } else {
        &property.history_guard_signal
    }
}

/// Return the finite history horizon accepted by the bounded induction profile.
/// This is structural eligibility only; it does not prove or match the property.
pub fn bounded_induction_property_horizon(property: &TIRProperty) -> Option<u64> {
    const MAXIMUM_HORIZON: u64 = 10_000;
    if let Some(consequent) = &property.consequent {
        if property.implication != "overlapped" && property.implication != "nonoverlapped" {
            return None;
        }
        if property.kind != "assert" && property.kind != "assume" {
            return None;
        }
        let antecedent_horizon = bounded_scalar_sequence_horizon(&property.antecedent)?;
        let consequent_horizon = bounded_scalar_sequence_horizon(consequent)?;
        let delayed_operand = antecedent_horizon != 0 || consequent_horizon != 0;
        if !property.split_history_guards
            && !property.history_guard_signal.is_empty()
            && (property.implication != "overlapped" || delayed_operand)
        {
            return None;
        }
        let implication_delta = u64::from(property.implication == "nonoverlapped");
        if antecedent_horizon > MAXIMUM_HORIZON - implication_delta
            || consequent_horizon > MAXIMUM_HORIZON - implication_delta - antecedent_horizon
        {
            return None;
        }
        return Some(antecedent_horizon + implication_delta + consequent_horizon);
    }

    if !property.implication.is_empty() && property.implication != "sequence" {
        return None;
    }
    if property.kind != "assert" && property.kind != "assume" {
        return None;
    }
    let horizon = bounded_scalar_sequence_horizon(&property.antecedent)?;
    if horizon != 0 && !property.split_history_guards && !property.history_guard_signal.is_empty() {
        return None;
    }
    Some(horizon)
}
