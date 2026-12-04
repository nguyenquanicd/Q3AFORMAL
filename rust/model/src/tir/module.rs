use crate::common::SourceLocation;
use crate::tir::equation::TIREquation;
use crate::tir::property::TIRProperty;
use crate::tir::signal::{TIRConstant, TIRSignal};
use q3aformal_four_state::PackedValue;
use std::collections::BTreeMap;
use std::error::Error;
use std::fmt;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct TIRHistoryGuard {
    pub clock: String,
    pub delay: u64,
    pub valid_signal: String,
    pub state_chain: Vec<String>,
}

#[derive(Clone, Debug)]
pub struct TIRInitialValue {
    pub signal: String,
    pub value: PackedValue,
    pub location: SourceLocation,
}

impl Default for TIRInitialValue {
    fn default() -> Self {
        Self {
            signal: String::new(),
            value: PackedValue::new(1, 0).expect("one-bit zero is a valid packed value"),
            location: SourceLocation::default(),
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct InitialValueError {
    value: u64,
}

impl InitialValueError {
    pub fn value(&self) -> u64 {
        self.value
    }
}

impl fmt::Display for InitialValueError {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str("one-bit T-IR initial value must be zero or one")
    }
}

impl Error for InitialValueError {}

impl TIRInitialValue {
    /// Constructs the C++ one-bit overload and rejects values outside 0/1.
    pub fn new_bit(
        signal_name: String,
        bit_value: u64,
        source: SourceLocation,
    ) -> Result<Self, InitialValueError> {
        if bit_value > 1 {
            return Err(InitialValueError { value: bit_value });
        }
        let value = PackedValue::new(1, bit_value)
            .expect("validated one-bit initial value is a valid packed value");
        Ok(Self {
            signal: signal_name,
            value,
            location: source,
        })
    }

    /// Constructs the packed-value overload without narrowing its width.
    pub fn new_packed(
        signal_name: String,
        packed_value: PackedValue,
        source: SourceLocation,
    ) -> Self {
        Self {
            signal: signal_name,
            value: packed_value,
            location: source,
        }
    }
}

#[derive(Clone, Debug)]
pub struct TIRModule {
    pub schema_version: String,
    pub semantic_profile: String,
    pub input_hash: String,
    pub name: String,
    pub signals: Vec<TIRSignal>,
    pub parameters: Vec<TIRConstant>,
    pub clocks: Vec<String>,
    pub history_guards: Vec<TIRHistoryGuard>,
    pub initial_values: Vec<TIRInitialValue>,
    pub properties: Vec<TIRProperty>,
    pub combinational_equations: Vec<TIREquation>,
    pub next_state_equations: Vec<TIREquation>,
    pub cnf_encoding: String,
    pub four_state_async_resets: BTreeMap<String, bool>,
    pub four_state_falling_edge: bool,
    pub four_state_rising_edge_used: bool,
}

impl Default for TIRModule {
    fn default() -> Self {
        Self {
            schema_version: "Q3A-TIR-0.5".to_owned(),
            semantic_profile: String::new(),
            input_hash: String::new(),
            name: String::new(),
            signals: Vec::new(),
            parameters: Vec::new(),
            clocks: Vec::new(),
            history_guards: Vec::new(),
            initial_values: Vec::new(),
            properties: Vec::new(),
            combinational_equations: Vec::new(),
            next_state_equations: Vec::new(),
            cnf_encoding: String::new(),
            four_state_async_resets: BTreeMap::new(),
            four_state_falling_edge: false,
            four_state_rising_edge_used: false,
        }
    }
}

impl TIRModule {
    pub fn four_state_mixed_edges(&self) -> bool {
        self.four_state_falling_edge && self.four_state_rising_edge_used
    }
}

#[cfg(test)]
mod tests {
    use super::{InitialValueError, TIRInitialValue, TIRModule};
    use crate::common::SourceLocation;
    use q3aformal_four_state::PackedValue;

    #[test]
    fn default_initial_value_is_one_bit_zero() {
        let value = TIRInitialValue::default();
        assert_eq!(value.signal, "");
        assert_eq!(value.value.width(), 1);
        assert_eq!(value.value.to_uint64().unwrap(), 0);
        assert_eq!(value.location.line, 1);
    }

    #[test]
    fn one_bit_constructor_accepts_zero_and_one_and_rejects_two() {
        let source = SourceLocation {
            file: "rtl/core.sv".into(),
            line: 4,
            column: 7,
            byte_offset: 32,
        };
        let zero = TIRInitialValue::new_bit("reset_seen".into(), 0, source.clone()).unwrap();
        let one = TIRInitialValue::new_bit("ready".into(), 1, source.clone()).unwrap();
        let error = TIRInitialValue::new_bit("bad".into(), 2, source).unwrap_err();

        assert_eq!(zero.value.width(), 1);
        assert_eq!(zero.value.to_uint64().unwrap(), 0);
        assert_eq!(one.value.to_uint64().unwrap(), 1);
        assert_eq!(error.value(), 2);
        assert_eq!(
            error.to_string(),
            "one-bit T-IR initial value must be zero or one"
        );
    }

    #[test]
    fn packed_constructor_preserves_width_and_value() {
        let packed = PackedValue::new(130, 0xfeed).unwrap();
        let initial =
            TIRInitialValue::new_packed("wide".into(), packed.clone(), SourceLocation::default());
        assert_eq!(initial.value.width(), 130);
        assert_eq!(initial.value.hex(), packed.hex());
    }

    #[test]
    fn module_default_has_current_schema_and_empty_ordered_reset_map() {
        let module = TIRModule::default();
        assert_eq!(module.schema_version, "Q3A-TIR-0.5");
        assert!(module.signals.is_empty());
        assert!(module.four_state_async_resets.is_empty());
        assert!(!module.four_state_falling_edge);
        assert!(!module.four_state_rising_edge_used);
    }

    #[test]
    fn initial_value_error_is_a_standard_error() {
        fn assert_error<E: std::error::Error>() {}
        assert_error::<InitialValueError>();
    }
}
