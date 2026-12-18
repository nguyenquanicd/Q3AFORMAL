#![forbid(unsafe_code)]

//! Owned value types shared by the Q3AFORMAL frontend and lowering layers.
//!
//! This crate defines data and constructors only. It does not parse or lower
//! RTL, serialize T-IR, build proof queries, or implement proof behavior.

pub mod aggregate;
pub mod common;
pub mod deserialize;
pub mod expression;
pub mod serialize;
pub mod tir;

pub use aggregate::{ConstantArrayElements, PackedMember, PackedMembers};
pub use common::{AsyncResetSyntax, PackedBounds, PackedDimension, SourceLocation};
pub use deserialize::parse_tir_model_for_replay;
pub use expression::TypedExpression;
pub use serialize::{serialize_tir, serialize_tir_with_encoding};
pub use tir::{
    antecedent_history_guard, bounded_induction_property_horizon, bounded_scalar_sequence_horizon,
    consequent_history_guard, cover_window, expression_semantic_key, fixed_sequence_horizon,
    is_same_sample_sequence, sequence_maximum_offset, sequence_paths, InitialValueError,
    PropertySignalIndex, SequenceShapeError, TIRConstant, TIRCoverWindow, TIREquation,
    TIRHistoryGuard, TIRInitialValue, TIRModule, TIRProperty, TIRSequence, TIRSequenceAutomaton,
    TIRSequencePath, TIRSequenceTerm, TIRSequenceTransition, TIRSignal, UnpackedMemoryShape,
};
