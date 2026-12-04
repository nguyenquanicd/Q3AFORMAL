use crate::aggregate::{ConstantArrayElements, PackedMembers};
use crate::common::{PackedBounds, PackedDimension, SourceLocation};
use q3aformal_four_state::PackedValue;
use std::sync::Arc;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct UnpackedMemoryShape {
    pub first: i64,
    pub last: i64,
    pub element_width: u64,
    pub element_signed: bool,
    pub descending: bool,
    pub element_packed_bounds: Option<PackedBounds>,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct TIRSignal {
    pub name: String,
    pub width: u64,
    pub is_signed: bool,
    pub role: String,
    pub location: SourceLocation,
    pub packed_left_index: Option<i64>,
    pub packed_right_index: Option<i64>,
    /// Source-only member metadata; the C++ serializer normalizes expressions
    /// as slices rather than serializing this member map directly.
    pub packed_members: PackedMembers,
    pub unpacked_memory: Option<UnpackedMemoryShape>,
    pub packed_dimensions: Vec<PackedDimension>,
    pub unpacked_array: bool,
    pub enum_type: Option<String>,
}

impl TIRSignal {
    /// Mirrors the C++ convenience constructor. `unpacked_memory` remains
    /// independently settable because it is not an argument to that overload.
    #[allow(clippy::too_many_arguments)]
    pub fn new(
        signal_name: String,
        signal_width: u64,
        signal_is_signed: bool,
        signal_role: String,
        signal_location: SourceLocation,
        packed_left: Option<i64>,
        packed_right: Option<i64>,
        members: PackedMembers,
        dimensions: Vec<PackedDimension>,
        unpacked: bool,
        enum_id: Option<String>,
    ) -> Self {
        Self {
            name: signal_name,
            width: signal_width,
            is_signed: signal_is_signed,
            role: signal_role,
            location: signal_location,
            packed_left_index: packed_left,
            packed_right_index: packed_right,
            packed_members: members,
            unpacked_memory: None,
            packed_dimensions: dimensions,
            unpacked_array: unpacked,
            enum_type: enum_id,
        }
    }
}

#[derive(Clone, Debug, Default)]
pub struct TIRConstant {
    pub name: String,
    pub kind: String,
    pub value: i64,
    pub width: u64,
    pub is_signed: bool,
    pub location: SourceLocation,
    pub packed_bounds: Option<PackedBounds>,
    pub wide_value: Option<PackedValue>,
    /// `None` preserves a null C++ shared pointer; `Some(Arc::new(map))`
    /// preserves a present map, including an empty one.
    pub packed_members: Option<Arc<PackedMembers>>,
    pub packed_dimensions: Vec<PackedDimension>,
    pub unpacked_array: bool,
    pub enum_type: Option<String>,
    pub array_elements: ConstantArrayElements,
}
