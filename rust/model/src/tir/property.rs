use crate::common::SourceLocation;
use crate::expression::TypedExpression;
use crate::tir::sequence::TIRSequence;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct TIRProperty {
    pub name: String,
    pub kind: String,
    pub clock: String,
    pub implication: String,
    /// Legacy property-wide guard fields retained for bundle compatibility.
    pub history_guard_delay: u64,
    pub history_guard_signal: String,
    /// T-IR 0.4+ operand-specific guards coexist with the legacy fields.
    pub split_history_guards: bool,
    pub antecedent_history_guard_delay: u64,
    pub antecedent_history_guard_signal: String,
    pub consequent_history_guard_delay: u64,
    pub consequent_history_guard_signal: String,
    pub antecedent: TIRSequence,
    pub consequent: Option<TIRSequence>,
    pub location: SourceLocation,
    pub disable_iff: Option<TypedExpression>,
    pub falling_edge: bool,
}
