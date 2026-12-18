use std::ffi::OsStr;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, Output};

struct TestDirectory(PathBuf);

impl TestDirectory {
    fn new() -> Self {
        let nonce = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let root =
            std::env::temp_dir().join(format!("q3a-waveform-cli-{}-{nonce}", std::process::id()));
        fs::create_dir(&root).unwrap();
        Self(root)
    }
}

impl Drop for TestDirectory {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn run(program: &OsStr, root: &Path, property: &str, output: &str, trace_all: bool) -> Output {
    let mut command = Command::new(program);
    command
        .current_dir(root)
        .env("RUST_ANYTHING_FALLBACK_LOG", root.join("fallback.log"))
        .args([
            "--bmc",
            "project.q3a",
            "--property",
            property,
            "--frames",
            "0",
            "--vcd",
            output,
        ]);
    if trace_all {
        command.arg("--trace-all");
    }
    command.output().unwrap()
}

#[test]
fn bounded_vcd_export_matches_reference_and_writes_only_replayed_witnesses() {
    let directory = TestDirectory::new();
    let root = &directory.0;
    fs::write(root.join("project.q3a"),
        "Q3AFORMAL_PROJECT 2\ntop vcd_export\nsource systemverilog \"source.sv\"\noption profile Q3A-P0-R0.9.1\n",
    ).unwrap();
    let source = b"module vcd_export(input logic clk, output logic [0:3] data);
        wire unused_bit;
        assign unused_bit = 1'b1;
        assign data = 4'b1010;
        p_bad: assert property (@(posedge clk) !(clk && data == 4'b1010));
        p_safe: assert property (@(posedge clk) data == 4'b1010);
        p_cover: cover property (@(posedge clk) clk && data == 4'b1010);
        endmodule\n";
    fs::write(root.join("source.sv"), source).unwrap();
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    for (property, trace_all) in [("p_bad", false), ("p_bad", true), ("p_cover", false)] {
        let filename = format!("{property}-{trace_all}.vcd");
        let result = run(native, root, property, &filename, trace_all);
        let stdout = String::from_utf8(result.stdout).unwrap();
        assert!(
            result.status.success(),
            "{stdout}\n{}",
            String::from_utf8_lossy(&result.stderr)
        );
        assert!(stdout.contains("Q3A_BMC_WAVEFORM WRITTEN"));
        assert!(stdout.contains("Q3A_BMC_REPLAY VALIDATED"));
        let waveform = fs::read(root.join(&filename)).unwrap();
        let text = std::str::from_utf8(&waveform).unwrap();
        assert!(text.contains("data [0:3]"), "{text}");
        assert_eq!(text.contains("unused_bit"), trace_all);
        if let Some(reference) = &reference {
            let expected_path = format!("reference-{filename}");
            let output = run(reference, root, property, &expected_path, trace_all);
            assert!(
                output.status.success(),
                "{}",
                String::from_utf8_lossy(&output.stderr)
            );
            assert_eq!(waveform, fs::read(root.join(expected_path)).unwrap());
        }
    }
    let pass = run(native, root, "p_safe", "pass.vcd", false);
    assert!(pass.status.success());
    assert!(
        String::from_utf8_lossy(&pass.stdout)
            .contains("Q3A_BMC_WAVEFORM NOT_WRITTEN reason=no_validated_witness")
    );
    assert!(!root.join("pass.vcd").exists());
    assert_eq!(fs::read_to_string(root.join("fallback.log")).unwrap(), "");
    if reference.is_some() {
        let input_alias = run(native, root, "p_bad", "source.sv", false);
        assert!(!input_alias.status.success());
        assert_eq!(fs::read(root.join("source.sv")).unwrap(), source);
        assert!(
            fs::read_to_string(root.join("fallback.log"))
                .unwrap()
                .contains("--vcd source.sv")
        );
    }
}

#[test]
fn ordinary_vcd_import_uses_native_display_json() {
    let directory = TestDirectory::new();
    let fallback = directory.0.join("fallback.log");
    let fixtures = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../waveform/tests/fixtures");
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    for filename in ["external.vcd.txt", "bounded.reference.txt"] {
        let fixture = fixtures.join(filename);
        let import = |binary: &OsStr| {
            let output = Command::new(binary)
                .args(["trace", "import-vcd"])
                .arg(&fixture)
                .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
                .output()
                .unwrap();
            assert!(
                output.status.success(),
                "{}",
                String::from_utf8_lossy(&output.stderr)
            );
            output.stdout
        };
        let bytes = import(native);
        let record = q3aformal_json::parse(std::str::from_utf8(&bytes).unwrap()).unwrap();
        assert_eq!(
            record.at("provenance").unwrap().string().unwrap(),
            "external-non-formal"
        );
        assert!(!record.at("formal_evidence").unwrap().boolean().unwrap());
        if let Some(reference) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") {
            assert_eq!(bytes, import(&reference));
        }
    }
    assert_eq!(fs::read_to_string(fallback).unwrap(), "");
}

#[test]
fn vcd_viewer_uses_native_html_with_the_same_display_data() {
    let directory = TestDirectory::new();
    let fallback = directory.0.join("fallback.log");
    let fixtures = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../waveform/tests/fixtures");
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    for filename in ["external.vcd.txt", "bounded.reference.txt"] {
        let fixture = fixtures.join(filename);
        let view = |binary: &OsStr| {
            let output = Command::new(binary)
                .args(["trace", "view-vcd"])
                .arg(&fixture)
                .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
                .output()
                .unwrap();
            assert!(
                output.status.success(),
                "{}",
                String::from_utf8_lossy(&output.stderr)
            );
            output.stdout
        };
        let bytes = view(native);
        let html = std::str::from_utf8(&bytes).unwrap();
        assert!(html.contains("<!DOCTYPE html>") || html.contains("<!doctype html>"));
        assert!(html.contains("Q3A-VCD-IMPORT-1"));
        assert!(html.contains("external-non-formal"));
        if let Some(reference) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") {
            assert_eq!(bytes, view(&reference));
        }
    }
    assert_eq!(fs::read_to_string(fallback).unwrap(), "");
}
