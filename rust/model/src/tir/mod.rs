//! T-IR 0.5 data structures. Algorithms and wire serialization live elsewhere.

mod equation;
mod module;
mod property;
mod sequence;
mod signal;

pub use equation::TIREquation;
pub use module::{InitialValueError, TIRHistoryGuard, TIRInitialValue, TIRModule};
pub use property::TIRProperty;
pub use sequence::{
    TIRSequence, TIRSequenceAutomaton, TIRSequencePath, TIRSequenceTerm, TIRSequenceTransition,
};
pub use signal::{TIRConstant, TIRSignal, UnpackedMemoryShape};
