//! Typed expression data carried by RTL equations and SVA sequences.

use crate::common::SourceLocation;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct TypedExpression {
    pub kind: String,
    pub value: String,
    pub width: u64,
    pub is_signed: bool,
    pub location: SourceLocation,
    pub operands: Vec<TypedExpression>,
    pub enum_type: Option<String>,
    /// Source-only marker for reads crossing a function's lexical boundary.
    pub module_capture: bool,
}
