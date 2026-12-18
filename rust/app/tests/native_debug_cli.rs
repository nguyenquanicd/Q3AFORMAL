#![cfg(windows)]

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
fn windows_front_door_runs_native_inspector_smoke_without_reference() {
    let pid = std::process::id();
    let path = std::env::temp_dir().join(format!("q3a-debug-vết-{pid}.vcd"));
    let fallback = std::env::temp_dir().join(format!("q3a-debug-cli-{pid}.log"));
    fs::write(
        &path,
        "$timescale 1ns $end\n$scope module top $end\n$var wire 1 ! clk $end\n$upscope $end\n$enddefinitions $end\n#0\n0!\n#1\n1!\n",
    ).unwrap();
    let output = Command::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"))
        .args(["dev-gui-rust", "--smoke"])
        .arg(&path)
        .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
        .output()
        .unwrap();
    assert!(
        output.status.success(),
        "{}",
        String::from_utf8_lossy(&output.stderr)
    );
    assert_eq!(fs::read_to_string(&fallback).unwrap(), "");
    fs::remove_file(path).unwrap();
    fs::remove_file(fallback).unwrap();
}

#[test]
fn windows_front_door_restores_a_formally_replayed_bundle_session() {
    let nonce = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let root = TestDirectory(std::env::temp_dir().join(format!("q3a-gui-session-{nonce}")));
    fs::create_dir(&root.0).unwrap();
    let project = root.0.join("project.q3a");
    let bundle = root.0.join("result");
    let session = root.0.join("session.json");
    let fallback = root.0.join("fallback.log");
    fs::write(
        &project,
        "Q3AFORMAL_PROJECT 2\ntop top\nsource systemverilog \"source.sv\"\noption profile Q3A-P0-R0.9.1\n",
    )
    .unwrap();
    fs::write(
        root.0.join("source.sv"),
        "module top(input logic clk, req);\n  p_hit: cover property (@(posedge clk) 1'b1 ##40 req);\nendmodule\n",
    )
    .unwrap();
    let program = env!("CARGO_BIN_EXE_q3aformal-sourcecheck");
    let result = Command::new(program)
        .arg("--bmc")
        .arg(project)
        .args(["--property", "p_hit", "--frames", "42", "--bundle-dir"])
        .arg(&bundle)
        .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
        .output()
        .unwrap();
    assert!(
        result.status.success()
            && String::from_utf8_lossy(&result.stdout).contains("Q3A_BMC_COVER_WITNESS frame=40"),
        "{}\n{}",
        String::from_utf8_lossy(&result.stdout),
        String::from_utf8_lossy(&result.stderr),
    );
    // The witness and its assertion must resolve from the retained snapshot.
    fs::remove_file(root.0.join("source.sv")).unwrap();
    let result = Command::new(program)
        .args(["dev-gui-rust", "--smoke-session"])
        .arg(bundle.join("manifest.json"))
        .arg(&session)
        .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
        .output()
        .unwrap();
    assert!(
        result.status.success(),
        "{}",
        String::from_utf8_lossy(&result.stderr),
    );
    let empty_session = root.0.join("empty-session.json");
    let empty = Command::new(program)
        .args(["dev-gui-rust", "--smoke-empty-session"])
        .arg(bundle.join("manifest.json"))
        .arg(&empty_session)
        .env(
            "Q3AFORMAL_REFERENCE_BINARY",
            root.0.join("missing-reference.exe"),
        )
        .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
        .output()
        .unwrap();
    assert!(
        empty.status.success(),
        "{}",
        String::from_utf8_lossy(&empty.stderr)
    );
    assert_eq!(
        fs::read(&empty_session).unwrap(),
        fs::read(&session).unwrap()
    );

    let sidecar = fs::read_to_string(bundle.join("manifest.sha256")).unwrap();
    let saved = q3aformal_json::parse(&fs::read_to_string(session).unwrap()).unwrap();
    assert_eq!(
        saved.at("key").unwrap().string().unwrap(),
        format!("q3a-debug:{}:bounded", sidecar.trim_end()),
    );
    assert_eq!(
        saved.at("trace").unwrap().string().unwrap(),
        "trace.q3atrace"
    );
    let frame = saved.at("frame").unwrap().number().unwrap();
    assert_eq!(frame, 40);
    let source = saved.at("source").unwrap();
    assert_eq!(source.at("file").unwrap().string().unwrap(), "source.sv");
    assert_eq!(source.at("line").unwrap().number().unwrap(), 2);
    assert_eq!(fs::read_to_string(fallback).unwrap(), "");

    if let Some(reference) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") {
        let original = Command::new(reference)
            .arg("debug")
            .arg(&bundle)
            .output()
            .unwrap();
        let output = String::from_utf8_lossy(&original.stdout);
        assert!(
            original.status.success(),
            "{}",
            String::from_utf8_lossy(&original.stderr)
        );
        assert!(output.contains(&format!(
            r#""property":"p_hit","candidate_frame":{frame},"frame_count":43"#
        )));
        assert!(output.contains("p_hit: cover property"));
    }
}

#[test]
fn product_gui_preserves_reference_errors_for_an_unqualified_path() {
    let Some(reference) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") else {
        return;
    };
    let root = TestDirectory(
        std::env::temp_dir().join(format!("q3a-gui-unsupported-{}", std::process::id())),
    );
    fs::create_dir(&root.0).unwrap();
    let missing = root.0.join("missing");
    let fallback = root.0.join("fallback.log");

    let original = Command::new(reference)
        .arg("gui")
        .arg(&missing)
        .output()
        .unwrap();
    let native = Command::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"))
        .arg("gui")
        .arg(&missing)
        .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
        .output()
        .unwrap();
    assert!(!original.status.success());
    assert_eq!(native.status, original.status);
    assert_eq!(native.stdout, original.stdout);
    assert_eq!(native.stderr, original.stderr);
    assert!(fs::read_to_string(fallback).unwrap().starts_with("gui "));
}
