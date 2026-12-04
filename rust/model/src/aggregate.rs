//! Packed aggregate metadata shared by elaboration and T-IR values.

use crate::common::{PackedBounds, PackedDimension};
use q3aformal_four_state::PackedValue;
use std::collections::BTreeMap;
use std::sync::Arc;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct PackedMember {
    pub offset: u64,
    pub width: u64,
    pub is_signed: bool,
    pub bounds: Option<PackedBounds>,
    pub dimensions: Vec<PackedDimension>,
    pub enum_type: Option<String>,
    pub union_member: bool,
}

/// Ordered packed members use `BTreeMap` to match C++ `std::map` ordering.
pub type PackedMembers = BTreeMap<String, PackedMember>;

/// A null C++ shared pointer differs from a present, empty vector, so the
/// optional layer is retained. The shared payload is immutable by convention.
pub type ConstantArrayElements = Option<Arc<Vec<PackedValue>>>;
