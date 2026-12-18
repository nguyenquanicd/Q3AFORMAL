use std::fs;
use std::process::Command;
use std::time::{SystemTime, UNIX_EPOCH};

#[test]
fn embedded_product_version_matches_reference_bytes_without_fallback() {
    let Some(reference) = option_env!("Q3AFORMAL_BUILD_REFERENCE_BINARY") else {
        // Plain Cargo and cross builds retain the runtime reference route.
        return;
    };
    let nonce = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let journal = std::env::temp_dir().join(format!(
        "q3a-version-fallback-{}-{nonce}.log",
        std::process::id()
    ));
    let rust = env!("CARGO_BIN_EXE_q3aformal-sourcecheck");
    let reference_output = Command::new(reference).arg("--version").output().unwrap();
    assert!(reference_output.status.success());
    let command = |arguments: &[&str], override_reference: bool| {
        let mut command = Command::new(rust);
        command
            .args(arguments)
            .env_remove("RUST_ANYTHING_MODE")
            .env("RUST_ANYTHING_FALLBACK_LOG", &journal);
        if override_reference {
            command.env("Q3AFORMAL_REFERENCE_BINARY", reference);
        } else {
            command.env_remove("Q3AFORMAL_REFERENCE_BINARY");
        }
        command.output().unwrap()
    };
    let native_output = command(&["--version"], false);
    assert_eq!(native_output.status.code(), reference_output.status.code());
    assert_eq!(native_output.stdout, reference_output.stdout);
    assert_eq!(native_output.stderr, reference_output.stderr);
    assert!(fs::read(&journal).unwrap().is_empty());

    let override_output = command(&["--version"], true);
    assert_eq!(
        override_output.status.code(),
        reference_output.status.code()
    );
    assert_eq!(override_output.stdout, reference_output.stdout);
    assert_eq!(override_output.stderr, reference_output.stderr);
    assert_eq!(
        fs::read_to_string(&journal).unwrap().lines().next(),
        Some("--version")
    );

    fs::write(&journal, "").unwrap();
    let _ = command(&["--version", "extra"], false);
    assert_eq!(
        fs::read_to_string(&journal).unwrap().lines().next(),
        Some("--version extra")
    );
    fs::remove_file(&journal).unwrap();
}

#[test]
fn standalone_cargo_build_reports_its_own_version_without_reference() {
    if option_env!("Q3AFORMAL_BUILD_REFERENCE_BINARY").is_some() {
        return;
    }
    let scratch = tempfile::tempdir().unwrap();
    let journal = scratch.path().join("fallback.log");
    let binary = env!("CARGO_BIN_EXE_q3aformal-sourcecheck");
    let output = Command::new(binary)
        .arg("--version")
        .env_remove("RUST_ANYTHING_MODE")
        .env_remove("Q3AFORMAL_REFERENCE_BINARY")
        .env("RUST_ANYTHING_FALLBACK_LOG", &journal)
        .output()
        .unwrap();
    assert!(output.status.success(), "{:?}", output.stderr);
    assert!(output.stderr.is_empty());
    let version = q3aformal_json::parse(std::str::from_utf8(&output.stdout).unwrap()).unwrap();
    let binary_digest = q3aformal_sat::sha256_reader(fs::File::open(binary).unwrap()).unwrap();
    assert_eq!(
        version.at("build_id").unwrap().string().unwrap(),
        binary_digest
    );
    assert_eq!(
        version.at("tool").unwrap().string().unwrap(),
        "q3aformal-sourcecheck"
    );
    assert!(
        version
            .at("compiler")
            .unwrap()
            .string()
            .unwrap()
            .starts_with("rustc ")
    );
    assert_eq!(
        version
            .at("proof_artifact_schema")
            .unwrap()
            .number()
            .unwrap(),
        2
    );
    assert_eq!(
        version
            .at("pdr_invariant_schema")
            .unwrap()
            .number()
            .unwrap(),
        3
    );
    assert!(fs::read(&journal).unwrap().is_empty());
}
