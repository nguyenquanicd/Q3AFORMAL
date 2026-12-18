use std::ffi::OsStr;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

fn run(
    program: &OsStr,
    project: &Path,
    command: &str,
    arguments: &[&str],
    fallback: &Path,
) -> String {
    let output = Command::new(program)
        .arg(command)
        .arg(project)
        .args(arguments)
        .env("RUST_ANYTHING_FALLBACK_LOG", fallback)
        .output()
        .unwrap();
    assert!(
        output.status.success(),
        "{command} {arguments:?}: {}",
        String::from_utf8_lossy(&output.stderr)
    );
    String::from_utf8(output.stdout).unwrap()
}

#[test]
fn startup_reset_builds_exact_frame_zero_image_and_replays_witnesses() {
    let project =
        PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("tests/fixtures/startup-reset/project.q3a");
    let nonce = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let fallback =
        std::env::temp_dir().join(format!("q3a-startup-{}-{nonce}.log", std::process::id()));
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let serialized = run(native, &project, "--lower-project", &[], &fallback);
    let model = q3aformal_model::parse_tir_model_for_replay(serialized.trim()).unwrap();
    assert_eq!(
        model
            .signals
            .iter()
            .filter(|signal| signal.role == "initial_predicate")
            .count(),
        2
    );
    if let Some(reference) = &reference {
        assert_eq!(
            serialized,
            run(reference, &project, "--lower-project", &[], &fallback)
        );
    }

    let markers = |output: &str| {
        output
            .lines()
            .filter(|line| {
                [
                    "Q3A_BMC_STATUS ",
                    "Q3A_BMC_VACUITY ",
                    "Q3A_BMC_BOUNDARY_OBLIGATIONS ",
                    "Q3A_BMC_COVER_RESULT ",
                    "Q3A_BMC_COVER_WITNESS ",
                    "Q3A_BMC_COUNTEREXAMPLE_CANDIDATE ",
                    "Q3A_BMC_REPLAY ",
                ]
                .iter()
                .any(|prefix| line.starts_with(prefix))
            })
            .map(str::to_owned)
            .collect::<Vec<_>>()
    };
    for (property, bound, expected, witness) in [
        ("p_zero", "0", "BOUNDED_PASS", None),
        (
            "p_zero",
            "1",
            "BOUNDED_FAIL",
            Some("Q3A_BMC_COUNTEREXAMPLE_CANDIDATE frame=1"),
        ),
        (
            "p_symbolic",
            "0",
            "BOUNDED_FAIL",
            Some("Q3A_BMC_COUNTEREXAMPLE_CANDIDATE frame=0"),
        ),
        (
            "p_cover",
            "0",
            "COVERED",
            Some("Q3A_BMC_COVER_WITNESS frame=0"),
        ),
    ] {
        let arguments = ["--property", property, "--frames", bound];
        let actual = markers(&run(native, &project, "--bmc", &arguments, &fallback));
        assert!(actual.contains(&format!("Q3A_BMC_STATUS {expected}")));
        if let Some(witness) = witness {
            assert!(actual.iter().any(|line| line == witness));
            assert!(actual.contains(&"Q3A_BMC_REPLAY VALIDATED".to_owned()));
        }
        if let Some(reference) = &reference {
            assert_eq!(
                actual,
                markers(&run(reference, &project, "--bmc", &arguments, &fallback))
            );
        }
    }
    assert_eq!(fs::read_to_string(&fallback).unwrap(), "");
    fs::remove_file(fallback).unwrap();

    let check = q3aformal_transition::check_direct_assertion(
        &model,
        "p_zero",
        1,
        q3aformal_sat::SolveLimits::default(),
    )
    .unwrap();
    let mut trace = check.counterexample_trace;
    let predicate = model
        .combinational_equations
        .iter()
        .find(|equation| {
            equation.target.starts_with("__q3a_startup_reset_")
                && equation.expression.value == "=="
                && equation.expression.operands[0].value == "q"
        })
        .unwrap();
    let column = model
        .signals
        .iter()
        .position(|signal| signal.name == predicate.target)
        .unwrap();
    assert_eq!([trace[0][column], trace[1][column]], [1, 0]);
    trace[0][column] = 0;
    assert!(
        q3aformal_transition::validate_bmc_counterexample(&model, "p_zero", &trace, 1).is_err()
    );
}
