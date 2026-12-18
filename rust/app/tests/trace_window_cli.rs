use std::ffi::OsStr;
use std::fs;
use std::path::PathBuf;
use std::process::Command;

struct TestDirectory(PathBuf);

impl Drop for TestDirectory {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

#[test]
fn native_trace_window_reads_real_product_witness_in_selection_order() {
    let nonce = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let root = TestDirectory(
        std::env::temp_dir().join(format!("q3a-trace-window-{}-{nonce}", std::process::id())),
    );
    fs::create_dir(&root.0).unwrap();
    let fallback = root.0.join("fallback.log");
    let project = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/fixtures/pdr-casez-state-priority/project.q3a");
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let proof = Command::new(native)
        .arg("prove")
        .arg(project)
        .args(["--engine", "bmc", "--property", "p_bad", "--frames", "2"])
        .current_dir(&root.0)
        .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
        .output()
        .unwrap();
    assert!(
        proof.status.success(),
        "{}",
        String::from_utf8_lossy(&proof.stderr)
    );
    let output = q3aformal_json::parse(std::str::from_utf8(&proof.stdout).unwrap().trim()).unwrap();
    let bundle = PathBuf::from(output.at("bundle_dir").unwrap().string().unwrap());
    let path = bundle.join("properties/p_bad/trace.q3atrace");
    let window = |binary: &OsStr, signals: &[&str]| {
        Command::new(binary)
            .args(["trace", "window"])
            .arg(&path)
            .args(["--first", "1", "--last", "2"])
            .args(signals)
            .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
            .output()
            .unwrap()
    };
    let selection = ["--signal", "state_q", "--signal", "clk"];
    let actual = window(native, &selection);
    assert!(
        actual.status.success(),
        "{}",
        String::from_utf8_lossy(&actual.stderr)
    );
    let json = q3aformal_json::parse(std::str::from_utf8(&actual.stdout).unwrap().trim()).unwrap();
    let signals = json.at("signals").unwrap().array().unwrap();
    assert_eq!(signals[0].at("name").unwrap().string().unwrap(), "state_q");
    assert_eq!(signals[1].at("name").unwrap().string().unwrap(), "clk");
    assert_eq!(signals[0].at("changes").unwrap().array().unwrap().len(), 2);
    let duplicate = ["--signal", "state_q", "--signal", "state_q"];
    let rejected = window(native, &duplicate);
    assert_eq!(rejected.status.code(), Some(2));
    assert!(rejected.stdout.is_empty());
    assert!(String::from_utf8_lossy(&rejected.stderr).contains("duplicate signal selection"));
    if let Some(reference) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") {
        let expected = window(&reference, &selection);
        assert_eq!(actual.status, expected.status);
        assert_eq!(actual.stdout, expected.stdout);
        let invalid = window(&reference, &duplicate);
        assert_eq!(rejected.status, invalid.status);
        assert_eq!(rejected.stderr, invalid.stderr);
    }
    #[cfg(windows)]
    for artifact in [&path, &bundle] {
        let gui = Command::new(native)
            .args(["dev-gui-rust", "--smoke"])
            .arg(artifact)
            .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
            .output()
            .unwrap();
        assert!(
            gui.status.success(),
            "{}",
            String::from_utf8_lossy(&gui.stderr)
        );
    }
    assert_eq!(fs::read_to_string(fallback).unwrap(), "");
}
