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
