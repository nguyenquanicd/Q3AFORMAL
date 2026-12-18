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
