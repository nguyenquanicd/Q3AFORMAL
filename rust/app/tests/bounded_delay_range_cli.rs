use std::ffi::OsStr;
use std::fs;
use std::path::PathBuf;
use std::process::Command;

#[test]
fn ranged_delays_match_reference_and_replay_all_qualified_offsets() {
    let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/fixtures/sva-delay-range/project.q3a");
    let unique = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let fallback = std::env::temp_dir().join(format!(
        "q3a-ranged-delay-{}-{unique}.log",
        std::process::id()
    ));
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let run = |binary: &OsStr, command: &str, options: &[&str]| {
        let output = Command::new(binary)
            .arg(command)
            .arg(&manifest)
            .args(options)
            .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
            .output()
            .unwrap();
        assert!(
            output.status.success(),
            "{command} {options:?}: {}",
            String::from_utf8_lossy(&output.stderr)
        );
        String::from_utf8(output.stdout).unwrap()
    };
    let lowered = run(native, "--lower-project", &[]);
    if let Some(reference) = &reference {
        assert_eq!(lowered, run(reference, "--lower-project", &[]));
    }
    let markers = |output: &str| {
        output
            .lines()
            .filter(|line| {
                [
                    "Q3A_BMC_STATUS ",
                    "Q3A_BMC_VACUITY ",
                    "Q3A_BMC_BOUNDARY_OBLIGATIONS ",
                    "Q3A_BMC_COUNTEREXAMPLE_CANDIDATE ",
                    "Q3A_BMC_REPLAY ",
                ]
                .iter()
                .any(|prefix| line.starts_with(prefix))
            })
            .map(str::to_owned)
            .collect::<Vec<_>>()
    };
    for (property, bound, status, vacuity, frame) in [
        ("p_short", "1", "BOUNDED_PASS", "VACUOUS", None),
        ("p_short", "2", "BOUNDED_FAIL", "NONVACUOUS", Some(2)),
        ("p_rhs", "2", "BOUNDED_PASS", "VACUOUS", None),
        ("p_rhs", "3", "BOUNDED_FAIL", "NONVACUOUS", Some(0)),
        ("p_standalone", "3", "BOUNDED_FAIL", "NONVACUOUS", Some(0)),
        ("p_gap_merge", "4", "BOUNDED_PASS", "NONVACUOUS", None),
        ("p_equal", "0", "BOUNDED_PASS", "NONVACUOUS", None),
    ] {
        let options = ["--property", property, "--frames", bound];
        let actual = markers(&run(native, "--bmc", &options));
        assert!(actual.contains(&format!("Q3A_BMC_STATUS {status}")));
        assert!(actual.contains(&format!("Q3A_BMC_VACUITY {vacuity}")));
        let boundary = if property == "p_equal" {
            "COMPLETE"
        } else {
            "INCOMPLETE"
        };
        assert!(actual.contains(&format!("Q3A_BMC_BOUNDARY_OBLIGATIONS {boundary}")));
        if let Some(frame) = frame {
            assert!(actual.contains(&format!("Q3A_BMC_COUNTEREXAMPLE_CANDIDATE frame={frame}")));
            assert!(actual.contains(&"Q3A_BMC_REPLAY VALIDATED".to_owned()));
        }
        if let Some(reference) = &reference {
            assert_eq!(actual, markers(&run(reference, "--bmc", &options)));
        }
    }
    assert_eq!(fs::read_to_string(&fallback).unwrap(), "");
    fs::remove_file(fallback).unwrap();

    let model = q3aformal_model::parse_tir_model_for_replay(lowered.trim()).unwrap();
    let violation = q3aformal_transition::check_direct_assertion(
        &model,
        "p_rhs",
        3,
        q3aformal_sat::SolveLimits::default(),
    )
    .unwrap();
    let ack = model
        .signals
        .iter()
        .position(|signal| signal.name == "ack")
        .unwrap();
    for sample in 1..=3 {
        let mut trace = violation.counterexample_trace.clone();
        trace[sample][ack] = 1;
        assert!(
            q3aformal_transition::validate_bmc_counterexample(&model, "p_rhs", &trace, 0).is_err()
        );
    }
    let launch = model
        .signals
        .iter()
        .position(|signal| signal.name == "launch")
        .unwrap();
    let req = model
        .signals
        .iter()
        .position(|signal| signal.name == "req")
        .unwrap();
    let mut late = vec![vec![0; model.signals.len()]; 5];
    late[0][launch] = 1;
    late[3][req] = 1;
    assert!(q3aformal_transition::validate_bmc_counterexample(&model, "p_short", &late, 4).is_ok());
    assert!(
        q3aformal_transition::validate_bmc_counterexample(&model, "p_short", &late, 2).is_err()
    );
}
