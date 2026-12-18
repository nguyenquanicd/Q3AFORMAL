use std::ffi::OsStr;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

fn run(
    binary: &OsStr,
    project: &Path,
    command: &str,
    arguments: &[&str],
    fallback: &Path,
) -> String {
    let output = Command::new(binary)
        .arg(command)
        .arg(project)
        .args(arguments)
        .env("RUST_ANYTHING_FALLBACK_LOG", fallback)
        .output()
        .unwrap();
    assert!(
        output.status.success(),
        "{}",
        String::from_utf8_lossy(&output.stderr)
    );
    assert!(output.stderr.is_empty());
    String::from_utf8(output.stdout).unwrap()
}

#[test]
fn native_four_state_eval_and_guard_lowering_match_reference() {
    let fixtures = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("tests/fixtures");
    let guard = fixtures.join("four-state-guard/project.q3a");
    let eval = fixtures.join("four-state-eval/project.q3a");
    let nonce = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let fallback =
        std::env::temp_dir().join(format!("q3a-four-state-{}-{nonce}.log", std::process::id()));
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_FOUR_STATE_REFERENCE_BINARY");
    let lowered = run(native, &guard, "dev-lower-four-state", &[], &fallback);
    let model = q3aformal_model::parse_tir_model_for_replay(lowered.trim()).unwrap();
    assert_eq!(model.properties.len(), 2);
    let direct = &model.properties[0].antecedent.terms[0].predicate;
    assert_eq!(direct.value, "||");
    assert_eq!(direct.operands[0].value, "===");
    let overlap = &model.properties[1].antecedent.terms[0].predicate;
    assert_eq!(overlap.value, "&&");
    assert_eq!(overlap.operands[0].value, "!");
    if let Some(reference) = &reference {
        assert_eq!(
            lowered,
            run(reference, &guard, "dev-lower-four-state", &[], &fallback)
        );
    }
    for (a, b, sel, y, exact, equal) in [
        ("00", "11", "1", "11", "0", "0"),
        ("xz", "xz", "1", "xx", "1", "x"),
        ("01", "10", "x", "xx", "0", "0"),
        ("00", "00", "z", "xx", "1", "1"),
        ("00", "00", "0", "zx", "1", "1"),
    ] {
        let arguments = ["--input", "a", a, "--input", "b", b, "--input", "sel", sel];
        let observed = run(native, &eval, "dev-eval-four-state", &arguments, &fallback);
        let record = q3aformal_json::parse(observed.trim()).unwrap();
        let signals = record.at("signals").unwrap();
        assert_eq!(signals.at("y").unwrap().string().unwrap(), y);
        assert_eq!(signals.at("exact").unwrap().string().unwrap(), exact);
        assert_eq!(
            signals.at("logical_equal").unwrap().string().unwrap(),
            equal
        );
        if let Some(reference) = &reference {
            assert_eq!(
                observed,
                run(
                    reference,
                    &eval,
                    "dev-eval-four-state",
                    &arguments,
                    &fallback
                )
            );
        }
    }
    assert_eq!(fs::read_to_string(&fallback).unwrap(), "");
    fs::remove_file(fallback).unwrap();
}
