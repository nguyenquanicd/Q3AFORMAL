use q3aformal_bundle::{serialize_manifest, verify_integrity};
use q3aformal_json::{JsonValue, parse};
use q3aformal_sat::sha256_hex;
use std::ffi::OsStr;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, Output};

const STATUS: &str = "INCONSISTENT_MODEL_OR_ASSUMPTIONS";
const CONFIG: &str = "reports/run-configuration.json";

#[test]
fn infeasible_induction_bundle_keeps_invocation_and_checks_the_archived_environment() {
    let root = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let fixtures = root.join("../source-manager/fixtures/lower-history-assumptions");
    let temp = tempfile::tempdir().unwrap();
    let project = temp.path().join("project.q3a");
    fs::write(
        &project,
        "Q3AFORMAL_PROJECT 2\ntop long_env\nsource systemverilog \"source.sv\"\noption profile Q3A-P0-R0.9.1\n",
    ).unwrap();
    fs::write(
        temp.path().join("source.sv"),
        concat!(
            "module long_env(input logic clk,a);\n",
            "  a_pin: assume property (@(posedge clk) a);\n",
            "  a_bad: assume property (@(posedge clk) a ##3 !a);\n",
            "  p_false: assert property (@(posedge clk) !a);\n",
            "endmodule\n",
        ),
    )
    .unwrap();
    let journal = temp.path().join("fallback.log");
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    for (id, manifest, depth, bound, boundary) in [
        ("direct", fixtures.join("direct.q3a"), 2, 2, "COMPLETE"),
        (
            "implication",
            fixtures.join("implication.q3a"),
            2,
            2,
            "INCOMPLETE",
        ),
        ("long", project, 1, 3, "INCOMPLETE"),
    ] {
        let run = |binary: &OsStr, tag: &str, native: bool| {
            let requested_engine = if id == "long" { "auto" } else { "induction" };
            let bundle = temp.path().join(format!("{tag}-{id}"));
            let prefix = temp.path().join(format!("{tag}-{id}-export"));
            let output = Command::new(binary)
                .current_dir(temp.path())
                .arg("prove")
                .arg(&manifest)
                .args(["--engine", requested_engine, "--property", "p_false", "--k"])
                .arg(depth.to_string())
                .arg("--output-prefix")
                .arg(&prefix)
                .arg("--bundle-dir")
                .arg(&bundle)
                .env_remove("RUST_ANYTHING_MODE")
                .env("RUST_ANYTHING_FALLBACK_LOG", &journal)
                .output()
                .unwrap();
            assert_eq!(output.status.code(), Some(1), "{output:?}");
            let report = parse(std::str::from_utf8(&output.stdout).unwrap().trim()).unwrap();
            assert_eq!(field(&report, "status"), STATUS);
            assert_eq!(report.at("exit_code").unwrap().number().unwrap(), 1);
            assert_eq!(Path::new(field(&report, "bundle_dir")), bundle.as_path());
            let config = report.at("run_configuration").unwrap();
            assert_eq!(field(config, "engine"), "induction");
            if requested_engine == "auto" {
                let selection = report.at("engine_selection").unwrap();
                assert_eq!(field(selection, "requested"), "auto");
                assert_eq!(field(selection, "selected"), "induction");
            }
            assert_eq!(
                config.at("induction_depth").unwrap().number().unwrap(),
                depth
            );
            let property = &report.at("properties").unwrap().array().unwrap()[0];
            let environment = property.at("environment_feasibility").unwrap();
            assert_eq!(field(environment, "status"), "UNSAT");
            assert_eq!(environment.at("bound").unwrap().number().unwrap(), bound);
            let vacuity = property.at("vacuity").unwrap();
            assert_eq!(field(vacuity, "activation"), "NOT_CHECKED");
            assert_eq!(field(vacuity, "boundary_obligations"), boundary);
            verify_archive(&bundle, depth, bound, boundary, native);
            for phase in ["base", "step"] {
                assert!(!prefix.with_extension(format!("{phase}.cnf")).exists());
            }
            for strict in [false, true] {
                let verified = verify_command(binary, &bundle, &journal, strict);
                assert!(verified.status.success(), "{verified:?}");
                let output = String::from_utf8(verified.stdout).unwrap();
                assert!(output.contains("Q3A_BUNDLE_STATUS REVALIDATED"), "{output}");
                assert!(
                    output.contains(&format!("Q3A_BUNDLE_RESULT_STATUS {STATUS}")),
                    "{output}"
                );
                if native {
                    assert!(
                        output.contains("Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED"),
                        "{output}"
                    );
                    assert!(
                        output.contains("Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED"),
                        "{output}"
                    );
                }
            }
            (bundle, property.clone())
        };
        let (bundle, result) = run(native, "rust", true);
        if let Some(reference) = &reference {
            assert_eq!(result, run(reference, "cpp", false).1);
        }
        if id == "long" {
            forge_archived_induction_depth(&bundle);
            let output = verify_command(native, &bundle, &journal, true);
            assert!(!output.status.success(), "{output:?}");
            let error = String::from_utf8_lossy(&output.stderr);
            assert!(
                error.contains("configuration") || error.contains("bound"),
                "{output:?}"
            );
        }
    }
    assert_eq!(fs::read_to_string(journal).unwrap(), "");
}

fn verify_archive(bundle: &Path, depth: u64, bound: u64, boundary: &str, native: bool) {
    let package = verify_integrity(bundle).unwrap();
    let manifest = package.manifest();
    assert_eq!(field(manifest, "command"), "bmc");
    let result = manifest.at("result").unwrap();
    assert_eq!(field(result, "status"), STATUS);
    assert_eq!(field(result, "algorithm"), "bounded-model-checking");
    assert_eq!(field(result, "boundary_obligations"), boundary);
    let [query] = manifest.at("queries").unwrap().array().unwrap() else {
        panic!("expected one feasibility query");
    };
    assert_eq!(field(query, "id"), "feasibility");
    assert_eq!(field(query, "kind"), "model-feasibility");
    assert_eq!(field(query, "status"), "UNSAT");
    assert_eq!(query.at("bound").unwrap().number().unwrap(), bound);
    let query_path = bundle.join(field(query, "cnf_path"));
    assert_eq!(
        field(query, "cnf_sha256"),
        sha256_hex(&fs::read(&query_path).unwrap()).unwrap()
    );
    let config = parse(&fs::read_to_string(bundle.join(CONFIG)).unwrap()).unwrap();
    assert_eq!(field(&config, "engine"), "induction");
    assert_eq!(
        config.at("induction_depth").unwrap().number().unwrap(),
        depth
    );
    let proofs: Vec<_> = manifest
        .at("artifacts")
        .unwrap()
        .array()
        .unwrap()
        .iter()
        .filter(|entry| {
            matches!(
                field(entry, "role"),
                "bmc_checked_drat_proof" | "checked_drat_proof"
            )
        })
        .collect();
    if native {
        let [proof] = proofs.as_slice() else {
            panic!("expected a checked feasibility proof");
        };
        assert_eq!(field(proof, "role"), "bmc_checked_drat_proof");
        let artifact = bundle.join(field(proof, "path"));
        let body = fs::read_to_string(&artifact).unwrap();
        let kind = body
            .lines()
            .find_map(|line| line.strip_prefix("query_kind "))
            .unwrap();
        let model_hash = field(manifest.at("model").unwrap(), "sha256");
        let checked = Command::new(env!("CARGO_BIN_EXE_q3aformal-proofcheck"))
            .arg("--check-drat")
            .arg(query_path)
            .arg(artifact)
            .args(["--model-sha256", model_hash, "--query-kind", kind])
            .output()
            .unwrap();
        assert!(checked.status.success(), "{checked:?}");
    } else {
        assert!(proofs.is_empty());
    }
}

fn field<'a>(record: &'a JsonValue, key: &str) -> &'a str {
    record.at(key).unwrap().string().unwrap()
}

fn verify_command(binary: &OsStr, bundle: &Path, journal: &Path, strict: bool) -> Output {
    let mut command = Command::new(binary);
    command
        .arg("--verify-bundle")
        .arg(bundle)
        .env_remove("RUST_ANYTHING_MODE")
        .env("RUST_ANYTHING_FALLBACK_LOG", journal);
    if strict {
        command.arg("--require-source-model");
    }
    command.output().unwrap()
}

fn forge_archived_induction_depth(bundle: &Path) {
    let config = bundle.join(CONFIG);
    let original = fs::read_to_string(&config).unwrap();
    let old_hash = sha256_hex(original.as_bytes()).unwrap();
    // An archived feasibility bound of three cannot cover a requested depth of four.
    let modified = original.replace("\"induction_depth\":1", "\"induction_depth\":4");
    assert_ne!(original, modified);
    let hash = sha256_hex(modified.as_bytes()).unwrap();
    fs::write(config, &modified).unwrap();
    let path = bundle.join("manifest.json");
    let text = fs::read_to_string(&path).unwrap();
    let mut manifest = parse(&text.replace(&old_hash, &hash)).unwrap();
    let JsonValue::Object(fields) = &mut manifest else {
        unreachable!()
    };
    let JsonValue::Array(artifacts) = fields.get_mut("artifacts").unwrap() else {
        unreachable!()
    };
    let artifact = artifacts
        .iter_mut()
        .find(|entry| field(entry, "path") == CONFIG)
        .unwrap();
    let JsonValue::Object(artifact) = artifact else {
        unreachable!()
    };
    artifact.insert(
        "size_bytes".into(),
        JsonValue::Unsigned(modified.len() as u64),
    );
    let manifest = serialize_manifest(&manifest).unwrap();
    fs::write(path, &manifest).unwrap();
    fs::write(
        bundle.join("manifest.sha256"),
        sha256_hex(manifest.as_bytes()).unwrap(),
    )
    .unwrap();
    verify_integrity(bundle).expect("the forged configuration must reach semantic validation");
}
