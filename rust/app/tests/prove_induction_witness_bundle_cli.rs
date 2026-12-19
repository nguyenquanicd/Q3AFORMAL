use q3aformal_bundle::{serialize_manifest, verify_integrity};
use q3aformal_json::{JsonValue, parse};
use q3aformal_sat::sha256_hex;
use std::ffi::OsStr;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, Output};

#[test]
fn induction_witness_bundles_verify_each_sat_phase_and_reject_forged_attempts() {
    let root = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let pipeline = root.join("../../q3aformal/prototype/pdr-pipeline.q3a");
    let nested = root.join("../source-manager/fixtures/lower-history-hierarchy-nested/deep.q3a");
    let temp = tempfile::tempdir().unwrap();
    let journal = temp.path().join("fallback.log");
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    for (manifest, property, depth, status, phases) in [
        (&pipeline, "p_bad", 3, "FAIL", [Some(2), None]),
        (&pipeline, "p_safe", 1, "NOT_1_INDUCTIVE", [None, Some(1)]),
        (&nested, "first.inner.p_two", 3, "FAIL", [Some(2), Some(3)]),
    ] {
        let create = |binary: &OsStr, tag: &str| {
            let bundle = temp.path().join(format!("{tag}-{property}"));
            let prefix = temp
                .path()
                .join(format!("{tag}-{}-export", property.replace('.', "_")));
            let mut command = Command::new(binary);
            command
                .current_dir(temp.path())
                .arg("prove")
                .arg(manifest)
                .args(["--engine", "induction", "--property", property, "--k"])
                .arg(depth.to_string())
                .arg("--output-prefix")
                .arg(&prefix)
                .arg("--bundle-dir")
                .arg(&bundle)
                .env_remove("RUST_ANYTHING_MODE")
                .env("RUST_ANYTHING_FALLBACK_LOG", &journal);
            if property.contains('.') {
                command.args(["--trace-all", "--trace-signal", "clk"]);
            }
            let result = command.output().unwrap();
            let code = i32::from(status.starts_with("NOT_"));
            assert_eq!(result.status.code(), Some(code), "{result:?}");
            let report = parse(std::str::from_utf8(&result.stdout).unwrap().trim()).unwrap();
            assert_eq!(text(&report, "status"), status);
            assert_eq!(
                report.at("exit_code").unwrap().number().unwrap(),
                code as u64
            );
            let property_result = report.at("properties").unwrap().array().unwrap()[0].clone();
            let hash = inspect_bundle(&bundle, &prefix, property, depth, status, phases);
            (bundle, property_result, hash)
        };
        let (bundle, result, hash) = create(native, "native");
        for strict in [false, true] {
            verify(native, &bundle, &journal, strict, status, phases);
        }
        if let Some(reference) = &reference {
            let (bundle, expected, expected_hash) = create(reference, "cpp");
            verify(reference, &bundle, &journal, true, status, phases);
            assert_eq!(result, expected);
            assert_eq!(hash, expected_hash);
        }
        if property == "p_bad" {
            forge_claimed_frame(&bundle, property);
            let result = verify_command(native, &bundle, &journal, true);
            assert!(!result.status.success(), "{result:?}");
            let diagnostic = String::from_utf8_lossy(&result.stderr);
            assert!(
                diagnostic.to_lowercase().contains("witness")
                    || diagnostic.to_lowercase().contains("replay"),
                "{result:?}",
            );
        }
    }
    assert!(fs::read_to_string(journal).unwrap().is_empty());
}

fn inspect_bundle(
    bundle: &Path,
    prefix: &Path,
    property: &str,
    depth: u64,
    status: &str,
    phases: [Option<u64>; 2],
) -> String {
    let verified = verify_integrity(bundle).unwrap();
    let manifest = verified.manifest();
    let summary = parse(&fs::read_to_string(bundle.join("summary.json")).unwrap()).unwrap();
    assert_eq!(text(&summary, "status"), status);
    assert_eq!(text(&summary, "property"), property);
    let hash = text(manifest.at("model").unwrap(), "sha256");
    let artifacts = manifest.at("artifacts").unwrap().array().unwrap();
    let require_artifact = |path: &str, role: &str| {
        assert!(bundle.join(path).is_file(), "{path}");
        assert!(
            artifacts
                .iter()
                .any(|item| text(item, "path") == path && text(item, "role") == role),
            "{path} {role}"
        );
    };
    let queries = manifest.at("queries").unwrap().array().unwrap();
    assert_eq!(queries.len(), 2);
    for ((query, phase), witness) in queries.iter().zip(["base", "step"]).zip(phases) {
        let kind = if depth == 1 {
            format!("induction-{phase}")
        } else {
            format!("induction-k{depth}-{phase}")
        };
        let cnf = format!("queries/{property}.{phase}.cnf");
        assert_eq!(text(query, "id"), phase);
        assert_eq!(text(query, "kind"), kind);
        assert_eq!(text(query, "cnf_path"), cnf);
        assert_eq!(text(query, "algorithm"), "k-induction");
        assert_eq!(query.at("bound").unwrap().number().unwrap(), depth);
        let query_hash = sha256_hex(&fs::read(bundle.join(cnf)).unwrap()).unwrap();
        assert_eq!(text(query, "cnf_sha256"), query_hash);
        assert!(prefix.with_extension(format!("{phase}.cnf")).is_file());
        let phase_dir = format!("properties/{property}/{phase}");
        if let Some(start) = witness {
            assert_eq!(text(query, "status"), "SAT_REPLAY_VALIDATED");
            let path = format!("{phase_dir}.witness.txt");
            require_artifact(&path, "replay_validated_witness");
            require_artifact(
                &format!("{phase_dir}.trace.q3atrace"),
                "indexed_induction_witness",
            );
            let witness = fs::read_to_string(bundle.join(path)).unwrap();
            for marker in [
                format!("obligation {phase}"),
                format!("depth {depth}"),
                format!("query_sha256 {query_hash}"),
                format!("model_sha256 {hash}"),
                format!("property {property} frame={start} value=FALSE"),
                format!("replay VALIDATED frame={start}"),
            ] {
                assert!(witness.lines().any(|line| line == marker), "{marker}");
            }
            assert_eq!(
                witness
                    .lines()
                    .filter(|line| line.starts_with("frame "))
                    .count() as u64,
                depth + u64::from(phase == "step"),
            );
            assert!(
                prefix
                    .with_extension(format!("{phase}.witness.txt"))
                    .is_file()
            );
        } else {
            assert_eq!(text(query, "status"), "UNSAT_CHECKED");
            require_artifact(&format!("{phase_dir}.q3adrat"), "checked_drat_proof");
            assert!(prefix.with_extension(format!("{phase}.q3adrat")).is_file());
        }
    }
    require_artifact("trace/capture.json", "waveform_capture");
    let capture = parse(&fs::read_to_string(bundle.join("trace/capture.json")).unwrap()).unwrap();
    assert_eq!(text(&capture, "schema"), "Q3A-WAVEFORM-CAPTURE-1");
    assert_eq!(text(&capture, "property"), property);
    let capture_all = property.contains('.');
    assert_eq!(capture.at("all").unwrap().boolean().unwrap(), capture_all);
    let requested = capture.at("requested").unwrap().array().unwrap();
    if capture_all {
        assert_eq!(requested, &[JsonValue::String("clk".into())]);
    } else {
        assert!(requested.is_empty());
    }
    assert!(!capture.at("signals").unwrap().array().unwrap().is_empty());
    hash.to_owned()
}

fn text<'a>(record: &'a JsonValue, field: &str) -> &'a str {
    record.at(field).unwrap().string().unwrap()
}

fn verify_command(binary: &OsStr, bundle: &Path, journal: &Path, strict: bool) -> Output {
    let mut command = Command::new(binary);
    command
        .arg("--verify-bundle")
        .arg(bundle)
        .env_remove("RUST_ANYTHING_MODE")
        .env("RUST_ANYTHING_FALLBACK_LOG", journal);
    if strict {
        command.arg("--require-source-model");
    }
    command.output().unwrap()
}

fn verify(
    binary: &OsStr,
    bundle: &Path,
    journal: &Path,
    strict: bool,
    status: &str,
    phases: [Option<u64>; 2],
) {
    let output = verify_command(binary, bundle, journal, strict);
    assert!(output.status.success(), "{output:?}");
    let stdout = String::from_utf8(output.stdout).unwrap();
    let marker = |expected: &str| {
        assert!(
            stdout.lines().any(|line| line == expected),
            "{expected}\n{stdout}"
        )
    };
    marker("Q3A_BUNDLE_STATUS REVALIDATED");
    marker("Q3A_BUNDLE_WAVEFORM_CAPTURE VERIFIED");
    marker(&format!("Q3A_BUNDLE_RESULT_STATUS {status}"));
    if strict {
        marker("Q3A_BUNDLE_SOURCE_MODEL VERIFIED");
    }
    for (phase, witness) in ["base", "step"].into_iter().zip(phases) {
        if witness.is_some() {
            marker(&format!(
                "Q3A_BUNDLE_INDUCTION_INDEXED_TRACE VERIFIED id={phase}"
            ));
            marker(&format!(
                "Q3A_BUNDLE_INDUCTION_WITNESS_QUERY VERIFIED id={phase}"
            ));
            marker(&format!("Q3A_BUNDLE_INDUCTION_REPLAY VALIDATED id={phase}"));
        } else {
            assert!(
                stdout.lines().any(|line| line.starts_with(&format!(
                    "Q3A_BUNDLE_PROOF_CHECK ACCEPTED id={phase} records="
                ))),
                "{stdout}"
            );
        }
    }
}

fn forge_claimed_frame(bundle: &Path, property: &str) {
    let path = format!("properties/{property}/base.witness.txt");
    let witness = fs::read_to_string(bundle.join(&path)).unwrap();
    let forged = witness
        .replace(
            &format!("property {property} frame=2 value=FALSE"),
            &format!("property {property} frame=1 value=FALSE"),
        )
        .replace("replay VALIDATED frame=2", "replay VALIDATED frame=1");
    assert_ne!(witness, forged);
    fs::write(bundle.join(&path), &forged).unwrap();
    let manifest_path = bundle.join("manifest.json");
    let mut manifest = parse(&fs::read_to_string(&manifest_path).unwrap()).unwrap();
    let JsonValue::Object(fields) = &mut manifest else {
        unreachable!()
    };
    let JsonValue::Array(entries) = fields.get_mut("artifacts").unwrap() else {
        unreachable!()
    };
    let artifact = entries
        .iter_mut()
        .find(|entry| text(entry, "path") == path)
        .unwrap();
    let JsonValue::Object(artifact) = artifact else {
        unreachable!()
    };
    artifact.insert(
        "sha256".into(),
        JsonValue::String(sha256_hex(forged.as_bytes()).unwrap()),
    );
    artifact.insert(
        "size_bytes".into(),
        JsonValue::Unsigned(forged.len() as u64),
    );
    let manifest = serialize_manifest(&manifest).unwrap();
    fs::write(manifest_path, &manifest).unwrap();
    fs::write(
        bundle.join("manifest.sha256"),
        sha256_hex(manifest.as_bytes()).unwrap(),
    )
    .unwrap();
    verify_integrity(bundle).expect("forged witness must reach phase verification");
}
