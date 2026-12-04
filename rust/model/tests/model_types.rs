use q3aformal_four_state::PackedValue;
use q3aformal_model::{
    AsyncResetSyntax, PackedBounds, PackedDimension, PackedMember, PackedMembers, SourceLocation,
    TIRConstant, TIREquation, TIRProperty, TIRSequence, TIRSequenceAutomaton, TIRSequencePath,
    TIRSequenceTerm, TIRSequenceTransition, TIRSignal, TypedExpression, UnpackedMemoryShape,
};
use std::collections::BTreeMap;
use std::sync::Arc;

#[test]
fn source_metadata_defaults_and_preserves_declared_range_direction() {
    let source = SourceLocation::default();
    assert_eq!((source.line, source.column, source.byte_offset), (1, 1, 0));

    let descending = PackedDimension {
        bounds: (15, 0),
        signed_element: true,
    };
    let ascending = PackedDimension {
        bounds: (0, 15),
        signed_element: false,
    };
    assert_eq!(descending.bounds, (15, 0));
    assert_eq!(ascending.bounds, (0, 15));
    let _: PackedBounds = descending.bounds;
}

#[test]
fn aggregate_maps_are_sorted_and_shared_payload_can_be_empty_or_absent() {
    let mut members = PackedMembers::new();
    members.insert(
        "z_last".into(),
        PackedMember {
            offset: 8,
            width: 4,
            bounds: Some((3, 0)),
            enum_type: Some("mode_e".into()),
            ..PackedMember::default()
        },
    );
    members.insert("a_first".into(), PackedMember::default());
    assert_eq!(
        members.keys().map(String::as_str).collect::<Vec<_>>(),
        ["a_first", "z_last"]
    );

    let absent = TIRConstant::default();
    let present_empty = TIRConstant {
        packed_members: Some(Arc::new(PackedMembers::new())),
        array_elements: Some(Arc::new(Vec::new())),
        ..TIRConstant::default()
    };
    assert!(absent.packed_members.is_none());
    assert!(absent.array_elements.is_none());
    assert!(present_empty.packed_members.as_ref().unwrap().is_empty());
    assert!(present_empty.array_elements.as_ref().unwrap().is_empty());
}

#[test]
fn expression_and_equation_keep_nested_operands_and_reset_metadata() {
    let leaf = TypedExpression {
        kind: "signal".into(),
        value: "req".into(),
        width: 1,
        ..TypedExpression::default()
    };
    let expression = TypedExpression {
        kind: "binary".into(),
        value: "&&".into(),
        width: 1,
        operands: vec![leaf.clone(), leaf],
        enum_type: Some("request_kind_e".into()),
        module_capture: true,
        ..TypedExpression::default()
    };
    let equation = TIREquation {
        target: "grant".into(),
        target_width: 1,
        expression,
        four_state_async_reset: Some(AsyncResetSyntax {
            signal: "rst_n".into(),
            active_high: false,
        }),
        ..TIREquation::default()
    };
    assert_eq!(equation.expression.operands.len(), 2);
    assert!(equation.expression.module_capture);
    assert_eq!(equation.four_state_async_reset.unwrap().signal, "rst_n");
}

#[test]
fn signal_constructor_preserves_optional_bounds_and_ordered_dimensions() {
    let dimensions = vec![
        PackedDimension {
            bounds: (3, 0),
            signed_element: false,
        },
        PackedDimension {
            bounds: (0, 1),
            signed_element: true,
        },
    ];
    let mut members = BTreeMap::new();
    members.insert(
        "payload".into(),
        PackedMember {
            width: 4,
            dimensions: vec![dimensions[0]],
            union_member: true,
            ..PackedMember::default()
        },
    );
    let signal = TIRSignal::new(
        "data".into(),
        8,
        false,
        "input".into(),
        SourceLocation::default(),
        Some(7),
        Some(0),
        members,
        dimensions,
        true,
        Some("payload_e".into()),
    );
    assert_eq!(signal.packed_left_index, Some(7));
    assert_eq!(signal.packed_right_index, Some(0));
    assert_eq!(signal.packed_dimensions[1].bounds, (0, 1));
    assert!(signal.unpacked_array);
    assert!(signal.unpacked_memory.is_none());
    assert_eq!(signal.enum_type.as_deref(), Some("payload_e"));
}

#[test]
fn sequence_and_property_preserve_order_defaults_and_optional_fields() {
    let term_a = TIRSequenceTerm::new();
    let term_b = TIRSequenceTerm {
        delay_from_previous: 2,
        ..TIRSequenceTerm::new()
    };
    let transition_a = TIRSequenceTransition::new();
    let transition_b = TIRSequenceTransition {
        source_state: 1,
        target_state: 2,
        delay_cycles: 2,
        ..TIRSequenceTransition::new()
    };
    let sequence = TIRSequence {
        terms: vec![term_a, term_b],
        automaton: TIRSequenceAutomaton {
            state_count: 3,
            start_state: 0,
            accepting_state: 2,
            transitions: vec![transition_a, transition_b],
        },
        path_lengths: vec![2, 3],
    };
    let property = TIRProperty {
        name: "p_req_ack".into(),
        history_guard_delay: 1,
        history_guard_signal: "valid_d".into(),
        split_history_guards: true,
        antecedent_history_guard_signal: "req_valid_d".into(),
        consequent_history_guard_signal: "ack_valid_d".into(),
        antecedent: sequence.clone(),
        consequent: Some(TIRSequence::default()),
        ..TIRProperty::default()
    };
    assert_eq!(sequence.terms[1].delay_from_previous, 2);
    assert_eq!(sequence.terms[0].repeat_min, 1);
    assert_eq!(sequence.automaton.transitions[1].source_state, 1);
    assert_eq!(sequence.path_lengths, [2, 3]);
    assert!(property.split_history_guards);
    assert_eq!(property.history_guard_signal, "valid_d");
    assert_eq!(property.antecedent_history_guard_signal, "req_valid_d");
    assert_eq!(property.consequent.as_ref().unwrap().terms.len(), 0);
    assert!(property.disable_iff.is_none());
    let absent_consequent = TIRProperty::default();
    assert!(absent_consequent.consequent.is_none());
}

#[test]
fn memory_shape_and_sequence_path_keep_signed_indices() {
    let memory = UnpackedMemoryShape {
        first: -2,
        last: 5,
        element_width: 16,
        element_signed: true,
        descending: false,
        element_packed_bounds: Some((15, 0)),
    };
    let path = TIRSequencePath { begin: 3, end: 7 };
    assert_eq!((memory.first, memory.last), (-2, 5));
    assert_eq!(memory.element_packed_bounds, Some((15, 0)));
    assert_eq!((path.begin, path.end), (3, 7));
}

#[test]
fn wide_tir_constant_retains_value_width_and_nullable_metadata() {
    let value = PackedValue::new(130, 0x1234).unwrap();
    let constant = TIRConstant {
        name: "WIDE".into(),
        width: 130,
        wide_value: Some(value.clone()),
        packed_bounds: Some((129, 0)),
        ..TIRConstant::default()
    };
    assert_eq!(constant.wide_value.as_ref().unwrap().width(), 130);
    assert_eq!(constant.wide_value.as_ref().unwrap().hex(), value.hex());
    assert_eq!(constant.packed_bounds, Some((129, 0)));
    assert!(constant.array_elements.is_none());
}
