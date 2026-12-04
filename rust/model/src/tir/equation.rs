use crate::common::{AsyncResetSyntax, SourceLocation};
use crate::expression::TypedExpression;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct TIREquation {
    pub target: String,
    pub target_width: u64,
    pub expression: TypedExpression,
    pub location: SourceLocation,
    pub falling_edge: bool,
    pub four_state_async_reset: Option<AsyncResetSyntax>,
}
