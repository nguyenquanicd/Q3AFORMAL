use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::atomic::{AtomicU64, Ordering};

static NEXT_TEMP: AtomicU64 = AtomicU64::new(0);

struct TempDir(PathBuf);

impl TempDir {
    fn new() -> Self {
        let nonce = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap_or_default()
            .as_nanos();
        let id = NEXT_TEMP.fetch_add(1, Ordering::Relaxed);
        let path = std::env::temp_dir().join(format!(
            "q3aformal-rust-pdr-cli-{}-{nonce}-{id}",
            std::process::id()
        ));
        fs::create_dir(&path).expect("create isolated PDR CLI test directory");
        Self(path)
    }

    fn path(&self, name: &str) -> PathBuf {
        self.0.join(name)
    }
}

impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn verify_fixture(name: &str) {
    let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/fixtures")
        .join(name);
    let evidence = fixture.join("certificate");
    let manifest = fixture.join("project.q3a");
    let temporary = TempDir::new();
    let fallback_log = temporary.path("fallback.jsonl");

    let output = Command::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"))
        .arg("verify-pdr")
        .arg(&manifest)
        .args(["--property", "p_safe", "--evidence-dir"])
        .arg(&evidence)
        .env("RUST_ANYTHING_FALLBACK_LOG", &fallback_log)
        .output()
        .expect("run product verify-pdr command");
    let output_text = format!(
        "{}{}",
        String::from_utf8_lossy(&output.stdout),
        String::from_utf8_lossy(&output.stderr)
    );

    assert!(
        output.status.success(),
        "verify-pdr failed for {name}: {output_text}"
    );
    assert!(
        output_text.contains("Q3A_PDR_CERTIFICATE VERIFIED"),
        "missing certificate verdict for {name}: {output_text}"
    );
    assert_eq!(
        fs::read_to_string(&fallback_log).expect("read fallback journal"),
        "",
        "fixture {name} unexpectedly used the C++ reference"
    );
    assert!(Path::new(&manifest).is_file());
}

#[test]
fn product_verify_pdr_accepts_mixed_width_concatenation_equality_natively() {
    verify_fixture("pdr-mixed-width-concat");
}

#[test]
fn product_verify_pdr_accepts_driven_one_bit_inequality_natively() {
    verify_fixture("pdr-one-bit-inequality");
}

#[test]
fn product_verify_pdr_accepts_unsigned_mixed_width_less_than_natively() {
    verify_fixture("pdr-mixed-width-less-than");
}

#[test]
fn product_verify_pdr_accepts_unsigned_mixed_width_inequality_natively() {
    verify_fixture("pdr-mixed-width-ne");
}

#[test]
fn product_verify_pdr_accepts_unsigned_mixed_width_less_than_or_equal_natively() {
    verify_fixture("pdr-mixed-width-le");
}

#[test]
fn product_verify_pdr_accepts_unsigned_mixed_width_greater_than_natively() {
    verify_fixture("pdr-mixed-width-gt");
}

#[test]
fn product_verify_pdr_accepts_unsigned_mixed_width_greater_than_or_equal_natively() {
    verify_fixture("pdr-mixed-width-ge");
}

#[test]
fn product_verify_pdr_accepts_less_than_or_equal_natively() {
    verify_fixture("pdr-operator-le");
}

#[test]
fn product_verify_pdr_accepts_greater_than_natively() {
    verify_fixture("pdr-operator-gt");
}

#[test]
fn product_verify_pdr_accepts_greater_than_or_equal_natively() {
    verify_fixture("pdr-operator-ge");
}

#[test]
fn product_verify_pdr_accepts_direct_constant_assertion_natively() {
    verify_fixture("pdr-constant");
}

#[test]
fn product_verify_pdr_accepts_driven_signal_assertion_natively() {
    verify_fixture("pdr-driven-signal");
}

#[test]
fn product_verify_pdr_reports_the_exact_checked_configuration_digest() {
    let fixture =
        PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("tests/fixtures/pdr-driven-signal");
    let manifest = fixture.join("project.q3a");
    let temporary = TempDir::new();
    let fallback = temporary.path("fallback.jsonl");
    let evidence = temporary.path("certificate");
    fs::create_dir(&evidence).unwrap();
    for file in fs::read_dir(fixture.join("certificate")).unwrap() {
        let file = file.unwrap();
        fs::copy(file.path(), evidence.join(file.file_name())).unwrap();
    }
    let configuration = evidence.join("run-configuration.json");
    let native = std::ffi::OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let run = |program: &std::ffi::OsStr| {
        Command::new(program)
            .arg("verify-pdr")
            .arg(&manifest)
            .args(["--property", "p_safe", "--evidence-dir"])
            .arg(&evidence)
            .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
            .output()
            .unwrap()
    };
    let original = fs::read(&configuration).unwrap();
    // Whitespace is significant to the reported digest, regardless of JSON equivalence.
    let mut reformatted = original.clone();
    reformatted.extend_from_slice(b"\n ");
    fs::write(&configuration, &reformatted).unwrap();
    let digest = q3aformal_sat::sha256_hex(&reformatted).unwrap();
    let expected = format!(
        "Q3A_PDR_RUN_CONFIGURATION VERIFIED sha256={digest}\nQ3A_PDR_CERTIFICATE VERIFIED\n"
    );
    let native_result = run(native);
    assert!(native_result.status.success(), "{native_result:?}");
    assert_eq!(
        String::from_utf8_lossy(&native_result.stdout).replace("\r\n", "\n"),
        expected
    );
    assert!(fs::read_to_string(&fallback).unwrap().is_empty());
    if let Some(reference) = &reference {
        let baseline = run(reference);
        assert_eq!(baseline.status.code(), native_result.status.code());
        assert_eq!(
            String::from_utf8_lossy(&baseline.stdout).replace("\r\n", "\n"),
            expected
        );
    }

    fs::remove_file(&configuration).unwrap();
    let legacy = run(native);
    assert!(legacy.status.success(), "{legacy:?}");
    assert_eq!(
        String::from_utf8_lossy(&legacy.stdout).replace("\r\n", "\n"),
        "Q3A_PDR_CERTIFICATE VERIFIED\n"
    );
    assert!(fs::read_to_string(&fallback).unwrap().is_empty());

    if let Some(reference) = &reference {
        let bad = String::from_utf8(original)
            .unwrap()
            .replace("\"goal\":\"safety\"", "\"goal\":\"cover\"");
        fs::write(configuration, bad).unwrap();
        let rejected = run(native);
        assert_eq!(rejected.status.code(), Some(3), "{rejected:?}");
        assert!(rejected.stdout.is_empty());
        assert_eq!(rejected.stderr, run(reference).stderr);
        assert!(!fs::read_to_string(&fallback).unwrap().is_empty());
    }
}

#[test]
fn product_verify_pdr_accepts_direct_self_equality_natively() {
    verify_fixture("pdr-direct-self-equality");
}
