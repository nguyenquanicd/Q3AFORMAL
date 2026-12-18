use q3aformal_json::JsonValue;
use std::ffi::{OsStr, OsString};
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, Output};
use std::time::{SystemTime, UNIX_EPOCH};

struct TempDir(PathBuf);

impl TempDir {
    fn create() -> Self {
        let nonce = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let directory = std::env::temp_dir().join(format!(
            "q3aformal-product-bmc-{}-{nonce}",
            std::process::id()
        ));
        fs::create_dir(&directory).unwrap();
        Self(directory)
    }
}

impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn proof(
    program: &OsStr,
    root: &Path,
    project: &Path,
    property: &str,
    frames: &str,
    reference: Option<&OsString>,
) -> Output {
    let mut command = Command::new(program);
    command
        .arg("prove")
        .arg(project)
        .args([
            "--engine",
            "bmc",
            "--property",
            property,
            "--frames",
            frames,
        ])
        .env_remove("RUST_ANYTHING_MODE")
        .env_remove("Q3A_MEMORY_LIMIT_MIB")
        .env_remove("Q3A_MEMORY_RESERVE_MIB")
        .env("RUST_ANYTHING_FALLBACK_LOG", root.join("fallback.log"))
        .current_dir(root);
    if let Some(reference) = reference {
        command.env("Q3AFORMAL_REFERENCE_BINARY", reference);
    }
    command.output().unwrap()
}

fn comparable(mut summary: JsonValue) -> JsonValue {
    let JsonValue::Object(record) = &mut summary else {
        panic!("expected summary object")
    };
    record.remove("elapsed_ms");
    record.remove("bundle_dir");
    let JsonValue::Object(configuration) = record.get_mut("run_configuration").unwrap() else {
        panic!("expected run configuration");
    };
    let build = configuration.remove("build_id").unwrap();
    assert_eq!(build.string().unwrap().len(), 64);
    // These fields describe the running solver, rather than the fixture.
    for field in [
        "search_private_limit_bytes",
        "search_configured_private_limit_bytes",
        "search_host_private_limit_bytes",
        "search_private_baseline_bytes",
        "search_available_at_start_bytes",
        "search_physical_reserve_bytes",
        "process_peak_resident_memory_bytes",
    ] {
        assert!(
            configuration.remove(field).unwrap().number().is_ok(),
            "{field}"
        );
    }
    assert!(
        configuration
            .remove("search_available_memory_source")
            .unwrap()
            .string()
            .is_ok()
    );
    assert!(
        configuration
            .remove("process_peak_resident_memory_measured")
            .unwrap()
            .boolean()
            .is_ok()
    );
    summary
}

#[test]
fn product_bmc_preserves_split_history_activation_in_its_json_report() {
    let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("../source-manager/fixtures/lower-history-implication/project.q3a");
    let temporary = TempDir::create();
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    for (property, frames, code, activation) in [
        ("p_both", "1", 1, "NOT_REACHED"),
        ("p_cons", "1", 0, "REACHED"),
        ("p_proven", "3", 1, "REACHED"),
    ] {
        let output = proof(
            native,
            &temporary.0,
            &fixture,
            property,
            frames,
            reference.as_ref(),
        );
        assert_eq!(output.status.code(), Some(code), "{output:?}");
        let summary = |output: &Output| {
            q3aformal_json::parse(std::str::from_utf8(&output.stdout).unwrap().trim()).unwrap()
        };
        let document = summary(&output);
        let actual = &document.at("properties").unwrap().array().unwrap()[0];
        assert_eq!(
            actual
                .at("vacuity")
                .unwrap()
                .at("activation")
                .unwrap()
                .string()
                .unwrap(),
            activation
        );
        if let Some(reference) = &reference {
            let oracle = proof(reference, &temporary.0, &fixture, property, frames, None);
            assert_eq!(oracle.status.code(), Some(code), "{oracle:?}");
            assert_eq!(
                &summary(&oracle).at("properties").unwrap().array().unwrap()[0],
                actual
            );
        }
    }
    assert!(
        fs::read(temporary.0.join("fallback.log"))
            .unwrap()
            .is_empty()
    );
}

#[test]
fn product_bmc_reports_feasibility_under_sampled_assumptions() {
    let fixtures = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("../source-manager/fixtures/lower-history-assumptions");
    let temp = TempDir::create();
    let fallback = temp.0.join("fallback.log");
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    for (fixture, property, frames, code, expected) in [
        (
            "direct",
            "p_false",
            "2",
            1,
            "INCONSISTENT_MODEL_OR_ASSUMPTIONS",
        ),
        ("implication", "p_false", "1", 0, "BOUNDED_FAIL"),
        ("hierarchy", "p_link", "2", 1, "BOUNDED_PASS"),
    ] {
        let project = fixtures.join(format!("{fixture}.q3a"));
        let bundle = temp.0.join(format!("{fixture}-bundle"));
        let output = Command::new(native)
            .arg("prove")
            .arg(&project)
            .args([
                "--engine",
                "bmc",
                "--property",
                property,
                "--frames",
                frames,
                "--bundle-dir",
            ])
            .arg(&bundle)
            .env_remove("RUST_ANYTHING_MODE")
            .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
            .output()
            .unwrap();
        assert_eq!(output.status.code(), Some(code), "{output:?}");
        let summary = |output: &Output| {
            q3aformal_json::parse(std::str::from_utf8(&output.stdout).unwrap().trim()).unwrap()
        };
        let native_summary = summary(&output);
        assert_eq!(
            native_summary.at("status").unwrap().string().unwrap(),
            expected
        );
        if let Some(reference) = &reference {
            let oracle = proof(reference, &temp.0, &project, property, frames, None);
            assert_eq!(oracle.status.code(), Some(code), "{oracle:?}");
            let oracle_summary = summary(&oracle);
            assert_eq!(
                native_summary.at("properties").unwrap(),
                oracle_summary.at("properties").unwrap()
            );
        }
        let verified = Command::new(native)
            .arg("--verify-bundle")
            .arg(&bundle)
            .env_remove("RUST_ANYTHING_MODE")
            .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
            .output()
            .unwrap();
        assert!(verified.status.success(), "{verified:?}");
        let stdout = String::from_utf8_lossy(&verified.stdout);
        assert!(
            stdout.contains("Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED"),
            "{stdout}"
        );
        if code == 1 {
            assert!(
                stdout.contains("Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED"),
                "{stdout}"
            );
        } else {
            assert!(
                stdout.contains("Q3A_BUNDLE_TRACE_REPLAY VALIDATED"),
                "{stdout}"
            );
        }
    }
    assert!(fs::read(fallback).unwrap().is_empty());
}

#[test]
fn product_bmc_preserves_sampled_history_activation_and_replays_its_failure() {
    let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("../../q3aformal/prototype/pdr-pipeline.q3a");
    let temporary = TempDir::create();
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    for (frames, status, code, activation) in [
        ("1", "BOUNDED_PASS", 1, "NOT_REACHED"),
        ("5", "BOUNDED_FAIL", 0, "REACHED"),
    ] {
        let output = proof(
            native,
            &temporary.0,
            &fixture,
            "p_bad",
            frames,
            reference.as_ref(),
        );
        assert_eq!(output.status.code(), Some(code), "{output:?}");
        let summary =
            q3aformal_json::parse(std::str::from_utf8(&output.stdout).unwrap().trim()).unwrap();
        assert_eq!(summary.at("status").unwrap().string().unwrap(), status);
        let property = &summary.at("properties").unwrap().array().unwrap()[0];
        let vacuity = property.at("vacuity").unwrap();
        assert_eq!(
            vacuity.at("activation").unwrap().string().unwrap(),
            activation
        );
        if let Some(reference) = &reference {
            let expected = proof(reference, &temporary.0, &fixture, "p_bad", frames, None);
            assert_eq!(expected.status.code(), Some(code), "{expected:?}");
            let expected =
                q3aformal_json::parse(std::str::from_utf8(&expected.stdout).unwrap().trim())
                    .unwrap();
            assert_eq!(
                &expected.at("properties").unwrap().array().unwrap()[0],
                property
            );
        }
        if status == "BOUNDED_FAIL" {
            let verified = Command::new(native)
                .arg("--verify-bundle")
                .arg(summary.at("bundle_dir").unwrap().string().unwrap())
                .env_remove("RUST_ANYTHING_MODE")
                .env(
                    "RUST_ANYTHING_FALLBACK_LOG",
                    temporary.0.join("fallback.log"),
                )
                .output()
                .unwrap();
            assert!(verified.status.success(), "{verified:?}");
            let stdout = String::from_utf8(verified.stdout).unwrap();
            assert!(stdout.contains("candidate_frame=2"), "{stdout}");
            assert!(
                stdout.contains("Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED"),
                "{stdout}"
            );
        }
    }
    assert_eq!(
        fs::read_to_string(temporary.0.join("fallback.log")).unwrap(),
        ""
    );
}

fn replace_artifact(bundle: &Path, artifact: &Path, contents: &[u8]) {
    let previous = q3aformal_sat::sha256_hex(&fs::read(artifact).unwrap()).unwrap();
    let modified = q3aformal_sat::sha256_hex(contents).unwrap();
    let manifest_path = bundle.join("manifest.json");
    let manifest = fs::read_to_string(&manifest_path).unwrap();
    assert_eq!(manifest.matches(&previous).count(), 1);
    let manifest = manifest.replace(&previous, &modified);
    fs::write(artifact, contents).unwrap();
    fs::write(manifest_path, &manifest).unwrap();
    let hash = q3aformal_sat::sha256_hex(manifest.as_bytes()).unwrap();
    fs::write(bundle.join("manifest.sha256"), format!("{hash}\n")).unwrap();
}

#[test]
fn packed_power_matches_reference_and_replays_without_delegation() {
    let temporary = TempDir::create();
    let dir = &temporary.0;
    let rust = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let project = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("../source-manager/fixtures/lower-packed-power/project.q3a");
    for (property, expected) in [
        ("p_zero", "BOUNDED_PASS"),
        ("p_wrap", "BOUNDED_PASS"),
        ("p_square", "BOUNDED_PASS"),
        ("p_false", "BOUNDED_FAIL"),
    ] {
        for program in [Some(rust), reference.as_deref()].into_iter().flatten() {
            let mut command = Command::new(program);
            command
                .arg("--bmc")
                .arg(&project)
                .args([
                    "--property",
                    property,
                    "--frames",
                    if property == "p_false" { "0" } else { "1" },
                ])
                .env_remove("RUST_ANYTHING_MODE")
                .env("RUST_ANYTHING_FALLBACK_LOG", dir.join("fallback.log"))
                .current_dir(dir);
            if let Some(reference) = &reference {
                command.env("Q3AFORMAL_REFERENCE_BINARY", reference);
            }
            let output = command.output().unwrap();
            let stdout = String::from_utf8(output.stdout).unwrap();
            assert!(output.status.success(), "{stdout} {:?}", output.stderr);
            assert!(
                stdout.contains(&format!("Q3A_BMC_STATUS {expected}")),
                "{stdout}"
            );
            if expected == "BOUNDED_FAIL" {
                assert!(stdout.contains("Q3A_BMC_REPLAY VALIDATED"), "{stdout}");
                assert!(
                    stdout.contains("Q3A_BMC_COUNTEREXAMPLE_CANDIDATE frame=0"),
                    "{stdout}"
                );
            }
        }
    }
    assert!(
        fs::read_to_string(dir.join("fallback.log"))
            .unwrap()
            .is_empty()
    );
}

#[test]
fn runtime_packed_shift_bundles_match_reference_outcomes_and_verify_natively() {
    let temporary = TempDir::create();
    let dir = &temporary.0;
    let rust = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("../source-manager/fixtures/lower-packed-runtime-shift");
    let project = fixture.join("project.q3a");
    let journal = dir.join("fallback.log");
    let run = |program: &OsStr, argv: &[&OsStr]| {
        let mut command = Command::new(program);
        command.args(argv).current_dir(dir);
        command.env_remove("RUST_ANYTHING_MODE");
        command.env("RUST_ANYTHING_FALLBACK_LOG", &journal);
        if let Some(reference) = &reference {
            command.env("Q3AFORMAL_REFERENCE_BINARY", reference);
        }
        let output = command.output().unwrap();
        let mut text = String::from_utf8(output.stdout).unwrap();
        text.push_str(&String::from_utf8(output.stderr).unwrap());
        (output.status.code(), text)
    };
    for property in [
        "p_zero",
        "p_left",
        "p_right",
        "p_left_arith",
        "p_right_arith",
        "p_overflow",
        "p_changes",
    ] {
        let fail = property == "p_changes";
        let status = if fail { "BOUNDED_FAIL" } else { "BOUNDED_PASS" };
        for (program, suffix) in [(Some(rust), "rust"), (reference.as_deref(), "cpp")] {
            let Some(program) = program else {
                continue;
            };
            let bundle = dir.join(format!("{property}-{suffix}"));
            let (code, output) = run(
                program,
                &[
                    OsStr::new("--bmc"),
                    project.as_os_str(),
                    OsStr::new("--property"),
                    OsStr::new(property),
                    OsStr::new("--frames"),
                    OsStr::new("3"),
                    OsStr::new("--bundle-dir"),
                    bundle.as_os_str(),
                ],
            );
            assert_eq!(code, Some(0), "{output}");
            assert!(
                output.contains(&format!("Q3A_BMC_STATUS {status}")),
                "{output}"
            );
            if fail {
                assert!(output.contains("Q3A_BMC_REPLAY VALIDATED"), "{output}");
                assert!(
                    output.contains("Q3A_BMC_COUNTEREXAMPLE_CANDIDATE frame=0"),
                    "{output}"
                );
            }
            let (code, output) = run(
                program,
                &[OsStr::new("--verify-bundle"), bundle.as_os_str()],
            );
            assert_eq!(code, Some(0), "{output}");
        }
    }
    assert!(fs::read_to_string(journal).unwrap().is_empty());
}

#[test]
fn transition_cnf_exports_packed_wiring_and_bitwise_state_in_reference_order() {
    let temporary = TempDir::create();
    let root = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let rust = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let log = temporary.0.join("fallback.log");
    let bitwise = temporary.0.join("bitwise.q3a");
    fs::write(
        &bitwise,
        "Q3AFORMAL_PROJECT 2\ntop bitwise\nsource systemverilog \"bitwise.sv\"\noption profile Q3A-P0-R0.10\n",
    )
    .unwrap();
    fs::write(
        temporary.0.join("bitwise.sv"),
        "module bitwise(input logic clk, input logic [3:0] a, b, output logic [3:0] q, y);\n\
         always_ff @(posedge clk) q <= ~(a ^ b);\n\
         assign y = {2'b11, 2'b10} ~^ b;\n\
         p: assert property (@(posedge clk) q == y);\nendmodule\n",
    )
    .unwrap();
    for (fixture, frames, native) in [
        (
            "../source-manager/fixtures/lower-vector-copy/project.q3a",
            "0",
            true,
        ),
        (
            "../source-manager/fixtures/lower-vector-copy/project.q3a",
            "4",
            true,
        ),
        (
            "tests/fixtures/pdr-sampled-input-equality/project.q3a",
            "0",
            true,
        ),
        (
            "tests/fixtures/pdr-sampled-input-equality/project.q3a",
            "4",
            true,
        ),
        (
            "../source-manager/fixtures/lower-static-width-parameters/override.q3a",
            "2",
            true,
        ),
        (
            "../source-manager/fixtures/lower-static-parameter-select/override.q3a",
            "3",
            true,
        ),
        (
            "tests/fixtures/pdr-packed-bitwise-equality/project.q3a",
            "2",
            true,
        ),
        (bitwise.to_str().unwrap(), "3", true),
        (
            "../source-manager/fixtures/lower-packed-power/project.q3a",
            "2",
            false,
        ),
    ] {
        if !native && reference.is_none() {
            continue;
        }
        fs::write(&log, "").unwrap();
        let project = root.join(fixture);
        let run = |program: &OsStr| {
            let mut command = Command::new(program);
            command
                .arg("--transition-cnf")
                .arg(&project)
                .args(["--frames", frames])
                .env_remove("RUST_ANYTHING_MODE")
                .env_remove("Q3A_MEMORY_LIMIT_MIB")
                .env_remove("Q3A_MEMORY_RESERVE_MIB")
                .env("RUST_ANYTHING_FALLBACK_LOG", &log)
                .current_dir(&temporary.0);
            if let Some(reference) = &reference {
                command.env("Q3AFORMAL_REFERENCE_BINARY", reference);
            }
            command.output().unwrap()
        };
        let actual = run(rust);
        assert!(
            actual.status.success(),
            "{}",
            String::from_utf8_lossy(&actual.stderr)
        );
        let stdout = std::str::from_utf8(&actual.stdout).unwrap();
        assert!(stdout.starts_with("c q3a_transition_cnf schema=Q3A-TIR-0.5"));
        assert!(stdout.contains(&format!(" transitions={frames} ")));
        assert!(
            q3aformal_sat::read_dimacs(&actual.stdout)
                .unwrap()
                .variable_count()
                > 0
        );
        assert_eq!(
            fs::read_to_string(&log).unwrap().is_empty(),
            native,
            "{fixture}"
        );
        if let Some(reference) = &reference {
            let expected = run(reference);
            assert_eq!(actual.status, expected.status, "{fixture}");
            assert_eq!(actual.stdout, expected.stdout, "{fixture}");
            assert_eq!(actual.stderr, expected.stderr, "{fixture}");
        }
    }
}

#[test]
fn signed_integer_parameter_assignments_run_bounded_checks_natively() {
    let root = TempDir::create();
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("../source-manager/fixtures/lower-direct-parameter-value");
    for manifest in ["defaults.q3a", "override.q3a"] {
        let log = root.0.join("fallback.log");
        fs::write(&log, "").unwrap();
        let run = |program: &OsStr| {
            let mut command = Command::new(program);
            command
                .arg("--bmc")
                .arg(fixture.join(manifest))
                .args(["--property", "p_nonzero", "--frames", "0"])
                .current_dir(&root.0)
                .env_remove("RUST_ANYTHING_MODE")
                .env_remove("Q3A_MEMORY_LIMIT_MIB")
                .env_remove("Q3A_MEMORY_RESERVE_MIB")
                .env("RUST_ANYTHING_FALLBACK_LOG", &log);
            if let Some(reference) = &reference {
                command.env("Q3AFORMAL_REFERENCE_BINARY", reference);
            }
            let output = command.output().unwrap();
            assert!(output.status.success(), "{manifest}: {:?}", output.stderr);
            assert!(
                String::from_utf8_lossy(&output.stdout).contains("Q3A_BMC_STATUS BOUNDED_PASS")
            );
        };
        run(native);
        assert!(fs::read(&log).unwrap().is_empty(), "{manifest}");
        if let Some(reference) = &reference {
            run(reference);
        }
    }
}

#[test]
fn product_bmc_matches_reference_summary_exit_and_replay() {
    let temporary = TempDir::create();
    let dir = &temporary.0;
    let rust = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let project = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/fixtures/pdr-casez-state-priority/project.q3a");
    let markers = |output: &Output| {
        String::from_utf8_lossy(&output.stderr)
            .lines()
            .filter(|line| {
                !line.starts_with("Q3A_BMC_STATS") && !line.starts_with("Q3A_BUNDLE_CREATED")
            })
            .map(str::to_owned)
            .collect::<Vec<_>>()
    };
    for (property, frames, status, exit) in [
        ("p_safe", "1", "BOUNDED_PASS", 1),
        ("p_initial", "0", "COVERED", 0),
        ("p_reached", "1", "BOUNDED_COVER_MISS", 1),
        ("p_reached", "2", "COVERED", 0),
    ] {
        let output = proof(rust, dir, &project, property, frames, reference.as_ref());
        assert_eq!(
            output.status.code(),
            Some(exit),
            "{}",
            String::from_utf8_lossy(&output.stderr)
        );
        assert!(fs::read(dir.join("fallback.log")).unwrap().is_empty());
        assert!(!dir.join("q3aformal-results").exists());
        let summary =
            q3aformal_json::parse(std::str::from_utf8(&output.stdout).unwrap().trim()).unwrap();
        assert_eq!(summary.at("status").unwrap().string().unwrap(), status);
        assert_eq!(
            summary.at("exit_code").unwrap().number().unwrap(),
            exit as u64
        );
        if status == "COVERED" {
            assert!(
                markers(&output)
                    .iter()
                    .any(|line| line == "Q3A_BMC_REPLAY VALIDATED")
            );
        }
        if let Some(reference) = &reference {
            let expected = proof(reference, dir, &project, property, frames, None);
            assert_eq!(output.status, expected.status);
            let expected_summary =
                q3aformal_json::parse(std::str::from_utf8(&expected.stdout).unwrap().trim())
                    .unwrap();
            assert_eq!(comparable(summary), comparable(expected_summary));
            assert_eq!(markers(&output), markers(&expected));
        }
    }
    let failure = proof(rust, dir, &project, "p_bad", "2", reference.as_ref());
    assert_eq!(
        failure.status.code(),
        Some(0),
        "{}",
        String::from_utf8_lossy(&failure.stderr)
    );
    let document =
        q3aformal_json::parse(std::str::from_utf8(&failure.stdout).unwrap().trim()).unwrap();
    assert_eq!(
        document.at("status").unwrap().string().unwrap(),
        "BOUNDED_FAIL"
    );
    let bundle = PathBuf::from(document.at("bundle_dir").unwrap().string().unwrap());
    assert_eq!(
        bundle.parent(),
        Some(dir.join("q3aformal-results").as_path())
    );
    assert!(
        bundle
            .file_name()
            .unwrap()
            .to_string_lossy()
            .starts_with("witness-")
    );
    let index = bundle.join("properties/p_bad/trace.q3atrace");
    assert!(index.is_file());
    assert!(bundle.join("trace/capture.json").is_file());
    assert!(bundle.join("properties/p_bad/trace.json").is_file());
    assert!(fs::read(dir.join("fallback.log")).unwrap().is_empty());
    assert!(String::from_utf8_lossy(&failure.stderr).contains("Q3A_BUNDLE_CREATED"));

    let verify_native = || {
        Command::new(rust)
            .arg("--verify-bundle")
            .arg(&bundle)
            .env("RUST_ANYTHING_FALLBACK_LOG", dir.join("fallback.log"))
            .env_remove("RUST_ANYTHING_MODE")
            .output()
            .unwrap()
    };
    let verified_native = verify_native();
    let native_output = String::from_utf8_lossy(&verified_native.stdout);
    assert!(
        verified_native.status.success(),
        "{native_output}\n{}",
        String::from_utf8_lossy(&verified_native.stderr)
    );
    assert!(native_output.contains("Q3A_BUNDLE_WAVEFORM_CAPTURE VERIFIED"));
    assert!(native_output.contains("Q3A_BUNDLE_INDEXED_TRACE VERIFIED"));
    assert!(native_output.contains("Q3A_BUNDLE_BMC_WITNESS_QUERY REGENERATED_MATCHED"));
    assert!(fs::read(dir.join("fallback.log")).unwrap().is_empty());

    if let Some(reference) = &reference {
        let expected = proof(reference, dir, &project, "p_bad", "2", None);
        assert_eq!(failure.status, expected.status);
        let expected_document =
            q3aformal_json::parse(std::str::from_utf8(&expected.stdout).unwrap().trim()).unwrap();
        let expected_bundle = PathBuf::from(
            expected_document
                .at("bundle_dir")
                .unwrap()
                .string()
                .unwrap(),
        );
        assert_eq!(comparable(document), comparable(expected_document));
        assert_eq!(markers(&failure), markers(&expected));
        assert_eq!(
            fs::read(&index).unwrap(),
            fs::read(expected_bundle.join("properties/p_bad/trace.q3atrace")).unwrap(),
        );
        assert_eq!(
            fs::read(bundle.join("trace/capture.json")).unwrap(),
            fs::read(expected_bundle.join("trace/capture.json")).unwrap(),
        );
        let verify = || {
            Command::new(reference)
                .arg("--verify-bundle")
                .arg(&bundle)
                .output()
                .unwrap()
        };
        let verified = verify();
        let verification = String::from_utf8_lossy(&verified.stdout);
        assert!(
            verified.status.success(),
            "{verification}\n{}",
            String::from_utf8_lossy(&verified.stderr)
        );
        assert!(verification.contains("Q3A_BUNDLE_WAVEFORM_CAPTURE VERIFIED"));
        assert!(verification.contains("Q3A_BUNDLE_INDEXED_TRACE VERIFIED"));
        assert!(
            verification.contains("Q3A_BUNDLE_TRACE_REPLAY VALIDATED frames=3 candidate_frame=2")
        );
        // Recomputed digests must not hide a mismatched clock in the index.
        let original_index = fs::read(&index).unwrap();
        let mut binary = original_index.clone();
        let footer = binary.len() - 16;
        let block = u64::from_le_bytes(binary[footer..footer + 8].try_into().unwrap()) as usize;
        binary[block + 4] ^= 1;
        replace_artifact(&bundle, &index, &binary);
        for rejected in [verify(), verify_native()] {
            assert!(!rejected.status.success());
            assert!(
                String::from_utf8_lossy(&rejected.stderr)
                    .contains("indexed witness differs from replay-validated JSON values")
            );
        }
        replace_artifact(&bundle, &index, &original_index);

        let capture_path = bundle.join("trace/capture.json");
        let original_capture = fs::read_to_string(&capture_path).unwrap();
        let divergent = original_capture.replace(r#""width":2"#, r#""width":1"#);
        assert_ne!(original_capture, divergent);
        replace_artifact(&bundle, &capture_path, divergent.as_bytes());
        for rejected in [verify(), verify_native()] {
            assert!(!rejected.status.success());
            assert!(
                String::from_utf8_lossy(&rejected.stderr)
                    .contains("waveform capture differs from the model signal selection")
            );
        }
        assert!(fs::read(dir.join("fallback.log")).unwrap().is_empty());
        replace_artifact(&bundle, &capture_path, original_capture.as_bytes());
        assert!(verify_native().status.success());
        let manifest_path = bundle.join("manifest.json");
        let original_manifest = fs::read_to_string(&manifest_path).unwrap();
        let wrong_role = original_manifest.replace("\"waveform_capture\"", "\"metadata\"");
        assert_ne!(original_manifest, wrong_role);
        fs::write(&manifest_path, &wrong_role).unwrap();
        let digest = q3aformal_sat::sha256_hex(wrong_role.as_bytes()).unwrap();
        fs::write(bundle.join("manifest.sha256"), format!("{digest}\n")).unwrap();
        let failure = verify_native();
        assert!(!failure.status.success());
        assert!(
            String::from_utf8_lossy(&failure.stderr)
                .contains("BMC waveform capture artifact identity is invalid")
        );
        assert!(fs::read(dir.join("fallback.log")).unwrap().is_empty());

        let temporal = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../../q3aformal/prototype/pdr-pipeline.q3a");
        let actual = proof(rust, dir, &temporal, "p_temporal", "0", Some(reference));
        let expected = proof(reference, dir, &temporal, "p_temporal", "0", None);
        assert_eq!(actual.status, expected.status);
        assert_eq!(markers(&actual), markers(&expected));
        let result = |output: &Output| {
            q3aformal_json::parse(std::str::from_utf8(&output.stdout).unwrap().trim()).unwrap()
        };
        assert_eq!(
            result(&actual).at("properties").unwrap(),
            result(&expected).at("properties").unwrap()
        );
        assert!(fs::read(dir.join("fallback.log")).unwrap().is_empty());
    }
}
