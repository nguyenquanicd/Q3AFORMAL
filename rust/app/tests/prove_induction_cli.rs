use std::ffi::OsStr;
use std::fs;
use std::path::PathBuf;
use std::process::Command;
use std::time::{SystemTime, UNIX_EPOCH};

struct Scratch(PathBuf);

impl Drop for Scratch {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

#[test]
fn induction_defaults_and_auto_order_match_reference_proof() {
    let id = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let scratch = Scratch(
        std::env::temp_dir().join(format!("q3a-product-induction-{}-{id}", std::process::id())),
    );
    fs::create_dir(&scratch.0).unwrap();
    let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/fixtures/pdr-driven-signal/project.q3a");
    let fallback = scratch.0.join("fallback.log");
    let rust = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let invoke = |program: &OsStr, engine: &str, prefix: &str, append_k: bool| {
        let destination = scratch.0.join(prefix);
        let mut command = Command::new(program);
        command
            .args(["prove"])
            .arg(&manifest)
            .args([
                "--engine",
                engine,
                "--property",
                "p_safe",
                "--output-prefix",
            ])
            .arg(destination)
            .env("RUST_ANYTHING_FALLBACK_LOG", &fallback);
        if append_k {
            command.args(["--k", "2"]);
        }
        command.output().unwrap()
    };
    let verify = |program: &OsStr, engine, prefix, append_k| {
        let output = invoke(program, engine, prefix, append_k);
        let text = String::from_utf8(output.stdout).unwrap();
        let diagnostics = String::from_utf8_lossy(&output.stderr);
        assert!(output.status.success(), "{text}\n{diagnostics}");
        let record =
            q3aformal_json::parse(text.lines().find(|line| line.starts_with('{')).unwrap())
                .unwrap();
        assert_eq!(record.at("status").unwrap().string().unwrap(), "PROVEN");
        assert_eq!(
            record
                .at("run_configuration")
                .unwrap()
                .at("induction_depth")
                .unwrap()
                .number()
                .unwrap(),
            if append_k { 2 } else { 1 }
        );
        if engine == "auto" {
            let selection = record.at("engine_selection").unwrap();
            assert_eq!(
                selection.at("selected").unwrap().string().unwrap(),
                "induction"
            );
            assert_eq!(
                selection.at("reason").unwrap().string().unwrap(),
                "induction_requested"
            );
        }
        let obligations = format!("{text}\n{diagnostics}");
        for obligation in ["base", "step"] {
            assert!(
                obligations.contains(&format!("Q3A_INDUCTION_OBLIGATION {obligation} UNSAT")),
                "{obligations}"
            );
            assert!(
                obligations.contains(&format!("Q3A_INDUCTION_OBLIGATION {obligation} CHECKED")),
                "{obligations}"
            );
            for suffix in ["cnf", "q3adrat"] {
                assert!(
                    scratch
                        .0
                        .join(format!("{prefix}.{obligation}.{suffix}"))
                        .is_file()
                );
            }
        }
    };
    verify(rust, "induction", "rust-default", false);
    verify(rust, "auto", "rust-auto", true);
    assert_eq!(fs::read_to_string(&fallback).unwrap(), "");
    if let Some(reference) = reference {
        verify(&reference, "induction", "cpp-default", false);
        verify(&reference, "auto", "cpp-auto", true);
        let rejected = invoke(rust, "induction", "invalid-order", true);
        assert_eq!(rejected.status.code(), Some(2));
        assert!(String::from_utf8_lossy(&rejected.stderr).contains("unknown or duplicate option"));
        assert!(!fs::read_to_string(&fallback).unwrap().is_empty());
        assert!(!scratch.0.join("invalid-order.base.cnf").exists());
    }
}

#[test]
fn sampled_history_induction_matches_reference_obligations_and_vacuity() {
    let scratch = tempfile::tempdir().unwrap();
    let root = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let pipeline = root.join("../../q3aformal/prototype/pdr-pipeline.q3a");
    let nested = root.join("../source-manager/fixtures/lower-history-hierarchy-nested/deep.q3a");
    let fallback = scratch.path().join("fallback.log");
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    for (manifest, property, depth, code, status, activation, base, step) in [
        (
            &pipeline,
            "p_safe",
            1,
            1,
            "NOT_1_INDUCTIVE",
            "NOT_REACHED",
            None,
            Some(1),
        ),
        (&pipeline, "p_safe", 2, 0, "PROVEN", "REACHED", None, None),
        (&pipeline, "p_bad", 3, 0, "FAIL", "REACHED", Some(2), None),
        (
            &nested,
            "first.inner.p_two",
            1,
            1,
            "NOT_1_INDUCTIVE",
            "NOT_REACHED",
            None,
            Some(1),
        ),
        (
            &nested,
            "first.inner.p_two",
            3,
            0,
            "FAIL",
            "REACHED",
            Some(2),
            Some(3),
        ),
        (
            &nested,
            "p_top",
            2,
            1,
            "NOT_2_INDUCTIVE",
            "REACHED",
            None,
            Some(2),
        ),
    ] {
        let verify = |program: &OsStr, engine: &str| {
            let prefix = scratch.path().join(format!("{engine}-{property}-{depth}"));
            let output = Command::new(program)
                .current_dir(scratch.path())
                .arg("prove")
                .arg(manifest)
                .args(["--engine", "induction", "--property", property, "--k"])
                .arg(depth.to_string())
                .arg("--output-prefix")
                .arg(&prefix)
                .env_remove("RUST_ANYTHING_MODE")
                .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
                .output()
                .unwrap();
            let stdout = String::from_utf8(output.stdout).unwrap();
            let diagnostic = String::from_utf8_lossy(&output.stderr);
            assert_eq!(output.status.code(), Some(code), "{stdout}\n{diagnostic}");
            let record = q3aformal_json::parse(stdout.trim()).unwrap();
            assert_eq!(record.at("status").unwrap().string().unwrap(), status);
            assert_eq!(
                record.at("exit_code").unwrap().number().unwrap(),
                code as u64
            );
            let properties = record.at("properties").unwrap().array().unwrap();
            let [result] = properties else {
                panic!("one selected property expected")
            };
            let vacuity = result.at("vacuity").unwrap();
            assert_eq!(
                vacuity.at("activation").unwrap().string().unwrap(),
                activation
            );
            assert_eq!(
                vacuity.at("status").unwrap().string().unwrap(),
                if activation == "REACHED" {
                    "NOT_DETECTED_WITHIN_SCOPE"
                } else {
                    "INCOMPLETE"
                }
            );
            let feasibility = result.at("environment_feasibility").unwrap();
            assert_eq!(feasibility.at("status").unwrap().string().unwrap(), "SAT");
            assert_eq!(feasibility.at("bound").unwrap().number().unwrap(), depth);
            let log = format!("{stdout}\n{diagnostic}");
            let model_hash = log
                .lines()
                .find_map(|line| line.strip_prefix("Q3A_INDUCTION_MODEL_SHA256 "))
                .unwrap();
            for (obligation, frame) in [("base", base), ("step", step)] {
                let artifact = |suffix| {
                    scratch
                        .path()
                        .join(format!("{engine}-{property}-{depth}.{obligation}.{suffix}"))
                };
                let cnf = artifact("cnf");
                if let Some(frame) = frame {
                    assert!(
                        log.contains(&format!("Q3A_INDUCTION_OBLIGATION {obligation} SAT")),
                        "{log}"
                    );
                    assert!(
                        log.contains(&format!(
                            "Q3A_INDUCTION_REPLAY {obligation} VALIDATED frame={frame}"
                        )),
                        "{log}"
                    );
                    let witness = fs::read_to_string(artifact("witness.txt")).unwrap();
                    assert!(witness.lines().any(
                        |line| line == format!("property {property} frame={frame} value=FALSE")
                    ));
                    let query_hash = q3aformal_sat::sha256_hex(&fs::read(cnf).unwrap()).unwrap();
                    assert!(
                        witness
                            .lines()
                            .any(|line| line == format!("query_sha256 {query_hash}"))
                    );
                } else {
                    assert!(
                        log.contains(&format!("Q3A_INDUCTION_OBLIGATION {obligation} UNSAT")),
                        "{log}"
                    );
                    assert!(
                        log.contains(&format!("Q3A_INDUCTION_OBLIGATION {obligation} CHECKED")),
                        "{log}"
                    );
                    let proof = artifact("q3adrat");
                    let text = fs::read_to_string(&proof).unwrap();
                    let query_kind = text
                        .lines()
                        .find_map(|line| line.strip_prefix("query_kind "))
                        .unwrap();
                    let checked = Command::new(env!("CARGO_BIN_EXE_q3aformal-proofcheck"))
                        .arg("--check-drat")
                        .arg(cnf)
                        .arg(proof)
                        .args(["--model-sha256", model_hash, "--query-kind", query_kind])
                        .output()
                        .unwrap();
                    assert!(
                        checked.status.success(),
                        "{property} {engine} {obligation}: {checked:?}"
                    );
                }
            }
            (model_hash.to_owned(), result.clone())
        };
        let actual = verify(native, "rust");
        if let Some(reference) = &reference {
            assert_eq!(actual, verify(reference, "cpp"), "{property} k={depth}");
        }
    }
    assert!(fs::read_to_string(&fallback).unwrap().is_empty());

    let delayed = root.join("../source-manager/fixtures/lower-history-implication/project.q3a");
    let run_delayed = |program: &OsStr, prefix: &str| {
        Command::new(program)
            .current_dir(scratch.path())
            .arg("prove")
            .arg(&delayed)
            .args([
                "--engine",
                "induction",
                "--property",
                "p_delayed",
                "--k",
                "2",
            ])
            .arg("--output-prefix")
            .arg(scratch.path().join(prefix))
            .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
            .output()
            .unwrap()
    };
    let output = run_delayed(native, "delayed");
    assert!(!fs::read_to_string(&fallback).unwrap().is_empty());
    if let Some(reference) = &reference {
        let expected = run_delayed(reference, "delayed-reference");
        assert_eq!(output.status.code(), expected.status.code());
        let result = |bytes: &[u8]| {
            q3aformal_json::parse(std::str::from_utf8(bytes).unwrap().trim())
                .unwrap()
                .at("properties")
                .unwrap()
                .clone()
        };
        assert_eq!(result(&output.stdout), result(&expected.stdout));
    }
}
