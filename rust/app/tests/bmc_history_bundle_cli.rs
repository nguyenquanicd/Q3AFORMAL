use q3aformal_json::{JsonValue, parse};
use q3aformal_sat::sha256_hex;
use std::fs;
use std::path::Path;
use std::process::{Command, Output};

#[test]
fn sampled_history_bundles_recompile_and_revalidate_without_fallback() {
    let manifest =
        Path::new(env!("CARGO_MANIFEST_DIR")).join("../../q3aformal/prototype/pdr-pipeline.q3a");
    let temporary = tempfile::tempdir().unwrap();
    let fallback = temporary.path().join("fallback.log");
    let native = env!("CARGO_BIN_EXE_q3aformal-sourcecheck");
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");

    for (property, frames, status, vacuity, evidence) in [
        (
            "p_bad",
            "1",
            "BOUNDED_PASS",
            "VACUOUS",
            "Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED",
        ),
        (
            "p_bad",
            "5",
            "BOUNDED_FAIL",
            "NONVACUOUS",
            "candidate_frame=2",
        ),
        (
            "p_safe",
            "5",
            "BOUNDED_PASS",
            "NONVACUOUS",
            "Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED",
        ),
    ] {
        let bundle = temporary.path().join(format!("{property}-{frames}"));
        let mut command = Command::new(native);
        command
            .arg("--bmc")
            .arg(&manifest)
            .args(["--property", property, "--frames", frames]);
        let result = run(command.arg("--bundle-dir").arg(&bundle), &fallback);
        assert!(result.status.success(), "{result:?}");
        let output = String::from_utf8(result.stdout).unwrap();
        assert!(
            output.contains(&format!("Q3A_BMC_STATUS {status}")),
            "{output}"
        );
        assert!(
            output.contains(&format!("Q3A_BMC_VACUITY {vacuity}")),
            "{output}"
        );
        if let Some(reference) = &reference {
            let expected = Command::new(reference)
                .arg("--bmc")
                .arg(&manifest)
                .args(["--property", property, "--frames", frames])
                .output()
                .unwrap();
            assert!(expected.status.success(), "{expected:?}");
            let expected = String::from_utf8(expected.stdout).unwrap();
            for marker in [
                "Q3A_BMC_STATUS ",
                "Q3A_BMC_VACUITY ",
                "Q3A_BMC_BOUNDARY_OBLIGATIONS ",
                "Q3A_BMC_COUNTEREXAMPLE_CANDIDATE ",
            ] {
                assert_eq!(
                    output.lines().find(|line| line.starts_with(marker)),
                    expected.lines().find(|line| line.starts_with(marker)),
                    "{property} at {frames}: {marker}"
                );
            }
        }
        let verified = run(
            Command::new(native).arg("--verify-bundle").arg(&bundle),
            &fallback,
        );
        assert!(verified.status.success(), "{verified:?}");
        let verified = String::from_utf8(verified.stdout).unwrap();
        assert!(verified.contains("Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED"));
        assert!(verified.contains(evidence), "{verified}");

        let report_path = format!("properties/{property}/property.json");
        let mut report = parse(&fs::read_to_string(bundle.join(&report_path)).unwrap()).unwrap();
        let signals = report.at("signals").unwrap();
        let rtl_names = signals.at("rtl").unwrap().clone();
        assert_eq!(
            rtl_names,
            JsonValue::Array(
                ["a", "clk", "q2"]
                    .map(|name| JsonValue::String(name.into()))
                    .to_vec()
            )
        );
        let modeled = signals.at("model").unwrap().array().unwrap();
        for name in [
            "__q3a_history_data_0_stage_1",
            "__q3a_history_valid_stage_1",
            "clk",
            "q2",
        ] {
            assert!(
                modeled
                    .iter()
                    .any(|value| value.string().ok() == Some(name)),
                "{modeled:?}"
            );
        }
        if status == "BOUNDED_FAIL" {
            let JsonValue::Object(fields) = &mut report else {
                unreachable!()
            };
            let JsonValue::Object(signals) = fields.get_mut("signals").unwrap() else {
                unreachable!()
            };
            signals.insert("model".to_owned(), rtl_names);
            let report = q3aformal_bundle::serialize_property_result(&report).unwrap();
            fs::write(bundle.join(&report_path), &report).unwrap();
            repair_report_integrity(&bundle, &report_path, &report);
            let rejected = run(
                Command::new(native).arg("--verify-bundle").arg(&bundle),
                &fallback,
            );
            assert!(!rejected.status.success(), "{rejected:?}");
            assert!(
                String::from_utf8_lossy(&rejected.stderr)
                    .contains("bundle model property signals differ")
            );
        }
    }
    assert_eq!(fs::read_to_string(fallback).unwrap(), "");
}

fn run(command: &mut Command, fallback: &Path) -> Output {
    command
        .env_remove("RUST_ANYTHING_MODE")
        .env("RUST_ANYTHING_FALLBACK_LOG", fallback)
        .output()
        .unwrap()
}

#[test]
fn nested_history_banks_replay_witnesses_through_both_bmc_commands() {
    let fixtures = Path::new(env!("CARGO_MANIFEST_DIR"))
        .join("../source-manager/fixtures/lower-history-hierarchy-nested");
    let temp = tempfile::tempdir().unwrap();
    let fallback = temp.path().join("fallback.log");
    let native = env!("CARGO_BIN_EXE_q3aformal-sourcecheck");
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let markers = |output: &[u8]| {
        String::from_utf8_lossy(output)
            .lines()
            .filter(|line| {
                [
                    "Q3A_BMC_STATUS ",
                    "Q3A_BMC_VACUITY ",
                    "Q3A_BMC_BOUNDARY_OBLIGATIONS ",
                    "Q3A_BMC_COUNTEREXAMPLE_CANDIDATE ",
                ]
                .iter()
                .any(|prefix| line.starts_with(prefix))
            })
            .map(str::to_owned)
            .collect::<Vec<_>>()
    };
    for (fixture, property, frames, witness) in [
        ("deep.q3a", "first.inner.p_two", "2", Some(2)),
        ("deep.q3a", "p_top", "2", Some(2)),
        ("parallel.q3a", "second.inner.p_two", "2", Some(2)),
        ("parallel.q3a", "p_top", "3", Some(3)),
        ("parallel.q3a", "p_top", "2", None),
    ] {
        let project = fixtures.join(fixture);
        let expected = reference.as_ref().map(|binary| {
            let output = Command::new(binary)
                .arg("--bmc")
                .arg(&project)
                .args(["--property", property, "--frames", frames])
                .output()
                .unwrap();
            assert!(output.status.success(), "{property}: {output:?}");
            markers(&output.stdout)
        });
        for product_command in [false, true] {
            let bundle = temp
                .path()
                .join(format!("{fixture}-{property}-{frames}-{product_command}"));
            let mut command = Command::new(native);
            if product_command {
                command.arg("prove").arg(&project).args(["--engine", "bmc"]);
            } else {
                command.arg("--bmc").arg(&project);
            }
            let output = run(
                command
                    .args(["--property", property, "--frames", frames, "--bundle-dir"])
                    .arg(&bundle),
                &fallback,
            );
            let exit_code = i32::from(product_command && witness.is_none());
            assert_eq!(
                output.status.code(),
                Some(exit_code),
                "{property}: {output:?}"
            );
            let actual = markers(if product_command {
                &output.stderr
            } else {
                &output.stdout
            });
            let status = if witness.is_some() {
                "BOUNDED_FAIL"
            } else {
                "BOUNDED_PASS"
            };
            assert!(
                actual.contains(&format!("Q3A_BMC_STATUS {status}")),
                "{actual:?}"
            );
            if let Some(frame) = witness {
                assert!(
                    actual.contains(&format!("Q3A_BMC_COUNTEREXAMPLE_CANDIDATE frame={frame}")),
                    "{actual:?}"
                );
            }
            if let Some(expected) = &expected {
                assert_eq!(&actual, expected, "{property}");
            }
            let verified = run(
                Command::new(native).arg("--verify-bundle").arg(&bundle),
                &fallback,
            );
            assert!(verified.status.success(), "{property}: {verified:?}");
            let report = String::from_utf8(verified.stdout).unwrap();
            assert!(
                report.contains("Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED"),
                "{report}"
            );
            if let Some(frame) = witness {
                assert!(
                    report.contains(&format!(
                        "Q3A_BUNDLE_TRACE_REPLAY VALIDATED frames={} candidate_frame={frame}",
                        frame + 1
                    )),
                    "{report}"
                );
            } else {
                assert!(
                    report.contains("Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED"),
                    "{report}"
                );
            }
        }
    }
    assert_eq!(fs::read_to_string(fallback).unwrap(), "");
}

#[test]
fn sampled_assumption_bundles_distinguish_pending_feasible_and_inconsistent_traces() {
    let fixtures = Path::new(env!("CARGO_MANIFEST_DIR"))
        .join("../source-manager/fixtures/lower-history-assumptions");
    let temp = tempfile::tempdir().unwrap();
    let fallback = temp.path().join("fallback.log");
    let native = env!("CARGO_BIN_EXE_q3aformal-sourcecheck");
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let markers = |stdout: &[u8]| {
        String::from_utf8_lossy(stdout)
            .lines()
            .filter(|line| {
                [
                    "Q3A_BMC_STATUS ",
                    "Q3A_BMC_VACUITY ",
                    "Q3A_BMC_BOUNDARY_OBLIGATIONS ",
                    "Q3A_BMC_COUNTEREXAMPLE_CANDIDATE ",
                ]
                .iter()
                .any(|prefix| line.starts_with(prefix))
            })
            .map(str::to_owned)
            .collect::<Vec<_>>()
    };
    for (fixture, property) in [
        ("direct", "p_false"),
        ("implication", "p_false"),
        ("feasible", "p_link"),
        ("hierarchy", "p_link"),
    ] {
        let project = fixtures.join(format!("{fixture}.q3a"));
        for bound in ["0", "1", "2"] {
            let bundle = temp.path().join(format!("{fixture}-{bound}"));
            let output = run(
                Command::new(native)
                    .arg("--bmc")
                    .arg(&project)
                    .args(["--property", property, "--frames", bound, "--bundle-dir"])
                    .arg(&bundle),
                &fallback,
            );
            assert!(output.status.success(), "{fixture} at {bound}: {output:?}");
            let status = if matches!(fixture, "feasible" | "hierarchy") {
                "BOUNDED_PASS"
            } else if bound == "2" {
                "INCONSISTENT_MODEL_OR_ASSUMPTIONS"
            } else {
                "BOUNDED_FAIL"
            };
            let actual = markers(&output.stdout);
            assert!(
                actual.contains(&format!("Q3A_BMC_STATUS {status}")),
                "{actual:?}"
            );
            if let Some(reference) = &reference {
                let oracle = Command::new(reference)
                    .arg("--bmc")
                    .arg(&project)
                    .args(["--property", property, "--frames", bound])
                    .output()
                    .unwrap();
                assert!(oracle.status.success(), "{oracle:?}");
                assert_eq!(actual, markers(&oracle.stdout), "{fixture} at {bound}");
            }
            let checked = run(
                Command::new(native).arg("--verify-bundle").arg(&bundle),
                &fallback,
            );
            assert!(
                checked.status.success(),
                "{fixture} at {bound}: {checked:?}"
            );
            let report = String::from_utf8_lossy(&checked.stdout);
            assert!(
                report.contains("Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED"),
                "{report}"
            );
            let evidence = if status == "BOUNDED_FAIL" {
                "Q3A_BUNDLE_TRACE_REPLAY VALIDATED"
            } else {
                "Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED"
            };
            assert!(report.contains(evidence), "{report}");
        }
    }
    assert_eq!(fs::read_to_string(fallback).unwrap(), "");
}

#[test]
fn sampled_cover_replays_hits_and_proves_misses_under_sampled_assumptions() {
    let project = Path::new(env!("CARGO_MANIFEST_DIR"))
        .join("../source-manager/fixtures/lower-history-assumptions/feasible.q3a");
    let temp = tempfile::tempdir().unwrap();
    let fallback = temp.path().join("fallback.log");
    let native = env!("CARGO_BIN_EXE_q3aformal-sourcecheck");
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    for (property, bound, covered) in [
        ("c_allowed", "2", true),
        ("c_excluded", "2", false),
        ("c_direct", "1", false),
        ("c_direct", "2", true),
        ("c_implication", "1", false),
        ("c_implication", "2", true),
        ("c_sequence", "1", false),
        ("c_sequence", "2", true),
    ] {
        let (status, result, evidence) = if covered {
            ("COVERED", "WITNESS_FOUND", "candidate_frame=2")
        } else {
            (
                "UNKNOWN",
                "NOT_FOUND_WITHIN_BOUND",
                "Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED",
            )
        };
        let bundle = temp.path().join(format!("{property}-{bound}"));
        let execute = |tool: &std::ffi::OsStr, output_directory: Option<&Path>| {
            let mut command = Command::new(tool);
            command
                .arg("--bmc")
                .arg(&project)
                .args(["--property", property, "--frames", bound]);
            if let Some(directory) = output_directory {
                command.arg("--bundle-dir").arg(directory);
            }
            let output = run(&mut command, &fallback);
            assert!(output.status.success(), "{property}: {output:?}");
            let stdout = String::from_utf8(output.stdout).unwrap();
            assert!(
                stdout.contains(&format!("Q3A_BMC_STATUS {status}")),
                "{stdout}"
            );
            assert!(
                stdout.contains(&format!("Q3A_BMC_COVER_RESULT {result}")),
                "{stdout}"
            );
        };
        execute(std::ffi::OsStr::new(native), Some(&bundle));
        if let Some(reference) = &reference {
            execute(reference, None);
        }
        let checked = run(
            Command::new(native).arg("--verify-bundle").arg(&bundle),
            &fallback,
        );
        assert!(checked.status.success(), "{property}: {checked:?}");
        let report = String::from_utf8_lossy(&checked.stdout);
        assert!(
            report.contains("Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED"),
            "{report}"
        );
        assert!(report.contains(evidence), "{report}");
    }
    assert!(fs::read(fallback).unwrap().is_empty());
}

#[test]
fn sampled_implications_check_each_side_at_its_own_start_and_revalidate() {
    let project = Path::new(env!("CARGO_MANIFEST_DIR"))
        .join("../source-manager/fixtures/lower-history-implication/project.q3a");
    let temp = tempfile::tempdir().unwrap();
    let fallback = temp.path().join("fallback.log");
    let native = env!("CARGO_BIN_EXE_q3aformal-sourcecheck");
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    for (property, bound, status, vacuity, candidate) in [
        ("p_ante", "1", "BOUNDED_PASS", "VACUOUS", None),
        ("p_ante", "2", "BOUNDED_FAIL", "NONVACUOUS", Some(2)),
        ("p_cons", "1", "BOUNDED_FAIL", "NONVACUOUS", Some(1)),
        ("p_both", "1", "BOUNDED_PASS", "VACUOUS", None),
        ("p_both", "2", "BOUNDED_FAIL", "NONVACUOUS", Some(2)),
        ("p_delayed", "4", "BOUNDED_FAIL", "NONVACUOUS", Some(2)),
        ("p_proven", "3", "BOUNDED_PASS", "NONVACUOUS", None),
        ("p_sequence", "2", "BOUNDED_FAIL", "NONVACUOUS", Some(0)),
    ] {
        let bundle = temp.path().join(format!("{property}-{bound}"));
        let output = run(
            Command::new(native)
                .arg("--bmc")
                .arg(&project)
                .args(["--property", property, "--frames", bound, "--bundle-dir"])
                .arg(&bundle),
            &fallback,
        );
        assert!(output.status.success(), "{property}: {output:?}");
        let actual = String::from_utf8(output.stdout).unwrap();
        assert!(
            actual.contains(&format!("Q3A_BMC_STATUS {status}")),
            "{actual}"
        );
        assert!(
            actual.contains(&format!("Q3A_BMC_VACUITY {vacuity}")),
            "{actual}"
        );
        if let Some(frame) = candidate {
            assert!(
                actual.contains(&format!("Q3A_BMC_COUNTEREXAMPLE_CANDIDATE frame={frame}")),
                "{actual}"
            );
        }
        if let Some(reference) = &reference {
            let output = Command::new(reference)
                .arg("--bmc")
                .arg(&project)
                .args(["--property", property, "--frames", bound])
                .output()
                .unwrap();
            assert!(output.status.success(), "{output:?}");
            let expected = String::from_utf8(output.stdout).unwrap();
            for marker in [
                "Q3A_BMC_STATUS ",
                "Q3A_BMC_VACUITY ",
                "Q3A_BMC_BOUNDARY_OBLIGATIONS ",
            ] {
                assert_eq!(
                    actual.lines().find(|line| line.starts_with(marker)),
                    expected.lines().find(|line| line.starts_with(marker)),
                    "{property} at {bound}: {marker}"
                );
            }
        }
        let verified = run(
            Command::new(native).arg("--verify-bundle").arg(&bundle),
            &fallback,
        );
        assert!(verified.status.success(), "{verified:?}");
        let report = String::from_utf8(verified.stdout).unwrap();
        assert!(
            report.contains("Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED"),
            "{report}"
        );
        if status == "BOUNDED_PASS" {
            assert!(
                report.contains("Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED"),
                "{report}"
            );
        } else {
            assert!(
                report.contains("Q3A_BUNDLE_TRACE_REPLAY VALIDATED"),
                "{report}"
            );
        }
    }
    assert_eq!(fs::read_to_string(fallback).unwrap(), "");
}

#[test]
fn sibling_sampled_history_matches_the_reference_and_replays_bundles() {
    let project = Path::new(env!("CARGO_MANIFEST_DIR"))
        .join("../source-manager/fixtures/lower-hierarchy-child-history/project.q3a");
    let temp = tempfile::tempdir().unwrap();
    let fallback = temp.path().join("fallback.log");
    let native = env!("CARGO_BIN_EXE_q3aformal-sourcecheck");
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let comparable = |output: &[u8]| {
        String::from_utf8_lossy(output)
            .lines()
            .filter(|line| {
                [
                    "Q3A_BMC_STATUS ",
                    "Q3A_BMC_VACUITY ",
                    "Q3A_BMC_COUNTEREXAMPLE_CANDIDATE ",
                ]
                .iter()
                .any(|prefix| line.starts_with(prefix))
            })
            .map(str::to_owned)
            .collect::<Vec<_>>()
    };
    for (property, frames, marker) in [
        ("first.p_one", "0", "Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED"),
        ("first.p_one", "1", "candidate_frame=1"),
        ("second.p_mixed", "2", "candidate_frame=2"),
        ("p_top", "2", "candidate_frame=2"),
    ] {
        let bundle = temp.path().join(format!("{property}-{frames}"));
        let output = run(
            Command::new(native)
                .arg("--bmc")
                .arg(&project)
                .args(["--property", property, "--frames", frames, "--bundle-dir"])
                .arg(&bundle),
            &fallback,
        );
        assert!(output.status.success(), "{output:?}");
        if let Some(reference) = &reference {
            let oracle = Command::new(reference)
                .arg("--bmc")
                .arg(&project)
                .args(["--property", property, "--frames", frames])
                .output()
                .unwrap();
            assert!(oracle.status.success(), "{oracle:?}");
            assert_eq!(comparable(&output.stdout), comparable(&oracle.stdout));
        }
        let checked = run(
            Command::new(native).arg("--verify-bundle").arg(&bundle),
            &fallback,
        );
        assert!(checked.status.success(), "{checked:?}");
        let log = String::from_utf8_lossy(&checked.stdout);
        assert!(log.contains(marker), "{log}");
        assert!(
            log.contains("Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED"),
            "{log}"
        );
    }
    assert_eq!(fs::read_to_string(fallback).unwrap(), "");
}

fn repair_report_integrity(bundle: &Path, report_path: &str, report: &str) {
    let path = bundle.join("manifest.json");
    let mut manifest = parse(&fs::read_to_string(&path).unwrap()).unwrap();
    let JsonValue::Object(fields) = &mut manifest else {
        unreachable!()
    };
    let JsonValue::Array(artifacts) = fields.get_mut("artifacts").unwrap() else {
        unreachable!()
    };
    let artifact = artifacts
        .iter_mut()
        .find(|item| item.at("path").unwrap().string().unwrap() == report_path)
        .unwrap();
    let JsonValue::Object(fields) = artifact else {
        unreachable!()
    };
    fields.insert(
        "sha256".into(),
        JsonValue::String(sha256_hex(report.as_bytes()).unwrap()),
    );
    fields.insert(
        "size_bytes".into(),
        JsonValue::Unsigned(report.len() as u64),
    );
    let bytes = q3aformal_bundle::serialize_manifest(&manifest).unwrap();
    fs::write(path, &bytes).unwrap();
    fs::write(
        bundle.join("manifest.sha256"),
        sha256_hex(bytes.as_bytes()).unwrap(),
    )
    .unwrap();
}
