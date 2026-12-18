use q3aformal_json::JsonValue;
use std::ffi::OsStr;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, Output};

struct TestDirectory(PathBuf);

impl Drop for TestDirectory {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn read_manifest(directory: &Path) -> JsonValue {
    let text = fs::read_to_string(directory.join("manifest.json")).unwrap();
    q3aformal_json::parse(&text).unwrap()
}

fn verify(binary: &OsStr, bundle: &Path) -> Output {
    Command::new(binary)
        .arg("--verify-bundle")
        .arg(bundle)
        .env(
            "Q3AFORMAL_REFERENCE_BINARY",
            bundle.with_file_name("no-delegation.exe"),
        )
        .output()
        .unwrap()
}

#[test]
fn native_cover_bundles_preserve_the_boundary_and_validate_evidence() {
    let nonce = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let directory = TestDirectory(
        std::env::temp_dir().join(format!("q3a-temporal-cover-{}-{nonce}", std::process::id())),
    );
    fs::create_dir(&directory.0).unwrap();
    let fixtures = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("tests/fixtures");
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let sequence = "sva-temporal-cover";
    let implication = "sva-cover-implication";
    for (fixture, command, property, frames, status, boundary) in [
        (
            sequence,
            "--bmc",
            "ranged_hit",
            "1",
            "COVERED",
            "INCOMPLETE",
        ),
        (sequence, "--bmc", "fixed_hit", "1", "UNKNOWN", "INCOMPLETE"),
        (
            sequence,
            "prove",
            "ranged_hit",
            "1",
            "COVERED",
            "INCOMPLETE",
        ),
        (
            sequence,
            "prove",
            "impossible",
            "4",
            "UNKNOWN",
            "INCOMPLETE",
        ),
        (sequence, "prove", "same_sample", "0", "COVERED", "COMPLETE"),
        (implication, "--bmc", "ranged", "1", "COVERED", "INCOMPLETE"),
        (
            implication,
            "--bmc",
            "shifted",
            "0",
            "UNKNOWN",
            "INCOMPLETE",
        ),
        (
            implication,
            "prove",
            "two_windows",
            "3",
            "COVERED",
            "INCOMPLETE",
        ),
        (implication, "prove", "inactive", "2", "UNKNOWN", "COMPLETE"),
    ] {
        let project = fixtures.join(fixture).join("project.q3a");
        let run = |binary: &OsStr, bundle: &Path| {
            let mut process = Command::new(binary);
            process.current_dir(&directory.0).arg(command).arg(&project);
            if command == "prove" {
                process.args(["--engine", "bmc"]);
            }
            let result = process
                .args(["--property", property, "--frames", frames, "--bundle-dir"])
                .arg(bundle)
                .env(
                    "Q3AFORMAL_REFERENCE_BINARY",
                    directory.0.join("no-delegation.exe"),
                )
                .output()
                .unwrap();
            let expected_exit = i32::from(command == "prove" && status == "UNKNOWN");
            assert_eq!(
                result.status.code(),
                Some(expected_exit),
                "{}\n{}",
                String::from_utf8_lossy(&result.stdout),
                String::from_utf8_lossy(&result.stderr)
            );
            if command == "prove" {
                let stdout = String::from_utf8_lossy(&result.stdout);
                let report = q3aformal_json::parse(&stdout).unwrap();
                assert_eq!(
                    report.at("status").unwrap().string().unwrap(),
                    if status == "UNKNOWN" {
                        "BOUNDED_COVER_MISS"
                    } else {
                        status
                    },
                );
                assert_eq!(
                    Path::new(report.at("bundle_dir").unwrap().string().unwrap()),
                    bundle
                );
            }
            read_manifest(bundle)
        };
        let bundle = directory.0.join(format!("rust-{command}-{property}"));
        let generated = run(native, &bundle);
        let result = generated.at("result").unwrap();
        assert_eq!(result.at("status").unwrap().string().unwrap(), status);
        assert_eq!(
            result.at("boundary_obligations").unwrap().string().unwrap(),
            boundary
        );
        let verified = verify(native, &bundle);
        let markers = String::from_utf8_lossy(&verified.stdout);
        assert!(
            verified.status.success(),
            "{markers}\n{}",
            String::from_utf8_lossy(&verified.stderr)
        );
        if status == "COVERED" {
            assert!(markers.contains("Q3A_BUNDLE_INDEXED_TRACE VERIFIED"));
            assert!(markers.contains("Q3A_BUNDLE_BMC_WITNESS_QUERY REGENERATED_MATCHED"));
        } else {
            assert!(markers.contains("Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED"));
            assert!(markers.contains("Q3A_BUNDLE_COVER_RESULT NOT_FOUND_WITHIN_BOUND"));
        }
        if let Some(reference) = &reference {
            let old_bundle = directory.0.join(format!("cpp-{command}-{property}"));
            let old = run(reference, &old_bundle);
            let old_result = old.at("result").unwrap();
            for field in [
                "status",
                "property",
                "bound",
                "vacuity",
                "boundary_obligations",
            ] {
                assert_eq!(
                    result.at(field).unwrap(),
                    old_result.at(field).unwrap(),
                    "{field}"
                );
            }
            assert_eq!(
                fs::read(bundle.join("model/model.json")).unwrap(),
                fs::read(old_bundle.join("model/model.json")).unwrap()
            );
            if status == "COVERED" {
                let checked = verify(reference, &bundle);
                assert!(
                    checked.status.success(),
                    "{}",
                    String::from_utf8_lossy(&checked.stderr)
                );
                assert!(
                    String::from_utf8_lossy(&checked.stdout).contains("TRACE_REPLAY VALIDATED")
                );
            }
        }

        // Repair the manifest checksum after falsifying the boundary claim.
        // The verifier must recompute it rather than trusting coherent hashes.
        let path = bundle.join("manifest.json");
        let manifest = fs::read_to_string(&path).unwrap();
        let replacement = if boundary == "COMPLETE" {
            "INCOMPLETE"
        } else {
            "COMPLETE"
        };
        let forged = manifest.replacen(
            &format!("\"boundary_obligations\":\"{boundary}\""),
            &format!("\"boundary_obligations\":\"{replacement}\""),
            1,
        );
        assert_ne!(manifest, forged);
        fs::write(path, &forged).unwrap();
        let digest = q3aformal_sat::sha256_hex(forged.as_bytes()).unwrap();
        fs::write(bundle.join("manifest.sha256"), format!("{digest}\n")).unwrap();
        let rejected = verify(native, &bundle);
        assert!(!rejected.status.success());
        assert!(
            String::from_utf8_lossy(&rejected.stderr).contains("boundary"),
            "{}",
            String::from_utf8_lossy(&rejected.stderr)
        );
    }
}

#[test]
fn legacy_implication_cover_bundle_uses_rust_only_when_the_query_matches() {
    let Some(reference) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") else {
        return;
    };
    let nonce = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let directory = TestDirectory(std::env::temp_dir().join(format!(
        "q3a-legacy-implication-cover-{}-{nonce}",
        std::process::id()
    )));
    fs::create_dir(&directory.0).unwrap();
    let project = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("../source-manager/fixtures/cover-implication/project.q3a");
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    for (property, bound, native_query) in [
        ("c_overlapped", "0", true),
        ("c_nonoverlapped", "1", true),
        ("c_antecedent_delay", "1", true),
        ("c_consequent_range", "2", false),
        ("c_leading_delay", "1", false),
        ("c_repetition", "2", false),
    ] {
        let bundle = directory.0.join(property);
        let generated = Command::new(&reference)
            .current_dir(&directory.0)
            .arg("--bmc")
            .arg(&project)
            .args(["--property", property, "--frames", bound, "--bundle-dir"])
            .arg(&bundle)
            .output()
            .unwrap();
        assert!(
            generated.status.success(),
            "{}",
            String::from_utf8_lossy(&generated.stderr)
        );
        let verified = verify(native, &bundle);
        let stdout = String::from_utf8_lossy(&verified.stdout);
        let stderr = String::from_utf8_lossy(&verified.stderr);
        if native_query {
            assert!(verified.status.success(), "{stdout}\n{stderr}");
            for marker in [
                "Q3A_BUNDLE_BMC_WITNESS_QUERY REGENERATED_MATCHED",
                "Q3A_BUNDLE_INDEXED_TRACE VERIFIED",
                "Q3A_BUNDLE_TRACE_REPLAY VALIDATED",
            ] {
                assert!(stdout.contains(marker), "{stdout}");
            }
        } else {
            assert!(!verified.status.success());
            assert!(stderr.contains("cannot run the original"), "{stderr}");
            assert!(verify(&reference, &bundle).status.success());
        }
    }
}
