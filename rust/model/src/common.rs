//! Small shared source and packed-type value metadata.

/// Source coordinates use one-based line and column values and a zero-based
/// byte offset, matching `frontend::SourceLocation`.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct SourceLocation {
    pub file: String,
    pub line: usize,
    pub column: usize,
    pub byte_offset: usize,
}

impl Default for SourceLocation {
    fn default() -> Self {
        Self {
            file: String::new(),
            line: 1,
            column: 1,
            byte_offset: 0,
        }
    }
}

/// Declared left and right indices of a packed dimension.
///
/// Direction is significant: `(7, 0)` and `(0, 7)` have the same extent but
/// represent different declared index ordering.
pub type PackedBounds = (i64, i64);

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct PackedDimension {
    pub bounds: PackedBounds,
    pub signed_element: bool,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct AsyncResetSyntax {
    pub signal: String,
    pub active_high: bool,
}
