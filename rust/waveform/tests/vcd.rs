use q3aformal_model::{TIREquation, TIRModule, TIRProperty, TIRSignal, TypedExpression};
use q3aformal_waveform::{select_capture_signals, write_bounded_vcd};
use std::io::ErrorKind;

fn bounded_model() -> TIRModule {
    TIRModule {
        name: String::from("waveform_sample"),
        clocks: vec![String::from("clk")],
        signals: [
            ("clk", 1, "input"),
            ("data_i", 3, "input"),
            ("data_o", 3, "output"),
            ("__q3a_sampling", 1, "internal"),
            ("u_data.staged", 3, "internal"),
        ]
        .into_iter()
        .map(|(name, width, role)| TIRSignal {
            name: name.to_owned(),
            width,
            role: role.to_owned(),
            packed_left_index: (width == 3).then_some(4),
            packed_right_index: (width == 3).then_some(2),
            ..TIRSignal::default()
        })
        .collect(),
        combinational_equations: vec![TIREquation {
            target: "data_o".into(),
            expression: TypedExpression {
                kind: "signal".into(),
                value: "u_data.staged".into(),
                width: 3,
                ..TypedExpression::default()
            },
            ..TIREquation::default()
        }],
        properties: vec![bounded_property()],
        ..TIRModule::default()
    }
}

fn bounded_property() -> TIRProperty {
    let mut property = TIRProperty {
        clock: "clk".into(),
        ..TIRProperty::default()
    };
    property
        .antecedent
        .automaton
        .transitions
        .push(q3aformal_model::TIRSequenceTransition {
            predicate: TypedExpression {
                kind: "signal".into(),
                value: "data_o".into(),
                width: 3,
                ..TypedExpression::default()
            },
            ..q3aformal_model::TIRSequenceTransition::default()
        });
    property
}

fn capture_all(model: &TIRModule) -> Vec<usize> {
    select_capture_signals(model, &TIRProperty::default(), true, &[]).unwrap()
}

#[test]
fn matches_frozen_cpp_waveform_with_hierarchy_bounds_and_sampling_scope_collision() {
    let model = bounded_model();
    let samples = vec![vec![1, 7, 6, 1, 6], vec![1, 7, 6, 1, 6]];
    let mut vcd = Vec::new();
    write_bounded_vcd(&mut vcd, &model, &samples, &capture_all(&model), None).unwrap();
    // Checkouts may translate the text fixture. The exporter itself emits LF.
    let reference = include_str!("fixtures/bounded.reference.txt").replace("\r\n", "\n");
    assert_eq!(vcd, reference.as_bytes());
}

#[test]
fn matches_live_cpp_if_reference_binary_is_set() {
    let Some(executable) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") else {
        return;
    };
    let fixtures = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("tests/fixtures");
    let nonce = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let output =
        std::env::temp_dir().join(format!("q3a-rust-vcd-{}-{nonce}.vcd", std::process::id()));
    let run = std::process::Command::new(&executable)
        .arg("--bmc")
        .arg(fixtures.join("bounded.q3a"))
        .args([
            "--property",
            "p_fail",
            "--frames",
            "1",
            "--trace-all",
            "--vcd",
        ])
        .arg(&output)
        .output()
        .unwrap();
    assert!(
        run.status.success(),
        "{}",
        String::from_utf8_lossy(&run.stderr)
    );
    let log = std::str::from_utf8(&run.stdout).unwrap();
    assert!(log.contains("Q3A_BMC_REPLAY VALIDATED"));
    let cpp_vcd = std::fs::read(&output).unwrap();
    std::fs::remove_file(&output).unwrap();

    let model = bounded_model();
    let mut frames = vec![Vec::new(), Vec::new()];
    for line in log
        .lines()
        .filter_map(|line| line.strip_prefix("Q3A_BMC_TRACE_SIGNAL frame="))
    {
        let (frame, rest) = line.split_once(" name=").unwrap();
        let (name, rest) = rest.split_once(" width=").unwrap();
        let (width, value) = rest.split_once(" value=0x").unwrap();
        let signals = &mut frames[frame.parse::<usize>().unwrap()];
        let signal = &model.signals[signals.len()];
        assert_eq!(signal.name, name);
        assert_eq!(signal.width, width.parse::<u64>().unwrap());
        signals.push(u64::from_str_radix(value, 16).unwrap());
    }
    let mut rust_vcd = Vec::new();
    write_bounded_vcd(&mut rust_vcd, &model, &frames, &capture_all(&model), None).unwrap();
    assert_eq!(rust_vcd, cpp_vcd);

    let run = std::process::Command::new(executable)
        .arg("--bmc")
        .arg(fixtures.join("bounded.q3a"))
        .args(["--property", "p_fail", "--frames", "1", "--vcd"])
        .arg(&output)
        .output()
        .unwrap();
    assert!(
        run.status.success(),
        "{}",
        String::from_utf8_lossy(&run.stderr)
    );
    let cpp_vcd = std::fs::read(&output).unwrap();
    std::fs::remove_file(output).unwrap();
    let capture = select_capture_signals(&model, &model.properties[0], false, &[]).unwrap();
    let mut rust_vcd = Vec::new();
    write_bounded_vcd(&mut rust_vcd, &model, &frames, &capture, None).unwrap();
    assert_eq!(rust_vcd, cpp_vcd);
}

#[test]
fn validates_entire_capture_before_writing_and_supports_failure_marker() {
    let model = bounded_model();
    let capture = capture_all(&model);
    let good_sample = vec![1, 0, 1, 1, 1];
    let mut bad_sample = good_sample.clone();
    bad_sample[1] = 8;
    let mut bytes = Vec::new();
    for (samples, indices, failure) in [
        (vec![], capture.clone(), None),
        (vec![good_sample.clone()], capture.clone(), Some(1)),
        (vec![good_sample.clone(), bad_sample], capture.clone(), None),
        (vec![good_sample.clone()], vec![1, 1], None),
        (vec![good_sample.clone()], vec![5], None),
    ] {
        let error = write_bounded_vcd(&mut bytes, &model, &samples, &indices, failure).unwrap_err();
        assert_eq!(error.kind(), ErrorKind::InvalidInput);
        assert!(bytes.is_empty());
    }
    write_bounded_vcd(
        &mut bytes,
        &model,
        &[good_sample.clone(), good_sample],
        &capture,
        Some(1),
    )
    .unwrap();
    let vcd = String::from_utf8(bytes).unwrap();
    assert!(vcd.contains("$var wire 1 f failure_sample $end"));
    assert!(vcd.contains("0f\n$end\n#1\n"));
    assert!(vcd.ends_with("1f\n"));
}

#[test]
fn selects_default_cone_state_ports_and_explicit_signals_in_model_order() {
    let mut model = bounded_model();
    model.combinational_equations.push(TIREquation {
        target: "data_o".into(),
        expression: TypedExpression {
            kind: "signal".into(),
            value: "u_data.staged".into(),
            width: 3,
            ..TypedExpression::default()
        },
        ..TIREquation::default()
    });
    let mut property = TIRProperty {
        clock: "clk".into(),
        ..TIRProperty::default()
    };
    property
        .antecedent
        .automaton
        .transitions
        .push(q3aformal_model::TIRSequenceTransition {
            predicate: TypedExpression {
                kind: "signal".into(),
                value: "data_o".into(),
                width: 3,
                ..TypedExpression::default()
            },
            ..q3aformal_model::TIRSequenceTransition::default()
        });
    let selected = |all, extra: &[&str]| select_capture_signals(&model, &property, all, extra);
    assert_eq!(selected(false, &[]).unwrap(), [0, 1, 2, 4]);
    assert_eq!(
        selected(false, &["__q3a_sampling"]).unwrap(),
        [0, 1, 2, 3, 4]
    );
    assert_eq!(selected(true, &[]).unwrap(), [0, 1, 2, 3, 4]);
    assert!(selected(true, &["missing"]).is_err());
    assert!(selected(true, &["clk", "clk"]).is_err());
}
