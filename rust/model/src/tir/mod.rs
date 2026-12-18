//! T-IR 0.5 data structures and sequence-shape validation helpers.
//!
//! Wire serialization and proof/query construction live in separate crates.

mod equation;
mod module;
mod property;
mod sequence;
mod signal;

pub use equation::TIREquation;
pub use module::{InitialValueError, TIRHistoryGuard, TIRInitialValue, TIRModule};
pub use property::{PropertySignalIndex, TIRProperty};
pub use sequence::{
    antecedent_history_guard, bounded_induction_property_horizon, bounded_scalar_sequence_horizon,
    consequent_history_guard, cover_window, expression_semantic_key, fixed_sequence_horizon,
    is_same_sample_sequence, sequence_maximum_offset, sequence_paths, SequenceShapeError,
    TIRCoverWindow, TIRSequence, TIRSequenceAutomaton, TIRSequencePath, TIRSequenceTerm,
    TIRSequenceTransition,
};
pub use signal::{TIRConstant, TIRSignal, UnpackedMemoryShape};
