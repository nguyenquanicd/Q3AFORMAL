use q3aformal_four_state::PackedValue;
use q3aformal_model::AsyncResetSyntax;
use q3aformal_model::{
    SourceLocation, TIREquation, TIRHistoryGuard, TIRInitialValue, TIRModule, TIRProperty,
    TIRSequence, TIRSequenceAutomaton, TIRSequenceTerm, TIRSequenceTransition, TIRSignal,
    TypedExpression, parse_tir_model_for_replay, serialize_tir,
};
use std::sync::Arc;

fn source(line: usize, column: usize) -> SourceLocation {
    SourceLocation {
        file: "serializer_simple.sv".to_owned(),
        line,
        column,
        byte_offset: 0,
    }
}

#[test]
fn simple_combinational_model_matches_cpp_tir_bytes() {
    let mut model = TIRModule {
        schema_version: "Q3A-TIR-0.5".to_owned(),
        semantic_profile: "Q3A-P0-R0.9.1".to_owned(),
        input_hash: "e2448b194053073ddfbf8ea6d01e3e349f5f01bf3ac6bc1c1323cfc6261ef186".to_owned(),
        name: "serializer_simple".to_owned(),
        ..TIRModule::default()
    };
    model.signals = vec![
        TIRSignal {
            name: "clk".to_owned(),
            width: 1,
            role: "input".to_owned(),
            location: source(1, 38),
            ..TIRSignal::default()
        },
        TIRSignal {
            name: "a".to_owned(),
            width: 1,
            role: "input".to_owned(),
            location: source(1, 55),
            ..TIRSignal::default()
        },
        TIRSignal {
            name: "y".to_owned(),
            width: 1,
            role: "output".to_owned(),
            location: source(1, 71),
            ..TIRSignal::default()
        },
    ];
    model.combinational_equations.push(TIREquation {
        target: "y".to_owned(),
        target_width: 1,
        location: source(2, 5),
        expression: TypedExpression {
            kind: "signal".to_owned(),
            value: "a".to_owned(),
            width: 1,
            location: source(2, 16),
            ..TypedExpression::default()
        },
        ..TIREquation::default()
    });

    let actual = serialize_tir(&model);
    let reference = include_str!("fixtures/serializer_simple.reference.json").trim_end();
    assert_eq!(actual, reference);
}

fn source_named(file: &str, line: usize, column: usize) -> SourceLocation {
    SourceLocation {
        file: file.to_owned(),
        line,
        column,
        byte_offset: 0,
    }
}

fn signal_expression(value: &str, location: SourceLocation) -> TypedExpression {
    TypedExpression {
        kind: "signal".to_owned(),
        value: value.to_owned(),
        width: 1,
        location,
        ..TypedExpression::default()
    }
}

fn one_term_sequence(value: &str, location: SourceLocation) -> TIRSequence {
    let predicate = signal_expression(value, location.clone());
    TIRSequence {
        terms: vec![TIRSequenceTerm {
            predicate: predicate.clone(),
            location: location.clone(),
            ..TIRSequenceTerm::default()
        }],
        automaton: TIRSequenceAutomaton {
            state_count: 2,
            accepting_state: 1,
            transitions: vec![TIRSequenceTransition {
                source_state: 0,
                target_state: 1,
                predicate,
                location,
                ..TIRSequenceTransition::default()
            }],
            ..TIRSequenceAutomaton::default()
        },
        path_lengths: vec![1],
    }
}

#[test]
fn simple_property_and_sequence_match_cpp_tir_bytes() {
    let mut model = TIRModule {
        schema_version: "Q3A-TIR-0.5".to_owned(),
        semantic_profile: "Q3A-P0-R0.9.1".to_owned(),
        input_hash: "69c2f1b5d50f94a2104fc4596786dff5fd4b926542749a657e2cc7c014b98ea2".to_owned(),
        name: "serializer_property".to_owned(),
        clocks: vec!["clk".to_owned()],
        ..TIRModule::default()
    };
    model.signals = vec![
        TIRSignal {
            name: "clk".to_owned(),
            width: 1,
            role: "input".to_owned(),
            location: source_named("serializer_property.sv", 1, 40),
            ..TIRSignal::default()
        },
        TIRSignal {
            name: "a".to_owned(),
            width: 1,
            role: "input".to_owned(),
            location: source_named("serializer_property.sv", 1, 57),
            ..TIRSignal::default()
        },
        TIRSignal {
            name: "b".to_owned(),
            width: 1,
            role: "input".to_owned(),
            location: source_named("serializer_property.sv", 1, 72),
            ..TIRSignal::default()
        },
    ];
    let antecedent_location = source_named("serializer_property.sv", 2, 46);
    let consequent_location = source_named("serializer_property.sv", 2, 52);
    model.properties.push(TIRProperty {
        name: "p_basic".to_owned(),
        kind: "assert".to_owned(),
        clock: "clk".to_owned(),
        implication: "overlapped".to_owned(),
        split_history_guards: true,
        antecedent: one_term_sequence("a", antecedent_location),
        consequent: Some(one_term_sequence("b", consequent_location)),
        location: source_named("serializer_property.sv", 2, 5),
        ..TIRProperty::default()
    });

    let actual = serialize_tir(&model);
    let reference = include_str!("fixtures/serializer_property.reference.json").trim_end();
    assert_eq!(actual, reference);
}

#[test]
fn mixed_edge_reset_history_wide_initial_and_json_escaping_are_preserved() {
    let mut model = TIRModule {
        name: "quoted\nname".to_owned(),
        four_state_falling_edge: true,
        four_state_rising_edge_used: true,
        ..TIRModule::default()
    };
    model
        .four_state_async_resets
        .insert("rst_ni".to_owned(), false);
    model.history_guards.push(TIRHistoryGuard {
        clock: "clk".to_owned(),
        delay: 2,
        valid_signal: "history_valid".to_owned(),
        state_chain: vec!["history_stage_0".to_owned(), "history_valid".to_owned()],
    });
    model.initial_values.push(TIRInitialValue::new_packed(
        "wide_init".to_owned(),
        PackedValue::new(65, 0x1234).unwrap(),
        SourceLocation::default(),
    ));
    model.properties.push(TIRProperty {
        name: "p_fall".to_owned(),
        kind: "assert".to_owned(),
        clock: "clk".to_owned(),
        falling_edge: true,
        ..TIRProperty::default()
    });
    model.next_state_equations.push(TIREquation {
        target: "q".to_owned(),
        target_width: 1,
        falling_edge: true,
        four_state_async_reset: Some(AsyncResetSyntax {
            signal: "rst_ni".to_owned(),
            active_high: false,
        }),
        ..TIREquation::default()
    });
    let packed = PackedValue::new(4, 0xa).unwrap();
    model.parameters.push(q3aformal_model::TIRConstant {
        name: "ARRAY_PARAM".to_owned(),
        kind: "parameter".to_owned(),
        width: 4,
        array_elements: Some(Arc::new(vec![packed])),
        ..q3aformal_model::TIRConstant::default()
    });
    model.parameters.push(q3aformal_model::TIRConstant {
        name: "NARROW_PARAM".to_owned(),
        kind: "localparam".to_owned(),
        value: -3,
        width: 4,
        is_signed: true,
        ..q3aformal_model::TIRConstant::default()
    });
    model.parameters.push(q3aformal_model::TIRConstant {
        name: "WIDE_PARAM".to_owned(),
        kind: "parameter".to_owned(),
        width: 96,
        wide_value: Some(PackedValue::new(96, 0x1234).unwrap()),
        ..q3aformal_model::TIRConstant::default()
    });

    let json = serialize_tir(&model);
    assert!(json.contains("\"top_module\":\"quoted\\nname\""));
    assert!(json.contains("\"four_state_async_resets\":[{\"input\":\"rst_ni\",\"active_high\":false,\"interval_input\":\"__q3a_async_reset_between_rst_ni\"}]"));
    assert!(json.contains("\"four_state_sampling_edge\":\"mixed\""));
    assert!(json.contains("\"sampling_edge\":\"negedge\""));
    assert!(json.contains("\"async_reset\":\"rst_ni\""));
    assert!(json.contains(
        "\"initially_valid\":false,\"state_chain_initial_value\":\"0\",\"valid_after_samples\":2"
    ));
    assert!(json.contains("\"value\":\"0x1234\""));
    assert!(
        json.contains("\"value\":null,\"width\":4,\"signed\":false,\"array_elements\":[\"4'ha\"]")
    );
    assert!(json.contains("\"name\":\"NARROW_PARAM\",\"kind\":\"localparam\",\"value\":-3,"));
    assert!(json.contains("\"name\":\"WIDE_PARAM\",\"kind\":\"parameter\",\"value\":\"4660\","));
}

#[test]
fn cpp_tir_golden_models_parse_and_round_trip_byte_for_byte() {
    for reference in [
        include_str!("fixtures/serializer_simple.reference.json"),
        include_str!("fixtures/serializer_property.reference.json"),
    ] {
        let parsed = parse_tir_model_for_replay(reference).unwrap();
        assert_eq!(serialize_tir(&parsed), reference.trim_end());
    }
}

#[test]
fn legacy_tir_03_parses_without_split_history_fields() {
    let reference = include_str!("fixtures/serializer_property.reference.json");
    let legacy = reference
        .replace("Q3A-TIR-0.5", "Q3A-TIR-0.3")
        .replace(",\"initial_values\":[]", "")
        .replace(
            ",\"split_history_guards\":true,\"antecedent_history_guard_delay\":0,\"antecedent_history_guard_signal\":null,\"consequent_history_guard_delay\":0,\"consequent_history_guard_signal\":null",
            "",
        );
    let parsed = parse_tir_model_for_replay(&legacy).unwrap();
    assert_eq!(parsed.schema_version, "Q3A-TIR-0.3");
    assert!(!parsed.properties[0].split_history_guards);
    assert_eq!(parsed.properties[0].antecedent_history_guard_delay, 0);
    assert_eq!(parsed.properties[0].consequent_history_guard_delay, 0);
}

#[test]
fn tir_04_reader_uses_split_history_guards_without_initial_value_field() {
    let reference = include_str!("fixtures/serializer_property.reference.json");
    let legacy = reference
        .replace("Q3A-TIR-0.5", "Q3A-TIR-0.4")
        .replace(",\"initial_values\":[]", "");
    let parsed = parse_tir_model_for_replay(&legacy).unwrap();
    assert_eq!(parsed.schema_version, "Q3A-TIR-0.4");
    assert!(parsed.properties[0].split_history_guards);
    assert_eq!(parsed.properties[0].antecedent_history_guard_delay, 0);
}

#[test]
fn replay_reader_loads_numeric_and_hex_initial_values_and_rejects_unknown_signal() {
    let model = r#"{"schema_version":"Q3A-TIR-0.5","semantic_profile":"p","input_sha256":"h","top_module":"m","signals":[{"name":"x","width":16,"signed":false,"role":"state","source":{"file":"x.sv","line":1,"column":1}},{"name":"wide","width":65,"signed":false,"role":"state","source":{"file":"x.sv","line":1,"column":2}}],"parameters":[],"clocks":[],"history_guards":[],"initial_values":[{"signal":"x","value":255,"source":{"file":"x.sv","line":2,"column":3}},{"signal":"x","value":"0x1234","source":{"file":"x.sv","line":3,"column":3}},{"signal":"wide","value":"0x1234","source":{"file":"x.sv","line":4,"column":3}}],"properties":[],"initial_state":"partially_constrained","combinational_equations":[],"next_state_equations":[]}"#;
    let parsed = parse_tir_model_for_replay(model).unwrap();
    assert_eq!(parsed.initial_values.len(), 3);
    assert_eq!(parsed.initial_values[0].value.decimal(), "255");
    assert_eq!(parsed.initial_values[1].value.hex(), "1234");
    assert_eq!(parsed.initial_values[2].value.width(), 65);
    assert_eq!(parsed.initial_values[2].value.hex(), "1234");

    let unknown = model.replace("\"signal\":\"x\"", "\"signal\":\"missing\"");
    assert_eq!(
        parse_tir_model_for_replay(&unknown).unwrap_err(),
        "bundle initial value references an unknown signal"
    );
}
