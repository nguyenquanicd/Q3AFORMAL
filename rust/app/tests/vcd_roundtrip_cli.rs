use std::ffi::OsStr;
use std::fs;
use std::path::PathBuf;
use std::process::Command;
use std::time::{SystemTime, UNIX_EPOCH};

const SAMPLING_TRACE: &str = "$version Q3AFormal bounded T-IR trace exporter with sampling events $end\n\
    $timescale 1 ns $end\n\
    $scope module m $end\n\
    $var wire 2 ! data [1:0] $end\n\
    $var event 1 @ <pulse> $end\n\
    $upscope $end\n\
    $enddefinitions $end\n\
    #0\nb0 !\n1@\n#1\n1@\n#2\nb11 !\n1@\n";

#[test]
fn q3a_vcd_roundtrip_checks_contiguous_complete_samples_and_matches_reference() {
    let nonce = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let root =
        std::env::temp_dir().join(format!("q3a-vcd-roundtrip-{}-{nonce}", std::process::id()));
    fs::create_dir(&root).unwrap();
    struct Scratch(PathBuf);
    impl Drop for Scratch {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }
    let scratch = Scratch(root);
    let fixture = scratch.0.join("samples.vcd");
    let missing_reference = scratch.0.join("unavailable-reference");
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let run = |binary: &OsStr, reference_override: &OsStr| {
        Command::new(binary)
            .args(["trace", "import-vcd"])
            .arg(&fixture)
            .arg("--q3a-roundtrip")
            .env("Q3AFORMAL_REFERENCE_BINARY", reference_override)
            .output()
            .unwrap()
    };
    for version in [
        "Q3AFormal bounded T-IR trace exporter with sampling events",
        "Q3AFormal liveness T-IR trace exporter with sampling events",
        "Q3AFormal event witness T-IR trace exporter with sampling events",
        "Q3AFormal bounded T-IR trace exporter",
    ] {
        fs::write(
            &fixture,
            SAMPLING_TRACE.replace(
                "Q3AFormal bounded T-IR trace exporter with sampling events",
                version,
            ),
        )
        .unwrap();
        let actual = run(native, missing_reference.as_os_str());
        assert!(
            actual.status.success(),
            "{}",
            String::from_utf8_lossy(&actual.stderr)
        );
        let stdout = std::str::from_utf8(&actual.stdout).unwrap();
        assert!(stdout.contains("\"provenance\":\"q3a-roundtrip\",\"formal_evidence\":false"));
        assert!(stdout.contains("[0,\"00\"]"));
        assert!(stdout.contains("\"name\":\"\\u003cpulse\\u003e\""));
        if let Some(reference) = &reference {
            let expected = run(reference, missing_reference.as_os_str());
            assert!(expected.status.success());
            assert_eq!(actual.stdout, expected.stdout);
        }
    }

    for (before, after) in [
        ("Q3AFormal bounded", "another bounded"),
        ("1 ns", "10 ns"),
        ("#0\n", ""),
        ("#1\n", "#0\n"),
        ("#2\n", "#3\n"),
        ("b0 !\n", ""),
        ("b0 !\n", "bx !\n"),
        ("b0 !\n", "b0 !\nb0 !\n"),
        ("#1\n1@\n", "#1\n"),
        ("#1\n1@\n", "#1\n0@\n"),
        ("$upscope", "$var wire 2 ! alias [1:0] $end\n$upscope"),
    ] {
        fs::write(&fixture, SAMPLING_TRACE.replace(before, after)).unwrap();
        assert!(
            !run(native, missing_reference.as_os_str()).status.success(),
            "{before:?} replaced by {after:?}"
        );
        if let Some(reference) = &reference {
            let actual = run(native, reference);
            let expected = run(reference, missing_reference.as_os_str());
            assert!(!actual.status.success());
            assert_eq!(actual.status.code(), expected.status.code());
            assert_eq!(actual.stdout, expected.stdout);
            assert_eq!(actual.stderr, expected.stderr);
        }
    }
}
