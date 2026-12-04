#![forbid(unsafe_code)]

//! Dependency-free packed and four-state word operations for Q3AFORMAL.
//!
//! This crate intentionally implements only the value layer. It does not
//! encode T-IR, SAT queries, assertions, or proof artifacts.

mod error;
pub mod packed_value;
pub mod word;

pub use error::{ErrorKind, ValueError};
pub use packed_value::{ceiling_log2, PackedValue};
pub use word::{
    add_subtract, bit_and, bit_not, bit_or, bit_xor, case_match, concatenate, conditional, divide,
    equal, indexed_result_delta, less_than, logical_and, logical_not, logical_or, multiply,
    offset_packed_index, offset_word_index, packed_index, reduce_and, reduce_or, reduce_xor, shift,
    truth, wildcard_equal, CaseMode, Logic, Shift, Word,
};
