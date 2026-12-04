use crate::common::SourceLocation;
use crate::expression::TypedExpression;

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
