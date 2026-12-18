use q3aformal_bundle::{
    ArtifactPayload, BundleWriteRequest, serialize_manifest, serialize_property_result,
    serialize_run_summary, source_snapshot_artifacts, verify_integrity, write_result_bundle,
};
use q3aformal_json::parse;
use q3aformal_source_manager::capture_project_source_snapshot;
use std::path::PathBuf;
use std::process::Command;
use std::sync::Arc;

struct TemporaryDirectory(PathBuf);

impl TemporaryDirectory {
    fn new() -> Self {
        let nonce = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .expect("system time follows Unix epoch")
            .as_nanos();
        let path = std::env::temp_dir().join(format!(
            "q3aformal-bundle-roundtrip-{}-{nonce}",
            std::process::id()
        ));
        std::fs::create_dir(&path).expect("create isolated output parent");
        Self(path)
    }
}

impl Drop for TemporaryDirectory {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

fn rewrite_equal_size_artifact(bundle: &std::path::Path, path: &str, old: &str, new: &str) {
    assert_eq!(old.len(), new.len());
    assert_ne!(old, new);
    std::fs::write(bundle.join(path), new).expect("write forged artifact");
    let manifest_file = bundle.join("manifest.json");
    let manifest = std::fs::read_to_string(&manifest_file).expect("read manifest");
    let forged_manifest = manifest.replace(
        &q3aformal_sat::sha256_hex(old.as_bytes()).expect("hash original artifact"),
        &q3aformal_sat::sha256_hex(new.as_bytes()).expect("hash forged artifact"),
    );
    assert_ne!(forged_manifest, manifest);
    std::fs::write(manifest_file, &forged_manifest).expect("repair manifest");
    std::fs::write(
        bundle.join("manifest.sha256"),
        format!(
            "{}\n",
            q3aformal_sat::sha256_hex(forged_manifest.as_bytes()).expect("hash forged manifest")
        ),
    )
    .expect("repair manifest sidecar");
    verify_integrity(bundle).expect("mutated bundle has coherent hashes");
}

#[test]
fn verifies_cpp_indexed_bmc_failures_with_matching_cnf() {
    let Some(reference) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") else {
        eprintln!("set Q3AFORMAL_REFERENCE_BINARY to exercise C++ indexed BMC bundles");
        return;
    };
    let temporary = TemporaryDirectory::new();
    let project = temporary.0.join("project.q3a");
    std::fs::write(
        &project,
        "Q3AFORMAL_PROJECT 1\ntop simple\nsource simple.sv\n",
    )
    .expect("write reference fixture manifest");
    std::fs::write(
        temporary.0.join("simple.sv"),
        "module simple(input logic clk, input logic req, input logic [0:3] data);\n\
         p_bad: assert property (@(posedge clk) req);\nendmodule\n",
    )
    .expect("write reference fixture RTL");

    let cases: [(u64, Option<&[&str]>); 4] = [
        (2, None),
        (8, None),
        (2, Some(&["--trace-all"])),
        (8, Some(&["--trace-signal", "data"])),
    ];
    for (bound, capture_options) in cases {
        let wave = capture_options.is_some();
        let bundle = temporary.0.join(format!("bmc-{bound}-wave-{wave}"));
        let mut command = Command::new(&reference);
        command
            .current_dir(&temporary.0)
            .arg("prove")
            .arg(&project)
            .args(["--engine", "bmc", "--property", "p_bad", "--frames"])
            .arg(bound.to_string())
            .arg("--bundle-dir")
            .arg(&bundle);
        if let Some(options) = capture_options {
            command
                .arg("--vcd")
                .arg(temporary.0.join(format!("witness-{bound}.vcd")))
                .args(options);
        }
        let output = command.output().expect("run frozen C++ solver");
        assert!(
            output.status.success(),
            "C++ solver failed: {}\n{}",
            String::from_utf8_lossy(&output.stdout),
            String::from_utf8_lossy(&output.stderr)
        );
        let output = Command::new(&reference)
            .args(["--verify-bundle"])
            .arg(&bundle)
            .output()
            .expect("run frozen C++ bundle verifier");
        assert!(
            output.status.success()
                && String::from_utf8_lossy(&output.stdout)
                    .contains("Q3A_BUNDLE_INDEXED_TRACE VERIFIED"),
            "C++ indexed bundle failed verification: {}\n{}",
            String::from_utf8_lossy(&output.stdout),
            String::from_utf8_lossy(&output.stderr)
        );
        let verified = q3aformal_bundle::verify_bmc_failure_bundle(&bundle)
            .expect("matching legacy BMC query is in scope")
            .expect("verify legacy witness natively");
        assert!(verified.source_tir_recompiled);
        assert!(verified.query_cnf_regenerated);
        assert!(verified.indexed_attachments_verified);
        assert_eq!(verified.vcd_verified, wave);
        assert_eq!(verified.bound, bound);
        let session = verified
            .debug_session
            .expect("verified indexed session identity");
        let envelope = verify_integrity(&bundle).expect("verified bundle envelope");
        assert_eq!(session.bundle_sha256, envelope.manifest_sha256());
        assert_eq!(
            session.indexed_trace.path,
            "properties/p_bad/trace.q3atrace"
        );
        assert_eq!(
            session.indexed_trace.sha256,
            envelope.artifacts()[&session.indexed_trace.path].sha256,
        );
        assert_eq!(session.default_source.file, "simple.sv");
        assert_eq!(session.default_source.line, 2);
        assert!(session.known_sources.contains("simple.sv"));
        assert!(session.known_signals.contains("req"));
        assert_eq!(session.default_groups["Clocks and resets"], ["clk"]);
        if capture_options.is_some_and(|options| options[0] == "--trace-signal") {
            assert_eq!(session.indexed_trace.default_signals[0], "data");
        }

        if wave {
            let path = "trace/p_bad.vcd";
            let vcd = std::fs::read_to_string(bundle.join(path)).expect("read saved VCD");
            assert!(vcd.contains("[0:3]"));
            let mutation = if bound == 2 {
                vcd.replacen("\n1v1\n", "\n0v1\n", 1)
            } else {
                vcd.replacen("[0:3]", "[3:0]", 1)
            };
            rewrite_equal_size_artifact(&bundle, path, &vcd, &mutation);
            let error = q3aformal_bundle::verify_bmc_failure_bundle(&bundle)
                .expect("legacy VCD archive is still in scope")
                .expect_err("forged VCD values or source ranges must fail verification");
            assert!(
                error.contains("VCD differs from the replay witness"),
                "{error}"
            );
            let output = Command::new(&reference)
                .arg("--verify-bundle")
                .arg(&bundle)
                .output()
                .expect("run reference verifier on forged VCD");
            assert!(!output.status.success());
            continue;
        }

        let path = "trace/capture.json";
        let capture = std::fs::read_to_string(bundle.join(path)).expect("read capture");
        let forged_capture = capture.replacen("\"width\":1", "\"width\":2", 1);
        rewrite_equal_size_artifact(&bundle, path, &capture, &forged_capture);
        let error = q3aformal_bundle::verify_bmc_failure_bundle(&bundle)
            .expect("legacy archive is still within scope")
            .expect_err("forged capture width must fail semantic verification");
        assert!(
            error.contains("waveform capture differs from the model signal selection"),
            "{error}"
        );
    }
}

#[test]
fn verifies_cpp_contradictions_with_exact_query_and_regenerated_drat() {
    let Some(reference) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") else {
        eprintln!("set Q3AFORMAL_REFERENCE_BINARY to exercise C++ feasibility bundles");
        return;
    };
    let temporary = TemporaryDirectory::new();
    let root = &temporary.0;
    let project = root.join("project.q3a");
    std::fs::write(
        &project,
        "Q3AFORMAL_PROJECT 2\ntop m\nsource systemverilog \"m.sv\"\ninitial q 0\noption profile Q3A-P0-R0.9.1\n",
    )
    .unwrap();
    std::fs::write(
        root.join("m.sv"),
        "module m(input logic clk,a);\nlogic q;\nalways_ff @(posedge clk) q <= a;\n\
         hold: assume property (@(posedge clk) q);\ngoal: assert property (@(posedge clk) q);\nendmodule\n",
    )
    .unwrap();
    for (mode, bound, exact) in [
        ("--bmc", "0", true),
        ("--bmc", "1", true),
        ("--bmc", "8", false),
        ("prove", "1", true),
    ] {
        let bundle = root.join(format!("{mode}-{bound}"));
        let mut command = Command::new(&reference);
        command.arg(mode).arg(&project);
        if mode == "prove" {
            command.args(["--engine", "bmc"]);
        }
        let output = command
            .args(["--property", "goal", "--frames", bound, "--bundle-dir"])
            .arg(&bundle)
            .output()
            .unwrap();
        assert_eq!(
            output.status.code(),
            Some(i32::from(mode == "prove")),
            "{}",
            String::from_utf8_lossy(&output.stderr)
        );
        let result = q3aformal_bundle::verify_bmc_contradiction_bundle(&bundle);
        if exact {
            let verified = result.expect("native C++ query parity").unwrap();
            assert!(verified.query_cnf_regenerated);
            assert!(!verified.archived_drat_verified);
            assert!(verified.drat_records > 0);
            if mode == "prove" {
                let path = "reports/run-configuration.json";
                let config = std::fs::read_to_string(bundle.join(path)).unwrap();
                assert_eq!(
                    verified.run_configuration_sha256.as_deref(),
                    Some(
                        q3aformal_sat::sha256_hex(config.as_bytes())
                            .unwrap()
                            .as_str()
                    )
                );
                let forged = config.replacen("\"transition_count\":1", "\"transition_count\":2", 1);
                rewrite_equal_size_artifact(&bundle, path, &config, &forged);
                assert!(q3aformal_bundle::verify_bmc_contradiction_bundle(&bundle).is_none());
                let rejected = Command::new(&reference)
                    .arg("--verify-bundle")
                    .arg(&bundle)
                    .output()
                    .unwrap();
                assert!(
                    !rejected.status.success(),
                    "{}",
                    String::from_utf8_lossy(&rejected.stdout)
                );
            } else {
                assert!(verified.run_configuration_sha256.is_none());
            }
        } else {
            assert!(result.is_none(), "different CNF must use the reference");
        }
    }
}

#[test]
#[ignore = "requires a bundle generated by the frozen C++ reference"]
fn verifies_a_frozen_cpp_generated_bundle_integrity_inventory() {
    let path = std::env::var_os("Q3AFORMAL_CPP_BUNDLE_FIXTURE")
        .expect("set Q3AFORMAL_CPP_BUNDLE_FIXTURE to a reference bundle directory");
    let bundle_path = PathBuf::from(path);
    let bundle = verify_integrity(&bundle_path).expect("C++ bundle integrity verifies");
    let cpp_manifest =
        std::fs::read(bundle_path.join("manifest.json")).expect("read frozen C++ manifest");
    let cpp_manifest_text = std::str::from_utf8(&cpp_manifest).expect("manifest is UTF-8");
    let rust_manifest_text =
        serialize_manifest(bundle.manifest()).expect("serialize Rust manifest");
    if rust_manifest_text != cpp_manifest_text {
        let first_difference = rust_manifest_text
            .bytes()
            .zip(cpp_manifest_text.bytes())
            .position(|(rust, cpp)| rust != cpp)
            .unwrap_or(rust_manifest_text.len().min(cpp_manifest_text.len()));
        let start = first_difference.saturating_sub(48);
        let rust_end = (first_difference + 80).min(rust_manifest_text.len());
        let cpp_end = (first_difference + 80).min(cpp_manifest_text.len());
        panic!(
            "Rust manifest differs from frozen C++ output at byte {first_difference}; Rust {:?}; C++ {:?}",
            &rust_manifest_text[start..rust_end],
            &cpp_manifest_text[start..cpp_end]
        );
    }
    assert!(
        bundle
            .artifacts()
            .contains_key("source-snapshot/project.q3a")
    );
    assert!(bundle.artifacts().contains_key("model/model.json"));
    assert!(bundle.artifacts().contains_key("summary.json"));
    let cpp_summary = bundle
        .read_artifact("summary.json", 1024 * 1024)
        .expect("read verified C++ summary");
    let cpp_summary_text = std::str::from_utf8(&cpp_summary).expect("C++ summary is UTF-8");
    let rust_summary_input = parse(cpp_summary_text).expect("parse C++ summary");
    assert_eq!(
        serialize_run_summary(&rust_summary_input).expect("serialize Rust summary"),
        cpp_summary_text,
        "Rust summary serializer must match the frozen C++ artifact byte-for-byte"
    );
    let cpp_property = bundle
        .read_artifact("properties/p_ack_matches_req/property.json", 1024 * 1024)
        .expect("read verified C++ property result");
    let cpp_property_text = std::str::from_utf8(&cpp_property).expect("property result is UTF-8");
    let rust_property_input = parse(cpp_property_text).expect("parse C++ property result");
    assert_eq!(
        serialize_property_result(&rust_property_input).expect("serialize Rust property result"),
        cpp_property_text,
        "Rust property serializer must match the frozen C++ artifact byte-for-byte"
    );

    let project_path = std::env::var_os("Q3AFORMAL_CPP_PROJECT_MANIFEST")
        .expect("set Q3AFORMAL_CPP_PROJECT_MANIFEST to the source project manifest");
    let snapshot = capture_project_source_snapshot(&PathBuf::from(project_path))
        .expect("Rust source manager captures the reference project");
    let project = bundle
        .manifest()
        .at("project")
        .expect("manifest project object");
    assert_eq!(
        bundle
            .manifest()
            .at("profile")
            .expect("manifest profile")
            .at("id")
            .expect("profile id")
            .string()
            .expect("profile id string"),
        snapshot.profile_id
    );
    assert_eq!(
        bundle
            .manifest()
            .at("profile")
            .expect("manifest profile")
            .at("source_set_sha256")
            .expect("source-set digest")
            .string()
            .expect("source-set digest string"),
        snapshot.source_set_sha256
    );
    assert_eq!(
        project
            .at("top_module")
            .expect("top module")
            .string()
            .expect("top module string"),
        snapshot.top_module
    );
    assert_eq!(
        project
            .at("manifest_schema")
            .expect("manifest schema")
            .string()
            .expect("manifest schema string"),
        format!("Q3AFORMAL_PROJECT_{}", snapshot.manifest_version)
    );
    let cxx_sources = project
        .at("sources")
        .expect("source roster")
        .array()
        .expect("source roster array");
    assert_eq!(cxx_sources.len(), snapshot.sources.len());
    for (entry, source) in cxx_sources.iter().zip(&snapshot.sources) {
        assert_eq!(
            entry
                .at("path")
                .expect("source path")
                .string()
                .expect("path string"),
            source.relative_path
        );
        assert_eq!(
            entry
                .at("sha256")
                .expect("source digest")
                .string()
                .expect("digest string"),
            source.sha256
        );
    }
    let payloads = source_snapshot_artifacts(&snapshot).expect("map source snapshots");
    for payload in payloads {
        let record = bundle
            .artifacts()
            .get(&payload.path)
            .unwrap_or_else(|| panic!("C++ bundle is missing {}", payload.path));
        assert_eq!(record.role, payload.role, "role for {}", payload.path);
        assert_eq!(
            record.size_bytes,
            payload.contents.len() as u64,
            "size for {}",
            payload.path
        );
        assert_eq!(
            record.sha256, payload.sha256,
            "SHA-256 for {}",
            payload.path
        );
    }

    let mut write_payloads = Vec::new();
    for record in bundle
        .manifest()
        .at("artifacts")
        .expect("artifact inventory")
        .array()
        .expect("artifact inventory array")
    {
        let path = record
            .at("path")
            .expect("artifact path")
            .string()
            .expect("artifact path string");
        let role = record
            .at("role")
            .expect("artifact role")
            .string()
            .expect("artifact role string");
        if role == "property_result" || role == "run_summary" {
            continue;
        }
        let contents = bundle
            .read_artifact(path, 64 * 1024 * 1024)
            .unwrap_or_else(|error| panic!("read reference artifact {path}: {error}"));
        write_payloads.push(ArtifactPayload {
            path: path.to_owned(),
            role: role.to_owned(),
            contents: Arc::from(contents),
            sha256: record
                .at("sha256")
                .expect("artifact digest")
                .string()
                .expect("artifact digest string")
                .to_owned(),
        });
    }
    let temporary = TemporaryDirectory::new();
    let rust_bundle_path = temporary.0.join("bundle");
    let request = BundleWriteRequest {
        output_directory: rust_bundle_path.clone(),
        manifest: bundle.manifest().clone(),
        artifacts: write_payloads,
        property_result: rust_property_input,
        summary: rust_summary_input,
    };
    let repeat_request = request.clone();
    write_result_bundle(request).expect("Rust writer stages and publishes a matching bundle");
    assert!(
        write_result_bundle(repeat_request)
            .expect_err("existing output must not be overwritten")
            .contains("already exists")
    );
    let rust_bundle = verify_integrity(&rust_bundle_path).expect("Rust-written bundle verifies");
    let rust_manifest =
        std::fs::read(rust_bundle_path.join("manifest.json")).expect("read Rust-written manifest");
    assert_eq!(rust_manifest, cpp_manifest, "manifest bytes match C++");
    for path in bundle.artifacts().keys() {
        assert_eq!(
            rust_bundle
                .read_artifact(path, 64 * 1024 * 1024)
                .unwrap_or_else(|error| panic!("read Rust artifact {path}: {error}")),
            bundle
                .read_artifact(path, 64 * 1024 * 1024)
                .unwrap_or_else(|error| panic!("read C++ artifact {path}: {error}")),
            "artifact bytes match for {path}"
        );
    }
}
