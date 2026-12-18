use std::fs;
use std::path::PathBuf;
use std::process::Command;
use std::sync::atomic::{AtomicU64, Ordering};

static NEXT_TEMP: AtomicU64 = AtomicU64::new(0);

struct TempDir(PathBuf);

impl TempDir {
    fn new() -> Self {
        let nonce = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap_or_default()
            .as_nanos();
        let id = NEXT_TEMP.fetch_add(1, Ordering::Relaxed);
        let path = std::env::temp_dir().join(format!(
            "q3aformal-rust-pdr-prove-{}-{nonce}-{id}",
            std::process::id()
        ));
        fs::create_dir(&path).expect("create isolated PDR prove directory");
        Self(path)
    }

    fn path(&self, name: &str) -> PathBuf {
        self.0.join(name)
    }
}

impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

#[test]
fn multi_source_pdr_verifies_the_explicit_top_and_combinational_hierarchy() {
    let fixtures = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../source-manager/fixtures");
    let native = std::ffi::OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    for (fixture, property) in [
        ("lower-selected-top", "p_safe"),
        ("lower-hierarchy-direct-property", "p_h"),
        ("lower-hierarchy-child-property", "left.p_copy"),
        ("lower-hierarchy-child-property", "right.p_copy"),
    ] {
        let temporary = TempDir::new();
        let fallback = temporary.path("fallback.jsonl");
        let manifest = fixtures.join(fixture).join("project.q3a");
        let native_cert = temporary.path("native");
        let reference_cert = temporary.path("reference");
        let prove = |program: &std::ffi::OsStr, evidence: &std::path::Path| {
            let output = Command::new(program)
                .arg("prove")
                .arg(&manifest)
                .args(["--engine", "pdr", "--property", property, "--evidence-dir"])
                .arg(evidence)
                .args(["--max-depth", "16", "--max-queries", "10000"])
                .env_remove("RUST_ANYTHING_MODE")
                .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
                .output()
                .unwrap();
            assert!(output.status.success(), "{fixture}: {output:?}");
            assert!(String::from_utf8_lossy(&output.stdout).contains("\"status\":\"PROVEN\""));
            assert_eq!(fs::read_to_string(&fallback).unwrap_or_default(), "");
        };
        let verify = |program: &std::ffi::OsStr, evidence: &std::path::Path| {
            let output = Command::new(program)
                .arg("verify-pdr")
                .arg(&manifest)
                .args(["--property", property, "--evidence-dir"])
                .arg(evidence)
                .env_remove("RUST_ANYTHING_MODE")
                .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
                .output()
                .unwrap();
            assert!(output.status.success(), "{fixture}: {output:?}");
            assert!(
                String::from_utf8_lossy(&output.stdout).contains("Q3A_PDR_CERTIFICATE VERIFIED")
            );
            assert_eq!(fs::read_to_string(&fallback).unwrap_or_default(), "");
        };
        prove(native, &native_cert);
        verify(native, &native_cert);
        if let Some(reference) = &reference {
            prove(reference, &reference_cert);
            for name in ["initiation.cnf", "consecution.cnf", "safety.cnf"] {
                assert_eq!(
                    fs::read(native_cert.join(name)).unwrap(),
                    fs::read(reference_cert.join(name)).unwrap(),
                    "{fixture}: {name}"
                );
            }
            verify(native, &reference_cert);
            verify(reference, &native_cert);
        }
    }
}

#[test]
fn stateless_hierarchy_reports_sample_zero_witnesses_and_checks_unreachable_cover() {
    let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("../source-manager/fixtures/lower-hierarchy-direct-property");
    let temp = TempDir::new();
    let manifest = temp.path("project.q3a");
    let source = temp.path("top.sv");
    let original = fs::read_to_string(fixture.join("top.sv")).unwrap();
    let fallback = temp.path("fallback.jsonl");
    fs::copy(fixture.join("project.q3a"), &manifest).unwrap();
    fs::copy(fixture.join("leaf.sv"), temp.path("leaf.sv")).unwrap();
    let binary = env!("CARGO_BIN_EXE_q3aformal-sourcecheck");
    for (name, text, status, witness_label) in [
        (
            "failure",
            original.replace("y == a", "y != a"),
            "FAIL",
            "Q3A_BMC_COUNTEREXAMPLE_CANDIDATE frame=0",
        ),
        (
            "covered",
            original.replace("assert property", "cover property"),
            "COVERED",
            "Q3A_BMC_COVER_WITNESS frame=0",
        ),
        (
            "unreachable",
            original
                .replace("assert property", "cover property")
                .replace("y == a", "y != a"),
            "UNREACHABLE",
            "",
        ),
    ] {
        fs::write(&source, text).unwrap();
        let certificate = temp.path(&format!("{name}-certificate"));
        let bundle = temp.path(&format!("{name}-bundle"));
        let mut invocation = Command::new(binary);
        invocation
            .arg("prove")
            .arg(&manifest)
            .args(["--engine", "pdr", "--property", "p_h", "--evidence-dir"])
            .arg(&certificate)
            .args(["--max-depth", "16", "--max-queries", "10000"])
            .env_remove("RUST_ANYTHING_MODE")
            .env("RUST_ANYTHING_FALLBACK_LOG", &fallback);
        if !witness_label.is_empty() {
            invocation.arg("--bundle-dir").arg(&bundle);
        }
        let output = invocation.output().unwrap();
        assert!(output.status.success(), "{name}: {output:?}");
        assert!(
            String::from_utf8_lossy(&output.stdout).contains(&format!("\"status\":\"{status}\"")),
            "{name}: {output:?}"
        );
        let mut verification = Command::new(binary);
        verification.env("RUST_ANYTHING_FALLBACK_LOG", &fallback);
        let marker = if witness_label.is_empty() {
            verification
                .arg("verify-pdr")
                .arg(&manifest)
                .args(["--property", "p_h", "--evidence-dir"])
                .arg(&certificate);
            "Q3A_PDR_RESULT UNREACHABLE"
        } else {
            let stderr = String::from_utf8_lossy(&output.stderr);
            assert!(stderr.contains(witness_label), "{name}: {stderr}");
            assert!(
                stderr.contains("Q3A_BMC_REPLAY VALIDATED"),
                "{name}: {stderr}"
            );
            verification.arg("--verify-bundle").arg(&bundle);
            "candidate_frame=0"
        };
        let checked = verification.output().unwrap();
        assert!(checked.status.success(), "{name}: {checked:?}");
        assert!(
            String::from_utf8_lossy(&checked.stdout).contains(marker),
            "{name}: {checked:?}"
        );
        assert_eq!(fs::read_to_string(&fallback).unwrap_or_default(), "");
    }
}

#[test]
fn fixed_sequences_match_reference_horizons_and_witness_labels() {
    let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/fixtures/bmc-fixed-sequences/project.q3a");
    let temporary = TempDir::new();
    let fallback_log = temporary.path("fallback.jsonl");
    let native = std::ffi::OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let run = |program: &std::ffi::OsStr, command: &str, extra: &[&str]| {
        let output = Command::new(program)
            .arg(command)
            .arg(&manifest)
            .args(extra)
            .current_dir(&temporary.0)
            .env("RUST_ANYTHING_FALLBACK_LOG", &fallback_log)
            .output()
            .unwrap();
        assert!(
            output.status.success(),
            "{command} {extra:?}: {}",
            String::from_utf8_lossy(&output.stderr)
        );
        String::from_utf8(output.stdout).unwrap()
    };
    if let Some(reference) = &reference {
        assert_eq!(
            run(native, "--lower-project", &[]),
            run(reference, "--lower-project", &[])
        );
    }
    let markers = |text: &str| {
        text.lines()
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
        ("p_chain_fail", "3", "BOUNDED_PASS", "VACUOUS", None),
        ("p_chain_fail", "4", "BOUNDED_FAIL", "NONVACUOUS", Some(2)),
        ("p_chain_safe", "3", "BOUNDED_PASS", "NONVACUOUS", None),
        ("p_standalone", "1", "BOUNDED_PASS", "VACUOUS", None),
        ("p_standalone", "2", "BOUNDED_FAIL", "NONVACUOUS", Some(0)),
        ("p_repeat", "1", "BOUNDED_PASS", "VACUOUS", None),
        ("p_repeat", "2", "BOUNDED_FAIL", "NONVACUOUS", Some(0)),
        ("p_repeat_chain", "5", "BOUNDED_PASS", "VACUOUS", None),
        ("p_repeat_chain", "6", "BOUNDED_FAIL", "NONVACUOUS", Some(3)),
        ("p_unit_fail", "0", "BOUNDED_FAIL", "NONVACUOUS", Some(0)),
        ("p_range_antecedent", "0", "BOUNDED_PASS", "VACUOUS", None),
        (
            "p_range_antecedent",
            "1",
            "BOUNDED_FAIL",
            "NONVACUOUS",
            Some(1),
        ),
        ("p_range_consequent", "1", "BOUNDED_PASS", "VACUOUS", None),
        (
            "p_range_consequent",
            "2",
            "BOUNDED_FAIL",
            "NONVACUOUS",
            Some(0),
        ),
        ("p_range_merge", "4", "BOUNDED_PASS", "NONVACUOUS", None),
    ] {
        let args = ["--property", property, "--frames", bound];
        let actual = markers(&run(native, "--bmc", &args));
        assert!(actual.contains(&format!("Q3A_BMC_STATUS {status}")));
        assert!(actual.contains(&format!("Q3A_BMC_VACUITY {vacuity}")));
        let boundary = if property == "p_unit_fail" {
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
            assert_eq!(actual, markers(&run(reference, "--bmc", &args)));
        }
    }
    assert!(fs::read_to_string(fallback_log).unwrap().is_empty());

    let tir = q3aformal_source_manager::lower_scalar_assignments_json(&manifest).unwrap();
    let model = q3aformal_model::parse_tir_model_for_replay(&tir).unwrap();
    let result = q3aformal_transition::check_direct_assertion(
        &model,
        "p_chain_fail",
        4,
        q3aformal_sat::SolveLimits::default(),
    )
    .unwrap();
    let trace = result.counterexample_trace;
    assert!(
        q3aformal_transition::validate_bmc_counterexample(&model, "p_chain_fail", &trace, 2)
            .is_ok()
    );
    assert!(
        q3aformal_transition::validate_bmc_counterexample(&model, "p_chain_fail", &trace[..4], 2)
            .is_err()
    );
    assert!(
        q3aformal_transition::validate_bmc_counterexample(&model, "p_chain_fail", &trace, 4)
            .is_err()
    );

    let repeat_result = q3aformal_transition::check_direct_assertion(
        &model,
        "p_repeat_chain",
        6,
        q3aformal_sat::SolveLimits::default(),
    )
    .unwrap();
    let mut repeat_trace = repeat_result.counterexample_trace;
    assert_eq!(repeat_result.counterexample_frame, Some(3));
    assert!(
        q3aformal_transition::validate_bmc_counterexample(
            &model,
            "p_repeat_chain",
            &repeat_trace,
            3
        )
        .is_ok()
    );
    let request = model
        .signals
        .iter()
        .position(|signal| signal.name == "req")
        .unwrap();
    repeat_trace[1][request] = 0;
    assert!(
        q3aformal_transition::validate_bmc_counterexample(
            &model,
            "p_repeat_chain",
            &repeat_trace,
            3
        )
        .is_err()
    );
    repeat_trace[1][request] = 1;
    for sample in &mut repeat_trace[4..=6] {
        sample[request] = 1;
    }
    assert!(
        q3aformal_transition::validate_bmc_counterexample(
            &model,
            "p_repeat_chain",
            &repeat_trace,
            3
        )
        .is_err()
    );

    // Either legal length can satisfy the consequent. Alter only the corresponding sample.
    let ranged = q3aformal_transition::check_direct_assertion(
        &model,
        "p_range_consequent",
        2,
        q3aformal_sat::SolveLimits::default(),
    )
    .unwrap();
    assert_eq!(ranged.counterexample_frame, Some(0));
    let acknowledge = model
        .signals
        .iter()
        .position(|signal| signal.name == "ack")
        .unwrap();
    for sample in [1, 2] {
        let mut altered = ranged.counterexample_trace.clone();
        altered[sample][acknowledge] = 1;
        assert!(
            q3aformal_transition::validate_bmc_counterexample(
                &model,
                "p_range_consequent",
                &altered,
                0
            )
            .is_err()
        );
    }

    // The attempt beginning with launch must check the shorter and longer
    // antecedent, even though the shorter one already has a good consequent.
    let launch = model
        .signals
        .iter()
        .position(|signal| signal.name == "launch")
        .unwrap();
    let mut anchored = vec![vec![0; model.signals.len()]; 3];
    anchored[0][launch] = 1;
    anchored[0][request] = 1;
    anchored[1][request] = 1;
    anchored[1][acknowledge] = 1;
    assert!(
        q3aformal_transition::validate_bmc_counterexample(
            &model,
            "p_all_antecedent_lengths",
            &anchored,
            2
        )
        .is_ok()
    );
    assert!(
        q3aformal_transition::validate_bmc_counterexample(
            &model,
            "p_all_antecedent_lengths",
            &anchored,
            1
        )
        .is_err()
    );
}

#[test]
fn fixed_temporal_hierarchy_matches_reference_and_revalidates_bundles() {
    check_temporal_hierarchy("lower-hierarchy-fixed-temporal", "");
    check_temporal_hierarchy("lower-hierarchy-child-temporal", "check_a.");
}

fn check_temporal_hierarchy(fixture_name: &str, instance_prefix: &str) {
    let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("../source-manager/fixtures")
        .join(fixture_name);
    let manifest = fixture.join("project.q3a");
    let temporary = TempDir::new();
    let fallback = temporary.path("fallback.jsonl");
    let native = std::ffi::OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let lowered = Command::new(native)
        .arg("--lower-project")
        .arg(&manifest)
        .env_remove("RUST_ANYTHING_MODE")
        .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
        .output()
        .unwrap();
    assert!(lowered.status.success(), "{lowered:?}");
    assert_eq!(
        String::from_utf8(lowered.stdout).unwrap().trim_end(),
        fs::read_to_string(fixture.join("reference.json"))
            .unwrap()
            .trim_end()
    );
    let summary = |stdout: &[u8]| {
        String::from_utf8_lossy(stdout)
            .lines()
            .filter(|line| {
                [
                    "Q3A_BMC_STATUS ",
                    "Q3A_BMC_BOUNDARY_OBLIGATIONS ",
                    "Q3A_BMC_VACUITY ",
                    "Q3A_BMC_REPLAY ",
                    "Q3A_BMC_COUNTEREXAMPLE_CANDIDATE ",
                ]
                .iter()
                .any(|prefix| line.starts_with(prefix))
            })
            .map(str::to_owned)
            .collect::<Vec<_>>()
    };
    for (property, status, evidence) in [
        ("p_hold", "BOUNDED_FAIL", "candidate_frame=5"),
        (
            "p_later",
            "BOUNDED_PASS",
            "Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED",
        ),
        (
            "p_inactive",
            "BOUNDED_PASS",
            "Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED",
        ),
    ] {
        let property = format!("{instance_prefix}{property}");
        let bundle = temporary.path(&property);
        let run = |program: &std::ffi::OsStr, bundle: Option<&std::path::Path>| {
            let mut command = Command::new(program);
            command
                .arg("--bmc")
                .arg(&manifest)
                .args(["--property", &property, "--frames", "5"])
                .env_remove("RUST_ANYTHING_MODE")
                .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
                .current_dir(&temporary.0);
            if let Some(bundle) = bundle {
                command.arg("--bundle-dir").arg(bundle);
            }
            let output = command.output().unwrap();
            assert!(output.status.success(), "{property}: {output:?}");
            summary(&output.stdout)
        };
        let actual = run(native, Some(&bundle));
        assert!(actual.contains(&format!("Q3A_BMC_STATUS {status}")));
        assert!(actual.contains(&"Q3A_BMC_BOUNDARY_OBLIGATIONS INCOMPLETE".to_owned()));
        if let Some(reference) = &reference {
            assert_eq!(actual, run(reference, None), "{property}");
        }
        let verified = Command::new(native)
            .arg("--verify-bundle")
            .arg(&bundle)
            .env_remove("RUST_ANYTHING_MODE")
            .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
            .output()
            .unwrap();
        assert!(verified.status.success(), "{property}: {verified:?}");
        let stdout = String::from_utf8(verified.stdout).unwrap();
        assert!(
            stdout.contains("Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED"),
            "{stdout}"
        );
        assert!(stdout.contains(evidence), "{stdout}");
    }
    let prove = |binary: &std::ffi::OsStr| {
        let output = Command::new(binary)
            .arg("prove")
            .arg(&manifest)
            .args([
                "--engine",
                "bmc",
                "--property",
                &format!("{instance_prefix}p_inactive"),
                "--frames",
                "5",
            ])
            .env_remove("RUST_ANYTHING_MODE")
            .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
            .output()
            .unwrap();
        assert_eq!(output.status.code(), Some(1), "{output:?}");
        let stdout = std::str::from_utf8(&output.stdout).unwrap();
        let record = q3aformal_json::parse(stdout.trim()).unwrap();
        assert_eq!(
            record.at("status").unwrap().string().unwrap(),
            "BOUNDED_PASS"
        );
        record.at("properties").unwrap().array().unwrap()[0]
            .at("vacuity")
            .unwrap()
            .clone()
    };
    let vacuity = prove(native);
    assert_eq!(
        vacuity.at("activation").unwrap().string().unwrap(),
        "NOT_REACHED"
    );
    if let Some(reference) = &reference {
        assert_eq!(vacuity, prove(reference));
    }
    assert_eq!(fs::read_to_string(fallback).unwrap(), "");
}

#[test]
fn pipeline_history_and_single_sample_implications_match_native_bounded_results() {
    let pipeline = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("../../q3aformal/prototype/pdr-pipeline.q3a");
    let temporary = TempDir::new();
    let simple = temporary.path("temporal.q3a");
    fs::write(&simple, "Q3AFORMAL_PROJECT 2\ntop temporal\nsource systemverilog \"temporal.sv\"\noption profile Q3A-P0-R0.9.1\n").unwrap();
    fs::write(
        temporary.path("temporal.sv"),
        "module temporal(input logic clk, req);
            p_same: assert property (@(posedge clk) req |-> req);
            p_opposite: assert property (@(posedge clk) req |-> !req);
            p_inactive: assert property (@(posedge clk) 1'b0 |=> req);
         endmodule",
    )
    .unwrap();
    let fallback_log = temporary.path("fallback.jsonl");
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    for (manifest, property, bound, status, vacuity, boundary, candidate) in [
        (
            &pipeline,
            "p_bad",
            "0",
            "BOUNDED_PASS",
            "VACUOUS",
            "COMPLETE",
            None,
        ),
        (
            &pipeline,
            "p_bad",
            "1",
            "BOUNDED_PASS",
            "VACUOUS",
            "COMPLETE",
            None,
        ),
        (
            &pipeline,
            "p_bad",
            "2",
            "BOUNDED_FAIL",
            "NONVACUOUS",
            "COMPLETE",
            Some("frame=2"),
        ),
        (
            &pipeline,
            "p_bad",
            "5",
            "BOUNDED_FAIL",
            "NONVACUOUS",
            "COMPLETE",
            Some("frame=2"),
        ),
        (
            &pipeline,
            "p_safe",
            "5",
            "BOUNDED_PASS",
            "NONVACUOUS",
            "COMPLETE",
            None,
        ),
        (
            &pipeline,
            "p_temporal",
            "0",
            "BOUNDED_PASS",
            "VACUOUS",
            "INCOMPLETE",
            None,
        ),
        (
            &pipeline,
            "p_temporal",
            "1",
            "BOUNDED_FAIL",
            "NONVACUOUS",
            "INCOMPLETE",
            Some("frame=1"),
        ),
        (
            &simple,
            "p_same",
            "0",
            "BOUNDED_PASS",
            "NONVACUOUS",
            "COMPLETE",
            None,
        ),
        (
            &simple,
            "p_opposite",
            "0",
            "BOUNDED_FAIL",
            "NONVACUOUS",
            "COMPLETE",
            Some("frame=0"),
        ),
        (
            &simple,
            "p_inactive",
            "2",
            "BOUNDED_PASS",
            "VACUOUS",
            "INCOMPLETE",
            None,
        ),
    ] {
        let run = |program: &std::ffi::OsStr| {
            let output = Command::new(program)
                .arg("--bmc")
                .arg(manifest)
                .args(["--property", property, "--frames", bound])
                .env("RUST_ANYTHING_FALLBACK_LOG", &fallback_log)
                .current_dir(&temporary.0)
                .output()
                .unwrap();
            assert!(
                output.status.success(),
                "{property}/{bound}: {}",
                String::from_utf8_lossy(&output.stderr)
            );
            let output_text = String::from_utf8(output.stdout).unwrap();
            let markers = [
                "Q3A_BMC_STATUS ",
                "Q3A_BMC_BOUND ",
                "Q3A_BMC_VACUITY ",
                "Q3A_BMC_BOUNDARY_OBLIGATIONS ",
                "Q3A_BMC_REPLAY ",
                "Q3A_BMC_COUNTEREXAMPLE_CANDIDATE ",
            ];
            output_text
                .lines()
                .filter(|line| markers.iter().any(|prefix| line.starts_with(prefix)))
                .map(str::to_owned)
                .collect::<Vec<_>>()
        };
        let native = run(std::ffi::OsStr::new(env!(
            "CARGO_BIN_EXE_q3aformal-sourcecheck"
        )));
        assert!(native.contains(&format!("Q3A_BMC_STATUS {status}")));
        assert!(native.contains(&format!("Q3A_BMC_VACUITY {vacuity}")));
        assert!(native.contains(&format!("Q3A_BMC_BOUNDARY_OBLIGATIONS {boundary}")));
        if let Some(candidate) = candidate {
            assert!(native.contains(&format!("Q3A_BMC_COUNTEREXAMPLE_CANDIDATE {candidate}")));
            assert!(native.contains(&"Q3A_BMC_REPLAY VALIDATED".to_owned()));
        }
        if let Some(reference) = &reference {
            assert_eq!(native, run(reference), "{property}/{bound}");
        }
    }
    assert!(fs::read_to_string(fallback_log).unwrap().is_empty());
}

fn prove_and_reverify(fixture_name: &str) {
    let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/fixtures")
        .join(fixture_name);
    let manifest = fixture.join("project.q3a");
    let temporary = TempDir::new();
    let evidence = temporary.path("certificate");
    let fallback_log = temporary.path("fallback.jsonl");

    let output = Command::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"))
        .arg("prove")
        .arg(&manifest)
        .args(["--engine", "pdr", "--property", "p_safe", "--evidence-dir"])
        .arg(&evidence)
        .args(["--max-depth", "16", "--max-queries", "10000"])
        .env("RUST_ANYTHING_FALLBACK_LOG", &fallback_log)
        .output()
        .expect("run product prove --engine pdr command");
    let output_text = format!(
        "{}{}",
        String::from_utf8_lossy(&output.stdout),
        String::from_utf8_lossy(&output.stderr)
    );
    assert!(
        output.status.success(),
        "native PDR proof failed for {fixture_name}: {output_text}"
    );
    assert!(
        output_text.contains("\"status\":\"PROVEN\""),
        "native route did not report PROVEN for {fixture_name}: {output_text}"
    );
    assert!(
        output_text.contains("Q3A_PDR_CERTIFICATE VERIFIED"),
        "missing independently checked PDR certificate for {fixture_name}: {output_text}"
    );
    assert_eq!(
        fs::read_to_string(&fallback_log).expect("read fallback journal"),
        "",
        "native PDR proof unexpectedly delegated for {fixture_name}"
    );

    let verify = Command::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"))
        .arg("verify-pdr")
        .arg(&manifest)
        .args(["--property", "p_safe", "--evidence-dir"])
        .arg(&evidence)
        .env("RUST_ANYTHING_FALLBACK_LOG", &fallback_log)
        .output()
        .expect("reverify native PDR certificate");
    let verify_text = format!(
        "{}{}",
        String::from_utf8_lossy(&verify.stdout),
        String::from_utf8_lossy(&verify.stderr)
    );
    assert!(
        verify.status.success(),
        "Rust verifier rejected its native PDR certificate: {verify_text}"
    );
    assert!(verify_text.contains("Q3A_PDR_CERTIFICATE VERIFIED"));
    assert_eq!(
        fs::read_to_string(&fallback_log).expect("read fallback journal after verification"),
        "",
        "Rust certificate verification unexpectedly delegated"
    );

    if let Some(reference) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") {
        let reference_verify = Command::new(reference)
            .arg("verify-pdr")
            .arg(&manifest)
            .args(["--property", "p_safe", "--evidence-dir"])
            .arg(&evidence)
            .output()
            .expect("cross-check native certificate with the C++ reference");
        let reference_text = format!(
            "{}{}",
            String::from_utf8_lossy(&reference_verify.stdout),
            String::from_utf8_lossy(&reference_verify.stderr)
        );
        assert!(
            reference_verify.status.success(),
            "C++ reference rejected native certificate for {fixture_name}: {reference_text}"
        );
        assert!(reference_text.contains("Q3A_PDR_CERTIFICATE VERIFIED"));
    }
}

#[test]
fn product_pdr_default_and_auto_options_match_reference_certificate() {
    let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/fixtures/pdr-driven-signal/project.q3a");
    let scratch = TempDir::new();
    let fallback = scratch.path("fallback.jsonl");
    let baseline = scratch.path("baseline");
    let native = env!("CARGO_BIN_EXE_q3aformal-sourcecheck");

    let run =
        |program: &std::ffi::OsStr, evidence: &std::path::Path, engine: &str, reordered: bool| {
            let mut command = Command::new(program);
            command
                .arg("prove")
                .arg(&manifest)
                .args(["--engine", engine, "--property", "p_safe"]);
            if reordered {
                command.args(["--max-queries", "10000", "--feasibility-frames", "0"]);
            }
            let output = command
                .arg("--evidence-dir")
                .arg(evidence)
                .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
                .output()
                .unwrap();
            let result = String::from_utf8(output.stdout).unwrap();
            assert!(
                output.status.success(),
                "{result}\n{}",
                String::from_utf8_lossy(&output.stderr)
            );
            let record = result
                .lines()
                .rev()
                .find(|line| line.starts_with('{'))
                .unwrap_or_else(|| panic!("No PDR result record in {result}"));
            let result = q3aformal_json::parse(record).unwrap();
            assert_eq!(result.at("status").unwrap().string().unwrap(), "PROVEN");
            if engine == "auto" {
                let selection = result.at("engine_selection").unwrap();
                for (key, value) in [
                    ("requested", "auto"),
                    ("selected", "pdr"),
                    ("reason", "unbounded_reachability"),
                ] {
                    assert_eq!(selection.at(key).unwrap().string().unwrap(), value);
                }
            } else {
                assert!(result.at("engine_selection").is_err());
            }
            let configuration = result.at("run_configuration").unwrap();
            assert_eq!(
                configuration.at("maximum_depth").unwrap().number().unwrap(),
                32
            );
            assert_eq!(
                configuration
                    .at("maximum_search_queries")
                    .unwrap()
                    .number()
                    .unwrap(),
                10_000
            );
        };

    run(std::ffi::OsStr::new(native), &baseline, "pdr", false);
    let reordered = scratch.path("reordered");
    run(std::ffi::OsStr::new(native), &reordered, "pdr", true);
    let automatic = scratch.path("auto");
    run(std::ffi::OsStr::new(native), &automatic, "auto", true);
    assert_eq!(fs::read_to_string(&fallback).unwrap(), "");

    for obligation in ["initiation.cnf", "consecution.cnf", "safety.cnf"] {
        assert_eq!(
            fs::read(baseline.join(obligation)).unwrap(),
            fs::read(reordered.join(obligation)).unwrap(),
        );
        assert_eq!(
            fs::read(baseline.join(obligation)).unwrap(),
            fs::read(automatic.join(obligation)).unwrap(),
        );
    }
    if let Some(reference) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") {
        let cpp = scratch.path("reference");
        run(&reference, &cpp, "auto", true);
        for obligation in ["initiation.cnf", "consecution.cnf", "safety.cnf"] {
            assert_eq!(
                fs::read(baseline.join(obligation)).unwrap(),
                fs::read(cpp.join(obligation)).unwrap(),
                "different native {obligation}",
            );
        }
    }
}

#[test]
fn manifest_selected_pdr_matches_reference_depth_and_certificate() {
    let fixture =
        PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("tests/fixtures/pdr-driven-signal");
    let scratch = TempDir::new();
    let fallback = scratch.path("fallback.jsonl");
    let native = std::ffi::OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let manifest_text = fs::read_to_string(fixture.join("project.q3a")).unwrap();
    let manifest = scratch.path("project.q3a");
    fs::copy(fixture.join("source.sv"), scratch.path("source.sv")).unwrap();

    for (name, auto, manifest_depth, override_depth, expected_depth) in [
        ("fixed", false, true, false, 4),
        ("auto", true, true, false, 4),
        ("auto-explicit-depth", true, true, true, 8),
        ("auto-no-depth", true, false, false, 32),
    ] {
        let mut contents = if auto {
            manifest_text.replace("option engine pdr", "option engine auto")
        } else {
            manifest_text.clone()
        };
        if !manifest_depth {
            contents = contents
                .lines()
                .filter(|line| !line.starts_with("option depth "))
                .collect::<Vec<_>>()
                .join("\n");
            contents.push('\n');
        }
        fs::write(&manifest, contents).unwrap();
        let run = |program: &std::ffi::OsStr, evidence: &std::path::Path| {
            let mut command = Command::new(program);
            command
                .arg("prove")
                .arg(&manifest)
                .arg("--evidence-dir")
                .arg(evidence);
            if override_depth {
                command.args(["--max-depth", "8"]);
            }
            let output = command
                .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
                .output()
                .unwrap();
            let stdout = String::from_utf8(output.stdout).unwrap();
            assert!(
                output.status.success(),
                "{stdout}\n{}",
                String::from_utf8_lossy(&output.stderr)
            );
            let record = stdout.lines().rfind(|line| line.starts_with('{')).unwrap();
            let result = q3aformal_json::parse(record).unwrap();
            assert_eq!(result.at("status").unwrap().string().unwrap(), "PROVEN");
            let selection = result.at("engine_selection");
            if auto {
                let selection = selection.unwrap();
                assert_eq!(selection.at("selected").unwrap().string().unwrap(), "pdr");
                assert_eq!(
                    selection.at("reason").unwrap().string().unwrap(),
                    "unbounded_reachability"
                );
            } else {
                assert!(selection.is_err());
            }
            let config = result.at("run_configuration").unwrap();
            assert_eq!(config.at("property").unwrap().string().unwrap(), "p_safe");
            assert_eq!(
                config.at("maximum_depth").unwrap().number().unwrap(),
                expected_depth
            );
        };
        let evidence = scratch.path(&format!("{name}-native"));
        run(native, &evidence);
        if let Some(reference) = &reference {
            let cpp = scratch.path(&format!("{name}-cpp"));
            run(reference, &cpp);
            for obligation in ["initiation.cnf", "consecution.cnf", "safety.cnf"] {
                assert_eq!(
                    fs::read(evidence.join(obligation)).unwrap(),
                    fs::read(cpp.join(obligation)).unwrap(),
                    "{name}: {obligation}"
                );
            }
            let verification = Command::new(reference)
                .arg("verify-pdr")
                .arg(&manifest)
                .args(["--property", "p_safe", "--evidence-dir"])
                .arg(evidence)
                .output()
                .unwrap();
            assert!(
                verification.status.success(),
                "{}",
                String::from_utf8_lossy(&verification.stdout)
            );
            assert!(
                String::from_utf8_lossy(&verification.stdout)
                    .contains("Q3A_PDR_CERTIFICATE VERIFIED")
            );
        }
    }
    assert_eq!(fs::read_to_string(&fallback).unwrap(), "");
    if let Some(reference) = &reference {
        for (name, contents, options) in [
            (
                "duplicate-depth",
                manifest_text.clone(),
                &["--max-depth", "8"][..],
            ),
            (
                "conflicting-auto",
                manifest_text.replace("option engine pdr", "option engine auto"),
                &["--frames", "8"][..],
            ),
            (
                "invalid-manifest-depth",
                manifest_text.replace("option depth 4", "option depth +4"),
                &[][..],
            ),
        ] {
            let evidence = scratch.path(name);
            let log = scratch.path(&format!("{name}.jsonl"));
            fs::write(&manifest, contents).unwrap();
            let run = |program: &std::ffi::OsStr| {
                Command::new(program)
                    .arg("prove")
                    .arg(&manifest)
                    .arg("--evidence-dir")
                    .arg(&evidence)
                    .args(options)
                    .env("RUST_ANYTHING_FALLBACK_LOG", &log)
                    .env("Q3AFORMAL_REFERENCE_BINARY", reference)
                    .output()
                    .unwrap()
            };
            let expected = run(reference);
            let actual = run(native);
            assert_eq!(actual.status.code(), Some(2));
            assert_eq!(actual.status.code(), expected.status.code());
            assert!(String::from_utf8_lossy(&actual.stdout).contains("\"status\":\"SETUP_ERROR\""));
            assert!(!evidence.exists());
            assert_eq!(fs::read_to_string(log).unwrap().lines().count(), 1);
        }
    }
}

#[test]
fn product_prove_pdr_certifies_the_supported_certificate_matrix_natively() {
    for fixture in [
        "pdr-constant",
        "pdr-driven-signal",
        "pdr-direct-self-equality",
        "pdr-one-bit-inequality",
        "pdr-mixed-width-concat",
        "pdr-mixed-width-less-than",
        "pdr-mixed-width-ne",
        "pdr-mixed-width-le",
        "pdr-mixed-width-gt",
        "pdr-mixed-width-ge",
        "pdr-operator-le",
        "pdr-operator-gt",
        "pdr-operator-ge",
        "pdr-initialized-self-equality",
        "pdr-state-invariant",
        "pdr-variable-equality",
        "pdr-two-state-equality",
        "pdr-sampled-input-equality",
        "pdr-two-state-inequality",
        "pdr-packed-self-equality",
        "pdr-packed-swap-inequality",
        "pdr-packed-bitwise-equality",
        "pdr-packed-transform-inequality",
        "pdr-counter-wrap-equality",
        "pdr-counter-offset-inequality",
        "pdr-enabled-counter-equality",
        "pdr-procedural-counter-equality",
        "pdr-modulo-counter-equality",
        "pdr-case-state-range",
        "pdr-casez-state-priority",
        "pdr-input-assumption-proof",
        "pdr-input-protocol-proof",
    ] {
        prove_and_reverify(fixture);
    }
}

#[test]
fn sampled_input_state_updates_match_the_reference_proof_and_witness() {
    let fixture =
        PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("tests/fixtures/pdr-sampled-input-equality");
    let scratch = TempDir::new();
    let manifest = scratch.path("project.q3a");
    let source = scratch.path("source.sv");
    fs::copy(fixture.join("project.q3a"), &manifest).unwrap();
    let rtl = fs::read_to_string(fixture.join("source.sv")).unwrap();
    let native = std::ffi::OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let journal = scratch.path("fallback.log");
    let run = |binary: &std::ffi::OsStr, label: &str, status: &str| {
        let result = Command::new(binary)
            .arg("prove")
            .arg(&manifest)
            .args(["--engine", "pdr", "--property", "p_safe", "--evidence-dir"])
            .arg(scratch.path(&format!("{label}-certificate")))
            .args(["--max-depth", "16", "--max-queries", "10000"])
            .env_remove("RUST_ANYTHING_MODE")
            .env("RUST_ANYTHING_FALLBACK_LOG", &journal)
            .current_dir(&scratch.0)
            .output()
            .unwrap();
        let stdout = String::from_utf8(result.stdout).unwrap();
        let stderr = String::from_utf8(result.stderr).unwrap();
        assert!(result.status.success(), "{label}: {stdout}\n{stderr}");
        let record = stdout
            .lines()
            .rev()
            .find(|line| line.starts_with('{'))
            .unwrap_or_else(|| panic!("{label}: no result record in {stdout}"));
        let record = q3aformal_json::parse(record).unwrap();
        assert_eq!(record.at("status").unwrap().string().unwrap(), status);
        if status == "FAIL" {
            assert!(stderr.contains("Q3A_BMC_REPLAY VALIDATED"), "{stderr}");
            assert!(
                stderr.contains("Q3A_BMC_COUNTEREXAMPLE_CANDIDATE frame=1"),
                "{stderr}"
            );
            let bundle = record.at("bundle_dir").unwrap().string().unwrap();
            let verify = Command::new(binary)
                .arg("--verify-bundle")
                .arg(bundle)
                .output()
                .unwrap();
            assert!(
                verify.status.success(),
                "{label}: {}",
                String::from_utf8_lossy(&verify.stderr)
            );
            assert!(String::from_utf8_lossy(&verify.stdout).contains("candidate_frame=1"));
        }
    };

    fs::write(&source, &rtl).unwrap();
    run(native, "native-proof", "PROVEN");
    assert!(fs::read_to_string(&journal).unwrap().is_empty());
    if let Some(reference) = &reference {
        run(reference, "reference-proof", "PROVEN");
        for name in ["initiation.cnf", "consecution.cnf", "safety.cnf"] {
            assert_eq!(
                fs::read(scratch.path("native-proof-certificate").join(name)).unwrap(),
                fs::read(scratch.path("reference-proof-certificate").join(name)).unwrap(),
                "{name}",
            );
        }
    }

    for (label, expression, enabled) in [
        ("not", "~data", false),
        ("and", "data & 3'd5", false),
        ("or", "3'd5 | data", false),
        ("xor", "data ^ 3'd5", false),
        ("xnor", "data ~^ 3'd5", false),
        ("xnor-alternate", "data ^~ 3'd5", false),
        ("xor-two-inputs", "data ^ other", false),
        ("add", "data + 3'd5", false),
        ("add-two-inputs", "data + other", false),
        ("subtract", "data - 3'd5", false),
        ("subtract-from-literal", "3'd5 - data", false),
        ("subtract-two-inputs", "data - other", false),
        ("add-to-state", "STATE + data", false),
        ("add-from-state", "data + STATE", false),
        ("subtract-from-state", "STATE - data", false),
        ("subtract-state-from-input", "data - STATE", false),
        ("enabled-add-to-state", "STATE + data", true),
    ] {
        let make_update = |target: &str| {
            let expression = expression.replace("STATE", target);
            let guard = if enabled { "if (en) " } else { "" };
            format!("{guard}{target} <= {expression};")
        };
        let mut source_text = rtl
            .replace("[2:0] data,", "[2:0] data, other,")
            .replace("q <= data;", &make_update("q"))
            .replace("r <= data;", &make_update("r"));
        if enabled {
            source_text = source_text.replace("logic clk,", "logic clk, en,");
        }
        fs::write(&source, source_text).unwrap();
        let native_label = format!("native-{label}");
        let native_certificate = scratch.path(&format!("{native_label}-certificate"));
        run(native, &native_label, "PROVEN");
        assert!(fs::read_to_string(&journal).unwrap().is_empty(), "{label}");
        if let Some(reference) = &reference {
            run(reference, &format!("reference-{label}"), "PROVEN");
            for name in ["initiation.cnf", "consecution.cnf", "safety.cnf"] {
                assert_eq!(
                    fs::read(native_certificate.join(name)).unwrap(),
                    fs::read(
                        scratch
                            .path(&format!("reference-{label}-certificate"))
                            .join(name)
                    )
                    .unwrap(),
                    "{label} {name}",
                );
            }
            let checked = Command::new(reference)
                .arg("verify-pdr")
                .arg(&manifest)
                .args(["--property", "p_safe", "--evidence-dir"])
                .arg(&native_certificate)
                .output()
                .unwrap();
            assert!(
                checked.status.success()
                    && String::from_utf8_lossy(&checked.stdout)
                        .contains("Q3A_PDR_CERTIFICATE VERIFIED"),
                "{label}: {}\n{}",
                String::from_utf8_lossy(&checked.stdout),
                String::from_utf8_lossy(&checked.stderr),
            );
        }
    }

    fs::write(
        &source,
        rtl.replace("q <= data;", "q <= data ^ 3'd1;")
            .replace("r <= data;", "r <= data ^ 3'd2;"),
    )
    .unwrap();
    run(native, "native-xor-witness", "FAIL");
    assert!(fs::read_to_string(&journal).unwrap().is_empty());
    if let Some(reference) = &reference {
        run(reference, "reference-xor-witness", "FAIL");
    }

    fs::write(
        &source,
        rtl.replace("q <= data;", "q <= data + 3'd1;")
            .replace("r <= data;", "r <= data - 3'd1;"),
    )
    .unwrap();
    run(native, "native-arithmetic-witness", "FAIL");
    assert!(fs::read_to_string(&journal).unwrap().is_empty());
    if let Some(reference) = &reference {
        run(reference, "reference-arithmetic-witness", "FAIL");
    }

    fs::write(
        &source,
        rtl.replace("logic clk,", "logic clk, en,")
            .replace("q <= data;", "if (en) q <= q + data;")
            .replace("r <= data;", "if (en) r <= r - data;"),
    )
    .unwrap();
    run(native, "native-enabled-arithmetic-witness", "FAIL");
    assert!(fs::read_to_string(&journal).unwrap().is_empty());
    if let Some(reference) = &reference {
        run(reference, "reference-enabled-arithmetic-witness", "FAIL");
    }

    fs::write(
        &source,
        rtl.replace("[2:0] data,", "[2:0] data, other,")
            .replace("r <= data;", "r <= other;"),
    )
    .unwrap();
    run(native, "native-witness", "FAIL");
    assert!(fs::read_to_string(&journal).unwrap().is_empty());
    if let Some(reference) = &reference {
        run(reference, "reference-witness", "FAIL");
        fs::write(&source, rtl.replace("<= data;", "<= (data + 3'd1) ^ 3'd2;")).unwrap();
        run(reference, "reference-nested-arithmetic", "PROVEN");
        run(native, "delegated-nested-arithmetic", "PROVEN");
        assert!(fs::read_to_string(&journal).unwrap().starts_with("prove "));
        fs::write(&journal, "").unwrap();
        fs::write(
            &source,
            rtl.replace("q <= data;", "q <= (q + data) ^ 3'd2;")
                .replace("r <= data;", "r <= (r + data) ^ 3'd2;"),
        )
        .unwrap();
        run(reference, "reference-nested-mixed-arithmetic", "PROVEN");
        run(native, "delegated-nested-mixed-arithmetic", "PROVEN");
        assert!(fs::read_to_string(&journal).unwrap().starts_with("prove "));
        fs::write(&journal, "").unwrap();
        fs::write(
            &source,
            rtl.replace("[2:0]", "").replace("q <= data;", "q <= clk;"),
        )
        .unwrap();
        run(reference, "reference-clock", "FAIL");
        run(native, "delegated-clock", "FAIL");
        assert!(fs::read_to_string(&journal).unwrap().starts_with("prove "));
    }
}

#[test]
fn false_properties_publish_replayed_bundles_without_delegating() {
    for (fixture, frame, final_value) in [
        ("pdr-two-state-inequality", 0, "name=r width=1 value=0x1"),
        ("pdr-assumed-witnesses", 1, "name=q width=1 value=0x1"),
        (
            "pdr-input-protocol-witnesses",
            1,
            "name=q width=1 value=0x1",
        ),
        (
            "pdr-casez-state-priority",
            2,
            "name=state_q width=2 value=0x2",
        ),
    ] {
        check_native_counterexample(fixture, frame, final_value);
    }
}

#[test]
fn contradictory_input_assumptions_return_inconclusive_without_certificate() {
    let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/fixtures/pdr-conflicting-input-assumptions/project.q3a");
    let temporary = TempDir::new();
    let evidence = temporary.path("certificate");
    let fallback_log = temporary.path("fallback.jsonl");
    let run = |program: &std::ffi::OsStr| {
        let output = Command::new(program)
            .arg("prove")
            .arg(&manifest)
            .args(["--engine", "pdr", "--property", "p_safe", "--evidence-dir"])
            .arg(&evidence)
            .args(["--max-depth", "16", "--max-queries", "10000"])
            .env("RUST_ANYTHING_FALLBACK_LOG", &fallback_log)
            .current_dir(&temporary.0)
            .output()
            .unwrap();
        let stdout = String::from_utf8_lossy(&output.stdout);
        assert_eq!(
            output.status.code(),
            Some(1),
            "{stdout}\n{}",
            String::from_utf8_lossy(&output.stderr)
        );
        let record = q3aformal_json::parse(stdout.trim()).unwrap();
        assert_eq!(
            record.at("status").unwrap().string().unwrap(),
            "INCONSISTENT_MODEL_OR_ASSUMPTIONS"
        );
        assert!(record.at("certificate").is_err());
        assert!(record.at("bundle_dir").is_err());
        assert!(!evidence.exists());
        record.at("properties").unwrap().clone()
    };
    let actual = run(std::ffi::OsStr::new(env!(
        "CARGO_BIN_EXE_q3aformal-sourcecheck"
    )));
    if let Some(reference) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") {
        assert_eq!(actual, run(&reference));
    }
    assert!(fs::read_to_string(fallback_log).unwrap().is_empty());
}

#[test]
fn direct_cover_hits_run_natively_and_respect_bundle_option() {
    let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/fixtures/pdr-casez-state-priority/project.q3a");
    let temporary = TempDir::new();
    let evidence = temporary.path("certificate");
    let bundle = temporary.path("cover-bundle");
    let fallback_log = temporary.path("fallback.jsonl");
    let binary = env!("CARGO_BIN_EXE_q3aformal-sourcecheck");
    for (property, frame) in [("p_initial", 0), ("p_reached", 2)] {
        let mut command = Command::new(binary);
        command
            .arg("prove")
            .arg(&manifest)
            .args(["--engine", "pdr", "--property", property, "--evidence-dir"])
            .arg(&evidence)
            .args(["--max-depth", "16", "--max-queries", "10000"])
            .env("RUST_ANYTHING_FALLBACK_LOG", &fallback_log)
            .current_dir(&temporary.0);
        if frame != 0 {
            command.arg("--bundle-dir").arg(&bundle);
        }
        let output = command.output().expect("run native PDR cover");
        let stdout = String::from_utf8_lossy(&output.stdout);
        let stderr = String::from_utf8_lossy(&output.stderr);
        assert!(output.status.success(), "{property}: {stdout}\n{stderr}");
        let record = q3aformal_json::parse(stdout.trim()).expect("parse cover result");
        assert_eq!(record.at("status").unwrap().string().unwrap(), "COVERED");
        assert_eq!(
            record
                .at("run_configuration")
                .unwrap()
                .at("goal")
                .unwrap()
                .string()
                .unwrap(),
            "cover"
        );
        assert!(stderr.contains(&format!("Q3A_BMC_COVER_WITNESS frame={frame}")));
        assert!(stderr.contains("Q3A_BMC_REPLAY VALIDATED"));
        assert!(record.at("certificate").is_err());
        assert!(!evidence.exists());
        assert_eq!(record.at("bundle_dir").is_ok(), frame != 0);
        assert_eq!(bundle.exists(), frame != 0);
        assert!(!temporary.path("q3aformal-results").exists());
        assert!(fs::read_to_string(&fallback_log).unwrap().is_empty());
    }
    let verification = Command::new(binary)
        .arg("--verify-bundle")
        .arg(&bundle)
        .env("RUST_ANYTHING_FALLBACK_LOG", &fallback_log)
        .output()
        .unwrap();
    assert!(
        verification.status.success(),
        "{}",
        String::from_utf8_lossy(&verification.stderr)
    );
    let checked = String::from_utf8_lossy(&verification.stdout);
    assert!(checked.contains("candidate_frame=2"));
    assert!(checked.contains("Q3A_BUNDLE_BMC_WITNESS_QUERY REGENERATED_MATCHED"));
    assert!(fs::read_to_string(&fallback_log).unwrap().is_empty());
    if let Some(reference) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") {
        let checked = Command::new(&reference)
            .arg("--verify-bundle")
            .arg(&bundle)
            .output()
            .unwrap();
        assert!(
            checked.status.success(),
            "{}",
            String::from_utf8_lossy(&checked.stderr)
        );
        assert!(String::from_utf8_lossy(&checked.stdout).contains("candidate_frame=2"));
        let limited = Command::new(binary)
            .arg("prove")
            .arg(&manifest)
            .args([
                "--engine",
                "pdr",
                "--property",
                "p_reached",
                "--evidence-dir",
            ])
            .arg(&evidence)
            .args(["--max-depth", "1", "--max-queries", "10000"])
            .env("Q3AFORMAL_REFERENCE_BINARY", reference)
            .output()
            .unwrap();
        assert_eq!(limited.status.code(), Some(1));
        let stdout = String::from_utf8_lossy(&limited.stdout);
        let record = q3aformal_json::parse(stdout.trim()).unwrap();
        assert_eq!(record.at("status").unwrap().string().unwrap(), "UNKNOWN");
        assert!(record.at("certificate").is_err());
        assert!(!evidence.exists());
    }
}

#[test]
fn assumed_covers_publish_verifiable_witness_bundles() {
    for fixture in ["pdr-assumed-witnesses", "pdr-input-protocol-witnesses"] {
        check_assumed_cover_bundle(fixture);
    }
}

fn check_assumed_cover_bundle(fixture: &str) {
    let binary = env!("CARGO_BIN_EXE_q3aformal-sourcecheck");
    let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/fixtures")
        .join(fixture)
        .join("project.q3a");
    let temporary = TempDir::new();
    let evidence = temporary.path("certificate");
    let bundle = temporary.path("cover-bundle");
    let fallback = temporary.path("fallback.jsonl");
    let output = Command::new(binary)
        .arg("prove")
        .arg(manifest)
        .args(["--engine", "pdr", "--property", "p_hit", "--evidence-dir"])
        .arg(&evidence)
        .args([
            "--max-depth",
            "16",
            "--max-queries",
            "10000",
            "--bundle-dir",
        ])
        .arg(&bundle)
        .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
        .output()
        .unwrap();
    let stdout = String::from_utf8_lossy(&output.stdout);
    let stderr = String::from_utf8_lossy(&output.stderr);
    assert!(output.status.success(), "{stdout}\n{stderr}");
    let record = q3aformal_json::parse(stdout.trim()).unwrap();
    assert_eq!(record.at("status").unwrap().string().unwrap(), "COVERED");
    assert!(stderr.contains("Q3A_BMC_COVER_WITNESS frame=1"));
    assert!(!evidence.exists());
    assert!(fs::read_to_string(&fallback).unwrap().is_empty());
    let verify_bundle = |program: &std::ffi::OsStr| {
        let verification = Command::new(program)
            .arg("--verify-bundle")
            .arg(&bundle)
            .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
            .output()
            .unwrap();
        let checked = String::from_utf8_lossy(&verification.stdout);
        assert!(
            verification.status.success(),
            "{checked}\n{}",
            String::from_utf8_lossy(&verification.stderr)
        );
        assert!(checked.contains("candidate_frame=1"));
        assert!(checked.contains("Q3A_BUNDLE_STATUS REVALIDATED"));
        checked.contains("Q3A_BUNDLE_BMC_WITNESS_QUERY REGENERATED_MATCHED")
    };
    assert!(verify_bundle(std::ffi::OsStr::new(binary)));
    if let Some(reference) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") {
        verify_bundle(&reference);
    }
    assert!(fs::read_to_string(fallback).unwrap().is_empty());
}

#[test]
fn direct_unreachable_covers_certify_and_reverify_natively() {
    let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/fixtures/pdr-casez-state-priority/project.q3a");
    let rust = std::ffi::OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    for property in ["p_unreachable", "p_out_of_range"] {
        let temporary = TempDir::new();
        let fallback_log = temporary.path("fallback.jsonl");
        let native = temporary.path("native-certificate");
        let original = temporary.path("reference-certificate");
        let prove = |program: &std::ffi::OsStr, evidence: &std::path::Path| {
            let output = Command::new(program)
                .arg("prove")
                .arg(&manifest)
                .args(["--engine", "pdr", "--property", property, "--evidence-dir"])
                .arg(evidence)
                .args(["--max-depth", "16", "--max-queries", "10000"])
                .env("RUST_ANYTHING_FALLBACK_LOG", &fallback_log)
                .output()
                .unwrap();
            let stdout = String::from_utf8_lossy(&output.stdout);
            assert!(
                output.status.success(),
                "{property}: {stdout}\n{}",
                String::from_utf8_lossy(&output.stderr)
            );
            let record = q3aformal_json::parse(stdout.lines().last().unwrap()).unwrap();
            assert_eq!(
                record.at("status").unwrap().string().unwrap(),
                "UNREACHABLE"
            );
            assert!(record.at("certificate").is_ok());
            assert!(record.at("bundle_dir").is_err());
        };
        let verify = |program: &std::ffi::OsStr, evidence: &std::path::Path| {
            let output = Command::new(program)
                .arg("verify-pdr")
                .arg(&manifest)
                .args(["--property", property, "--evidence-dir"])
                .arg(evidence)
                .env("RUST_ANYTHING_FALLBACK_LOG", &fallback_log)
                .output()
                .unwrap();
            let checked = String::from_utf8_lossy(&output.stdout);
            assert!(
                output.status.success(),
                "{property}: {checked}\n{}",
                String::from_utf8_lossy(&output.stderr)
            );
            assert!(checked.contains("Q3A_PDR_RESULT UNREACHABLE"));
        };
        prove(rust, &native);
        verify(rust, &native);
        if let Some(reference) = &reference {
            prove(reference, &original);
            for obligation in ["initiation.cnf", "consecution.cnf", "safety.cnf"] {
                assert_eq!(
                    fs::read(native.join(obligation)).unwrap(),
                    fs::read(original.join(obligation)).unwrap(),
                    "{property}: {obligation}"
                );
            }
            verify(reference, &native);
            verify(rust, &original);
        }
        assert!(
            fs::read_to_string(fallback_log).unwrap().is_empty(),
            "{property}"
        );
    }
}

fn check_native_counterexample(fixture: &str, frame: u64, final_value: &str) {
    let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/fixtures")
        .join(fixture)
        .join("project.q3a");
    let temporary = TempDir::new();
    let evidence = temporary.path("certificate");
    let fallback_log = temporary.path("fallback.jsonl");
    let output = Command::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"))
        .arg("prove")
        .arg(manifest)
        .args(["--engine", "pdr", "--property", "p_bad", "--evidence-dir"])
        .arg(&evidence)
        .args(["--max-depth", "16", "--max-queries", "10000"])
        .env("RUST_ANYTHING_FALLBACK_LOG", &fallback_log)
        .current_dir(&temporary.0)
        .output()
        .expect("run false comparison through product CLI");
    let stdout = String::from_utf8_lossy(&output.stdout);
    let stderr = String::from_utf8_lossy(&output.stderr);
    assert!(output.status.success(), "{fixture}: {stdout}\n{stderr}");
    let record = q3aformal_json::parse(stdout.trim()).expect("parse native FAIL JSON");
    assert_eq!(record.at("status").unwrap().string().unwrap(), "FAIL");
    assert_eq!(record.at("exit_code").unwrap().number().unwrap(), 0);
    assert!(record.at("certificate").is_err());
    assert!(stderr.contains("Q3A_BMC_REPLAY VALIDATED"));
    assert!(stderr.contains(&format!("Q3A_BMC_COUNTEREXAMPLE_CANDIDATE frame={frame}")));
    assert!(stderr.contains(&format!("Q3A_BMC_TRACE_SIGNAL frame={frame} {final_value}")));
    assert!(!evidence.exists());
    assert!(fs::read_to_string(&fallback_log).unwrap().is_empty());

    let bundle = PathBuf::from(record.at("bundle_dir").unwrap().string().unwrap());
    assert_eq!(
        bundle.parent(),
        Some(temporary.path("q3aformal-results").as_path())
    );
    let verification = Command::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"))
        .arg("--verify-bundle")
        .arg(&bundle)
        .env("RUST_ANYTHING_FALLBACK_LOG", &fallback_log)
        .output()
        .expect("reverify published native PDR witness");
    let checked = String::from_utf8_lossy(&verification.stdout);
    assert!(
        verification.status.success() && checked.contains("Q3A_BUNDLE_STATUS REVALIDATED"),
        "{fixture}: {checked}\n{}",
        String::from_utf8_lossy(&verification.stderr)
    );
    assert!(
        checked.contains(&format!("candidate_frame={frame}")),
        "{fixture}: {checked}"
    );
    assert!(checked.contains("Q3A_BUNDLE_BMC_WITNESS_QUERY REGENERATED_MATCHED"));
    assert!(fs::read_to_string(&fallback_log).unwrap().is_empty());
    if let Some(reference) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") {
        let verification = Command::new(reference)
            .arg("--verify-bundle")
            .arg(&bundle)
            .output()
            .expect("reverify native PDR witness with C++");
        let checked = String::from_utf8_lossy(&verification.stdout);
        assert!(
            verification.status.success()
                && checked.contains("Q3A_BUNDLE_STATUS REVALIDATED")
                && checked.contains(&format!("candidate_frame={frame}")),
            "{fixture}: {checked}\n{}",
            String::from_utf8_lossy(&verification.stderr)
        );
    }
    if frame == 0 {
        check_rehashed_query_is_rejected(&bundle, &fallback_log);
    }
}

fn check_rehashed_query_is_rejected(bundle: &std::path::Path, fallback_log: &std::path::Path) {
    use q3aformal_sat::sha256_hex;

    let query_path = bundle.join("queries/p_bad.cnf");
    let mut query = fs::read(&query_path).unwrap();
    let old_query_hash = sha256_hex(&query).unwrap();
    let header = query.iter().position(|byte| *byte == b'\n').unwrap();
    let digit = query[header + 1..]
        .iter_mut()
        .find(|byte| matches!(**byte, b'1'..=b'9'))
        .unwrap();
    *digit = if *digit == b'1' { b'2' } else { b'1' };
    let new_query_hash = sha256_hex(&query).unwrap();
    fs::write(&query_path, &query).unwrap();

    let manifest_path = bundle.join("manifest.json");
    let mut manifest = fs::read_to_string(&manifest_path)
        .unwrap()
        .replace(&old_query_hash, &new_query_hash);
    for report in ["summary.json", "properties/p_bad/property.json"] {
        let path = bundle.join(report);
        let prior = fs::read_to_string(&path).unwrap();
        let changed = prior.replace(&old_query_hash, &new_query_hash);
        assert_ne!(changed, prior);
        manifest = manifest.replace(
            &sha256_hex(prior.as_bytes()).unwrap(),
            &sha256_hex(changed.as_bytes()).unwrap(),
        );
        fs::write(path, changed).unwrap();
    }
    fs::write(&manifest_path, &manifest).unwrap();
    fs::write(
        bundle.join("manifest.sha256"),
        format!("{}\n", sha256_hex(manifest.as_bytes()).unwrap()),
    )
    .unwrap();
    q3aformal_bundle::verify_integrity(bundle).expect("rewritten bundle passes integrity checks");

    let failure = Command::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"))
        .arg("--verify-bundle")
        .arg(bundle)
        .env("RUST_ANYTHING_FALLBACK_LOG", fallback_log)
        .output()
        .expect("reject rewritten counterexample query");
    assert!(!failure.status.success());
    let stderr = String::from_utf8_lossy(&failure.stderr);
    assert!(
        stderr.contains("regenerated BMC assertion query CNF differs"),
        "{stderr}"
    );
    assert!(fs::read_to_string(fallback_log).unwrap().is_empty());
}
