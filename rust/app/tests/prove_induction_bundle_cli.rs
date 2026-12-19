use q3aformal_bundle::{serialize_manifest, verify_integrity};
use q3aformal_json::{JsonValue, parse};
use q3aformal_sat::sha256_hex;
use std::ffi::OsStr;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, Output};

#[test]
fn induction_proof_bundle_regenerates_both_queries_from_source() {
    let root = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let temp = tempfile::tempdir().unwrap();
    let fallback = temp.path().join("fallback.log");
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    for (project, property) in [
        (
            root.join("../../q3aformal/prototype/pdr-pipeline.q3a"),
            "p_safe",
        ),
        (
            root.join("../source-manager/fixtures/lower-history-assumptions/hierarchy.q3a"),
            "p_link",
        ),
    ] {
        let create = |binary: &OsStr, tag: &str| {
            let bundle = temp.path().join(format!("{property}-{tag}"));
            let prefix = temp.path().join(format!("export-{property}-{tag}"));
            let output = Command::new(binary)
                .current_dir(temp.path())
                .arg("prove")
                .arg(&project)
                .args([
                    "--engine",
                    "induction",
                    "--property",
                    property,
                    "--k",
                    "2",
                    "--output-prefix",
                ])
                .arg(&prefix)
                .arg("--bundle-dir")
                .arg(&bundle)
                .env_remove("RUST_ANYTHING_MODE")
                .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
                .output()
                .unwrap();
            assert!(output.status.success(), "{output:?}");
            let report = parse(std::str::from_utf8(&output.stdout).unwrap().trim()).unwrap();
            assert_eq!(string(&report, "status"), "PROVEN");
            assert_eq!(report.at("exit_code").unwrap().number().unwrap(), 0);
            let result = report.at("properties").unwrap().array().unwrap()[0].clone();
            let hash = inspect_bundle(&bundle, &prefix, property);
            (bundle, result, hash)
        };
        let (bundle, result, hash) = create(native, "native");
        verify(native, &bundle, &fallback, false);
        verify(native, &bundle, &fallback, true);
        if let Some(reference) = &reference {
            let (bundle, expected, model_hash) = create(reference, "cpp");
            verify(reference, &bundle, &fallback, true);
            assert_eq!(result, expected);
            assert_eq!(hash, model_hash);
        }
        corrupt_query_and_repair_hashes(&bundle, property, &hash);
        let output = verify_command(native, &bundle, &fallback, true);
        assert!(!output.status.success(), "{output:?}");
        let stderr = String::from_utf8_lossy(&output.stderr);
        assert!(
            stderr.contains("regenerated") && stderr.contains("CNF"),
            "{output:?}"
        );
    }
    assert_eq!(fs::read_to_string(fallback).unwrap(), "");
}

fn inspect_bundle(bundle: &Path, prefix: &Path, property: &str) -> String {
    let verified = verify_integrity(bundle).unwrap();
    let manifest = verified.manifest();
    for path in [
        "summary.json".into(),
        format!("properties/{property}/property.json"),
    ] {
        let report = parse(&fs::read_to_string(bundle.join(&path)).unwrap()).unwrap();
        assert_eq!(string(&report, "status"), "PROVEN");
        assert_eq!(string(&report, "algorithm"), "k-induction");
        assert_eq!(string(&report, "property"), property);
        if path != "summary.json" {
            let signals = report
                .at("signals")
                .unwrap()
                .at("model")
                .unwrap()
                .array()
                .unwrap();
            assert!(
                signals
                    .iter()
                    .any(|name| name.string().unwrap() == "__q3a_history_valid_stage_1")
            );
        }
    }
    let hash = string(manifest.at("model").unwrap(), "sha256");
    let queries = manifest.at("queries").unwrap().array().unwrap();
    assert_eq!(queries.len(), 2);
    for (query, phase) in queries.iter().zip(["base", "step"]) {
        let kind = format!("induction-k2-{phase}");
        let path = format!("queries/{property}.{phase}.cnf");
        assert_eq!(string(query, "id"), phase);
        assert_eq!(string(query, "kind"), kind);
        assert_eq!(string(query, "status"), "UNSAT_CHECKED");
        assert_eq!(string(query, "cnf_path"), path);
        assert_eq!(query.at("bound").unwrap().number().unwrap(), 2);
        assert_eq!(
            string(query, "cnf_sha256"),
            sha256_hex(&fs::read(bundle.join(path)).unwrap()).unwrap()
        );
        check_proof(bundle, property, phase, hash);
        for suffix in ["cnf", "q3adrat"] {
            assert!(prefix.with_extension(format!("{phase}.{suffix}")).is_file());
        }
    }
    hash.to_owned()
}

fn string<'a>(record: &'a JsonValue, field: &str) -> &'a str {
    record.at(field).unwrap().string().unwrap()
}

fn verify_command(binary: &OsStr, bundle: &Path, fallback: &Path, strict: bool) -> Output {
    let mut command = Command::new(binary);
    command
        .arg("--verify-bundle")
        .arg(bundle)
        .env_remove("RUST_ANYTHING_MODE")
        .env("RUST_ANYTHING_FALLBACK_LOG", fallback);
    if strict {
        command.arg("--require-source-model");
    }
    command.output().unwrap()
}

fn verify(binary: &OsStr, bundle: &Path, fallback: &Path, strict: bool) {
    let output = verify_command(binary, bundle, fallback, strict);
    assert!(output.status.success(), "{output:?}");
    let text = String::from_utf8(output.stdout).unwrap();
    assert!(text.contains("Q3A_BUNDLE_RESULT_STATUS PROVEN"), "{text}");
    assert!(
        text.contains("Q3A_BUNDLE_REVALIDATION ACCEPTED proof_artifacts=2"),
        "{text}"
    );
    assert!(text.contains("Q3A_BUNDLE_STATUS REVALIDATED"), "{text}");
    if strict {
        assert!(text.contains("Q3A_BUNDLE_SOURCE_MODEL VERIFIED"), "{text}");
    }
}

fn check_proof(bundle: &Path, property: &str, phase: &str, model_hash: &str) {
    let output = Command::new(env!("CARGO_BIN_EXE_q3aformal-proofcheck"))
        .arg("--check-drat")
        .arg(bundle.join(format!("queries/{property}.{phase}.cnf")))
        .arg(bundle.join(format!("properties/{property}/{phase}.q3adrat")))
        .args([
            "--model-sha256",
            model_hash,
            "--query-kind",
            &format!("induction-k2-{phase}"),
        ])
        .output()
        .unwrap();
    assert!(output.status.success(), "{output:?}");
}

fn corrupt_query_and_repair_hashes(bundle: &Path, property: &str, model_hash: &str) {
    let cnf = format!("queries/{property}.base.cnf");
    let original = fs::read(bundle.join(&cnf)).unwrap();
    let old_hash = sha256_hex(&original).unwrap();
    // Preserve the formula and proof while testing exact query regeneration.
    let mut changed = b"c modified after proof generation\n".to_vec();
    changed.extend_from_slice(&original);
    let new_hash = sha256_hex(&changed).unwrap();
    fs::write(bundle.join(&cnf), &changed).unwrap();

    let manifest_path = bundle.join("manifest.json");
    let manifest = fs::read_to_string(&manifest_path).unwrap();
    let mut manifest = parse(&manifest.replace(&old_hash, &new_hash)).unwrap();
    update_artifact(&mut manifest, &cnf, &changed);
    for relative in [
        "summary.json".to_owned(),
        format!("properties/{property}/property.json"),
        format!("properties/{property}/base.q3adrat"),
    ] {
        let path = bundle.join(&relative);
        let original = fs::read_to_string(&path).unwrap();
        let changed = original.replace(&old_hash, &new_hash);
        assert_ne!(original, changed, "{relative}");
        fs::write(path, &changed).unwrap();
        update_artifact(&mut manifest, &relative, changed.as_bytes());
    }
    let manifest = serialize_manifest(&manifest).unwrap();
    fs::write(manifest_path, &manifest).unwrap();
    fs::write(
        bundle.join("manifest.sha256"),
        sha256_hex(manifest.as_bytes()).unwrap(),
    )
    .unwrap();
    verify_integrity(bundle).expect("corruption must reach semantic verification");
    check_proof(bundle, property, "base", model_hash);
}

fn update_artifact(manifest: &mut JsonValue, path: &str, bytes: &[u8]) {
    let JsonValue::Object(fields) = manifest else {
        unreachable!()
    };
    let JsonValue::Array(artifacts) = fields.get_mut("artifacts").unwrap() else {
        unreachable!()
    };
    let entry = artifacts
        .iter_mut()
        .find(|entry| string(entry, "path") == path)
        .unwrap();
    let JsonValue::Object(fields) = entry else {
        unreachable!()
    };
    fields.insert(
        "sha256".into(),
        JsonValue::String(sha256_hex(bytes).unwrap()),
    );
    fields.insert("size_bytes".into(), JsonValue::Unsigned(bytes.len() as u64));
}
