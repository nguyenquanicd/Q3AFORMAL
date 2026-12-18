use std::ffi::OsStr;
use std::path::PathBuf;
use std::process::Command;

#[test]
fn finite_covers_count_complete_matches_in_a_truncated_window() {
    compare_cover_results(
        "sva-temporal-cover",
        &[
            ("fixed_hit", "1", None, "yes"),
            ("fixed_hit", "2", Some(2), "yes"),
            ("ranged_hit", "0", None, "yes"),
            ("ranged_hit", "1", Some(1), "yes"),
            ("ranged_hit", "3", Some(1), "yes"),
            ("ranged_late_attempt", "2", Some(2), "yes"),
            ("impossible", "4", None, "yes"),
            ("same_sample", "0", Some(0), "no"),
        ],
    );
}

#[test]
fn cover_implication_requires_a_real_match_and_reports_the_consequent_end() {
    compare_cover_results(
        "sva-cover-implication",
        &[
            ("shifted", "0", None, "yes"),
            ("shifted", "1", Some(1), "yes"),
            ("ranged", "0", None, "yes"),
            ("ranged", "1", Some(1), "yes"),
            ("two_windows", "2", None, "yes"),
            ("two_windows", "3", Some(3), "yes"),
            ("same_sample", "0", Some(0), "no"),
            ("inactive", "2", None, "no"),
            ("impossible", "4", None, "yes"),
        ],
    );
}

fn compare_cover_results(fixture: &str, cases: &[(&str, &str, Option<u64>, &str)]) {
    let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/fixtures")
        .join(fixture)
        .join("project.q3a");
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let unavailable = manifest.with_file_name("unavailable-reference");
    let run = |binary: &OsStr, property: &str, bound: &str| {
        let mut command = Command::new(binary);
        command
            .arg("--bmc")
            .arg(&manifest)
            .args(["--property", property, "--frames", bound]);
        if binary == native {
            // A delegation would fail even if an oracle is installed.
            command.env("Q3AFORMAL_REFERENCE_BINARY", &unavailable);
        }
        let output = command.output().unwrap();
        assert!(
            output.status.success(),
            "{property} at {bound}: {}",
            String::from_utf8_lossy(&output.stderr)
        );
        String::from_utf8(output.stdout)
            .unwrap()
            .lines()
            .filter(|line| {
                [
                    "Q3A_BMC_STATUS ",
                    "Q3A_BMC_COVER_SCOPE ",
                    "Q3A_BMC_COVER_RESULT ",
                    "Q3A_BMC_COVER_WITNESS ",
                    "Q3A_BMC_REPLAY ",
                ]
                .iter()
                .any(|prefix| line.starts_with(prefix))
            })
            .map(str::to_owned)
            .collect::<Vec<_>>()
    };
    for &(property, bound, endpoint, boundary_limited) in cases {
        let mut expected = vec![
            format!(
                "Q3A_BMC_STATUS {}",
                if endpoint.is_some() {
                    "COVERED"
                } else {
                    "UNKNOWN"
                }
            ),
            format!("Q3A_BMC_COVER_SCOPE BOUNDED boundary_limited={boundary_limited}"),
        ];
        if let Some(frame) = endpoint {
            expected.push("Q3A_BMC_COVER_RESULT WITNESS_FOUND".into());
            expected.push("Q3A_BMC_REPLAY VALIDATED".into());
            expected.push(format!("Q3A_BMC_COVER_WITNESS frame={frame}"));
        } else {
            expected.push("Q3A_BMC_COVER_RESULT NOT_FOUND_WITHIN_BOUND".into());
        }
        let result = run(native, property, bound);
        assert_eq!(result, expected, "{property} at {bound}");
        if let Some(reference) = &reference {
            assert_eq!(result, run(reference, property, bound));
        }
    }
}

#[test]
fn product_prove_reports_the_same_cover_and_feasibility_status() {
    let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/fixtures/sva-temporal-cover/project.q3a");
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let run = |binary: &OsStr, property: &str, bound: &str, exit_code: i32| {
        let mut command = Command::new(binary);
        command.arg("prove").arg(&manifest).args([
            "--engine",
            "bmc",
            "--property",
            property,
            "--frames",
            bound,
        ]);
        if binary == native {
            command.env(
                "Q3AFORMAL_REFERENCE_BINARY",
                manifest.with_file_name("unavailable-reference"),
            );
        }
        let output = command.output().unwrap();
        let progress = String::from_utf8_lossy(&output.stderr);
        assert_eq!(output.status.code(), Some(exit_code), "{progress}");
        let stdout = String::from_utf8(output.stdout).unwrap();
        let root = q3aformal_json::parse(&stdout).unwrap();
        let object = root.object().unwrap();
        assert!(!object.contains_key("bundle_dir"));
        (
            object["status"].string().unwrap().to_owned(),
            object["properties"].clone(),
            progress
                .lines()
                .filter(|line| line.starts_with("Q3A_BMC_COVER_"))
                .map(str::to_owned)
                .collect::<Vec<_>>(),
        )
    };
    for (property, bound, code, status) in [
        ("fixed_hit", "1", 1, "BOUNDED_COVER_MISS"),
        ("ranged_hit", "1", 0, "COVERED"),
        ("impossible", "4", 1, "BOUNDED_COVER_MISS"),
        ("same_sample", "0", 0, "COVERED"),
    ] {
        let actual = run(native, property, bound, code);
        assert_eq!(actual.0, status);
        if let Some(reference) = &reference {
            assert_eq!(actual, run(reference, property, bound, code));
        }
    }
}
