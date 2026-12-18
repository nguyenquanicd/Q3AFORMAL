use q3aformal_json::{JsonValue, parse};
use std::ffi::OsStr;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, Output};

struct Fixture(PathBuf);

impl Fixture {
    fn new() -> Self {
        let nonce = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let root = std::env::temp_dir().join(format!(
            "q3a-bmc-environment-{}-{nonce}",
            std::process::id()
        ));
        fs::create_dir(&root).unwrap();
        fs::write(
            root.join("project.q3a"),
            "Q3AFORMAL_PROJECT 2\ntop m\nsource systemverilog \"source.sv\"\noption profile Q3A-P0-R0.9.1\n",
        )
        .unwrap();
        Self(root)
    }

    fn write_rtl(&self, contradictory: bool) {
        let additional = if contradictory {
            "must_not_a: assume property (@(posedge clk) !a);"
        } else {
            ""
        };
        fs::write(
            self.0.join("source.sv"),
            format!(
                "module m(input logic clk, a, b);\n\
                 must_a: assume property (@(posedge clk) a);\n{additional}\n\
                 check_a: assert property (@(posedge clk) a);\n\
                 check_b: assert property (@(posedge clk) b);\n\
                 cover_a: cover property (@(posedge clk) a |=> a);\n\
                 cover_not_a: cover property (@(posedge clk) !a);\nendmodule\n"
            ),
        )
        .unwrap();
    }

    fn command(&self, binary: &OsStr) -> Command {
        let mut command = Command::new(binary);
        command
            .current_dir(&self.0)
            .env("Q3AFORMAL_REFERENCE_BINARY", self.0.join("no-fallback.exe"));
        command
    }
}

impl Drop for Fixture {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn prove(fixture: &Fixture, binary: &OsStr, property: &str, bundle: Option<&Path>) -> Output {
    let mut command = fixture.command(binary);
    command.args([
        "prove",
        "project.q3a",
        "--engine",
        "bmc",
        "--property",
        property,
        "--frames",
        "2",
    ]);
    if let Some(bundle) = bundle {
        command.arg("--bundle-dir").arg(bundle);
    }
    command.output().unwrap()
}

fn report(output: &Output) -> JsonValue {
    let stdout = String::from_utf8_lossy(&output.stdout);
    parse(&stdout).unwrap_or_else(|error| {
        panic!(
            "{error}\n{stdout}\n{}",
            String::from_utf8_lossy(&output.stderr)
        )
    })
}

fn markers(output: &[u8]) -> Vec<String> {
    String::from_utf8_lossy(output)
        .lines()
        .filter(|line| {
            [
                "Q3A_BMC_STATUS ",
                "Q3A_BMC_BOUND ",
                "Q3A_BMC_BOUNDARY_OBLIGATIONS ",
                "Q3A_BMC_VACUITY ",
                "Q3A_BMC_COVER_SCOPE ",
                "Q3A_BMC_COVER_RESULT ",
                "Q3A_BMC_COVER_WITNESS ",
                "Q3A_BMC_REPLAY ",
            ]
            .iter()
            .any(|prefix| line.starts_with(prefix))
        })
        .map(str::to_owned)
        .collect()
}

#[test]
fn direct_assumptions_match_reference_and_emit_revalidatable_evidence() {
    let fixture = Fixture::new();
    fixture.write_rtl(false);
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    for (property, expected, exit, evidence) in [
        (
            "check_a",
            "BOUNDED_PASS",
            1,
            "Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED",
        ),
        (
            "check_b",
            "BOUNDED_FAIL",
            0,
            "Q3A_BUNDLE_TRACE_REPLAY VALIDATED",
        ),
        ("cover_a", "COVERED", 0, "Q3A_BUNDLE_TRACE_REPLAY VALIDATED"),
        (
            "cover_not_a",
            "BOUNDED_COVER_MISS",
            1,
            "Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED",
        ),
    ] {
        let bundle = fixture.0.join(format!("native-{property}"));
        let output = prove(&fixture, native, property, Some(&bundle));
        let actual = report(&output);
        assert_eq!(output.status.code(), Some(exit));
        assert_eq!(actual.at("status").unwrap().string().unwrap(), expected);
        let summary = actual.at("run_configuration").unwrap();
        assert_eq!(
            summary.at("assumptions").unwrap(),
            &parse("[\"must_a\"]").unwrap()
        );
        let checked = fixture
            .command(native)
            .arg("--verify-bundle")
            .arg(&bundle)
            .output()
            .unwrap();
        assert!(
            checked.status.success(),
            "{}",
            String::from_utf8_lossy(&checked.stderr)
        );
        assert!(String::from_utf8_lossy(&checked.stdout).contains(evidence));
        if let Some(reference) = &reference {
            let reference_bundle = fixture.0.join(format!("cpp-{property}"));
            let cpp = prove(&fixture, reference, property, Some(&reference_bundle));
            assert_eq!(output.status.code(), cpp.status.code());
            assert_eq!(markers(&output.stderr), markers(&cpp.stderr));
            assert_eq!(
                actual.at("properties").unwrap(),
                report(&cpp).at("properties").unwrap()
            );
        }

        // Re-sign the altered assumption inventory without touching evidence.
        let path = bundle.join("manifest.json");
        let original = fs::read_to_string(&path).unwrap();
        let changed = original.replacen(
            "\"assumptions\": [\"must_a\"]",
            "\"assumptions\": [\"bad_assumption\"]",
            1,
        );
        assert_ne!(original, changed);
        fs::write(path, &changed).unwrap();
        let hash = q3aformal_sat::sha256_hex(changed.as_bytes()).unwrap();
        fs::write(bundle.join("manifest.sha256"), format!("{hash}\n")).unwrap();
        let rejected = fixture
            .command(native)
            .arg("--verify-bundle")
            .arg(&bundle)
            .output()
            .unwrap();
        assert!(!rejected.status.success());
        assert!(String::from_utf8_lossy(&rejected.stderr).contains("assumption"));
    }
}

#[test]
fn contradictory_assumptions_are_inconsistent_for_assert_and_cover() {
    let fixture = Fixture::new();
    fixture.write_rtl(true);
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    for property in ["check_a", "cover_a"] {
        let expected = "INCONSISTENT_MODEL_OR_ASSUMPTIONS";
        let actual = prove(&fixture, native, property, None);
        assert_eq!(actual.status.code(), Some(1));
        let summary = report(&actual);
        assert_eq!(summary.at("status").unwrap().string().unwrap(), expected);
        let properties = summary.at("properties").unwrap();
        let feasibility = properties.array().unwrap()[0]
            .at("environment_feasibility")
            .unwrap();
        assert_eq!(feasibility.at("status").unwrap().string().unwrap(), "UNSAT");
        assert!(summary.at("bundle_dir").is_err());

        let legacy = |binary: &OsStr| {
            fixture
                .command(binary)
                .args([
                    "--bmc",
                    "project.q3a",
                    "--property",
                    property,
                    "--frames",
                    "2",
                ])
                .output()
                .unwrap()
        };
        let low_level = legacy(native);
        assert!(low_level.status.success());
        assert_eq!(markers(&low_level.stdout), markers(&actual.stderr));
        if let Some(reference) = &reference {
            let cpp = prove(&fixture, reference, property, None);
            assert_eq!(actual.status.code(), cpp.status.code());
            assert_eq!(properties, report(&cpp).at("properties").unwrap());
            assert_eq!(markers(&actual.stderr), markers(&cpp.stderr));
            assert_eq!(
                markers(&low_level.stdout),
                markers(&legacy(reference).stdout)
            );
        }
    }
}

#[test]
fn temporal_assumptions_change_results_only_when_attempts_close() {
    let fixture = Fixture::new();
    let project = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("../source-manager/fixtures/bmc-temporal-assumptions/project.q3a");
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    for (property, bound, status, exit) in [
        ("p_ack", "0", "BOUNDED_FAIL", 0),
        ("p_ack", "1", "BOUNDED_PASS", 1),
        ("p_ack", "4", "BOUNDED_PASS", 1),
        ("c_q", "0", "BOUNDED_COVER_MISS", 1),
        ("c_q", "1", "COVERED", 0),
        ("c_q", "4", "COVERED", 0),
    ] {
        let run = |binary: &OsStr, label: &str| {
            let bundle = fixture.0.join(format!("{label}-{property}-{bound}"));
            let output = fixture
                .command(binary)
                .arg("prove")
                .arg(&project)
                .args([
                    "--engine",
                    "bmc",
                    "--property",
                    property,
                    "--frames",
                    bound,
                    "--bundle-dir",
                ])
                .arg(&bundle)
                .output()
                .unwrap();
            assert_eq!(
                output.status.code(),
                Some(exit),
                "{}",
                String::from_utf8_lossy(&output.stderr)
            );
            let summary = report(&output);
            assert_eq!(summary.at("status").unwrap().string().unwrap(), status);
            (bundle, output, summary)
        };
        let (bundle, actual, summary) = run(native, "rust");
        let verified = fixture
            .command(native)
            .arg("--verify-bundle")
            .arg(&bundle)
            .output()
            .unwrap();
        assert!(
            verified.status.success(),
            "{}",
            String::from_utf8_lossy(&verified.stderr)
        );
        let progress = String::from_utf8_lossy(&actual.stderr);
        assert!(progress.contains(if property == "p_ack" {
            "Q3A_BMC_BOUNDARY_OBLIGATIONS INCOMPLETE"
        } else {
            "Q3A_BMC_COVER_SCOPE BOUNDED boundary_limited=yes"
        }));
        if let Some(reference) = &reference {
            let (_, cpp, cpp_summary) = run(reference, "cpp");
            assert_eq!(
                summary.at("properties").unwrap(),
                cpp_summary.at("properties").unwrap()
            );
            assert_eq!(markers(&actual.stderr), markers(&cpp.stderr));
        }
    }
}

#[test]
fn temporal_contradiction_bundle_contains_only_the_feasibility_obligation() {
    let fixture = Fixture::new();
    fs::write(
        fixture.0.join("source.sv"),
        "module m(input logic clk, a);\n\
         must_a: assume property (@(posedge clk) a);\n\
         must_clear: assume property (@(posedge clk) a |=> !a);\n\
         check_a: assert property (@(posedge clk) a);\nendmodule\n",
    )
    .unwrap();
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    for (command, bound, expected_exit, expected_status) in [
        ("prove", "0", 1, "BOUNDED_PASS"),
        ("prove", "1", 1, "INCONSISTENT_MODEL_OR_ASSUMPTIONS"),
        ("--bmc", "1", 0, "INCONSISTENT_MODEL_OR_ASSUMPTIONS"),
    ] {
        let run = |binary: &OsStr, suffix: &str| {
            let bundle = fixture.0.join(format!("{command}-{bound}-{suffix}"));
            let mut process = fixture.command(binary);
            process.args([command, "project.q3a"]);
            if command == "prove" {
                process.args(["--engine", "bmc"]);
            }
            let output = process
                .args(["--property", "check_a", "--frames", bound, "--bundle-dir"])
                .arg(&bundle)
                .output()
                .unwrap();
            assert_eq!(
                output.status.code(),
                Some(expected_exit),
                "{}",
                String::from_utf8_lossy(&output.stderr)
            );
            let manifest =
                parse(&fs::read_to_string(bundle.join("manifest.json")).unwrap()).unwrap();
            assert_eq!(
                manifest
                    .at("result")
                    .unwrap()
                    .at("status")
                    .unwrap()
                    .string()
                    .unwrap(),
                expected_status
            );
            (bundle, manifest)
        };
        let (bundle, manifest) = run(native, "rust");
        let queries = manifest.at("queries").unwrap().array().unwrap();
        assert_eq!(queries.len(), 1);
        if bound == "1" {
            assert_eq!(
                queries[0].at("kind").unwrap().string().unwrap(),
                "model-feasibility"
            );
            assert!(bundle.join("queries/check_a.feasibility.cnf").is_file());
            assert!(!bundle.join("queries/check_a.cnf").exists());
        }
        if let Some(reference) = &reference {
            let (_, cpp) = run(reference, "cpp");
            let fields = ["status", "bound", "vacuity", "boundary_obligations"];
            for field in fields {
                assert_eq!(
                    manifest.at("result").unwrap().at(field).unwrap(),
                    cpp.at("result").unwrap().at(field).unwrap(),
                );
            }
        }
        let verify = || {
            fixture
                .command(native)
                .arg("--verify-bundle")
                .arg(&bundle)
                .output()
                .unwrap()
        };
        let accepted = verify();
        assert!(
            accepted.status.success(),
            "{}",
            String::from_utf8_lossy(&accepted.stderr)
        );
        assert!(
            String::from_utf8_lossy(&accepted.stdout).contains("Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED")
        );
        if bound == "1" {
            let path = bundle.join("manifest.json");
            let original = fs::read_to_string(&path).unwrap();
            let forged = original.replacen(
                "\"kind\":\"model-feasibility\"",
                "\"kind\":\"assertion\"",
                1,
            );
            assert_ne!(original, forged);
            let hash = q3aformal_sat::sha256_hex(forged.as_bytes()).unwrap();
            fs::write(path, forged).unwrap();
            fs::write(bundle.join("manifest.sha256"), format!("{hash}\n")).unwrap();
            let denied = verify();
            assert!(!denied.status.success());
            assert!(String::from_utf8_lossy(&denied.stderr).contains("query metadata"));
        }
    }
}

#[test]
fn state_and_driven_assumptions_follow_the_rtl_pipeline() {
    let fixture = Fixture::new();
    fs::write(
        fixture.0.join("source.sv"),
        "module m(input logic clk, req, block_req);\n\
         logic q;\n\
         always_ff @(posedge clk) q <= req;\n\
         wire permit;\n\
         assign permit = !block_req && q;\n\
         a_state: assume property (@(posedge clk) q);\n\
         a_driver: assume property (@(posedge clk) permit |=> req);\n\
         p_req: assert property (@(posedge clk) req);\n\
         p_q: assert property (@(posedge clk) q);\n\
         p_block: assert property (@(posedge clk) !block_req);\n\
         c_permit: cover property (@(posedge clk) permit ##2 q);\nendmodule\n",
    )
    .unwrap();
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let lower = |binary: &OsStr| {
        let output = fixture
            .command(binary)
            .args(["--lower-project", "project.q3a"])
            .output()
            .unwrap();
        assert!(
            output.status.success(),
            "{}",
            String::from_utf8_lossy(&output.stderr)
        );
        output.stdout
    };
    let tir = lower(native);
    if let Some(reference) = &reference {
        assert_eq!(tir, lower(reference));
    }
    for arguments in [
        &["properties", "project.q3a", "--json"][..],
        &["properties", "project.q3a"],
        &["--elaborate-project", "project.q3a", "--json"],
        &["--elaborate-project", "project.q3a"],
    ] {
        let inspect = |binary: &OsStr| {
            let output = fixture.command(binary).args(arguments).output().unwrap();
            assert!(
                output.status.success(),
                "{arguments:?}: {}",
                String::from_utf8_lossy(&output.stderr)
            );
            output.stdout
        };
        let actual = inspect(native);
        if let Some(reference) = &reference {
            assert_eq!(actual, inspect(reference), "{arguments:?}");
        }
    }
    let packed = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("../source-manager/fixtures/lower-vector-copy/project.q3a");
    let report_packed = |binary: &OsStr| {
        let output = fixture
            .command(binary)
            .arg("--elaborate-project")
            .arg(&packed)
            .output()
            .unwrap();
        assert!(
            output.status.success(),
            "{}",
            String::from_utf8_lossy(&output.stderr)
        );
        output.stdout
    };
    let packed_report = report_packed(native);
    if let Some(reference) = &reference {
        assert_eq!(packed_report, report_packed(reference));
    }
    let parsed =
        q3aformal_model::parse_tir_model_for_replay(std::str::from_utf8(&tir).unwrap()).unwrap();
    assert!(
        parsed
            .properties
            .iter()
            .any(|item| item.name == "a_driver" && item.kind == "assume")
    );

    for (property, status, exit) in [
        ("p_req", "BOUNDED_FAIL", 0),
        ("p_q", "BOUNDED_PASS", 1),
        ("p_block", "BOUNDED_FAIL", 0),
        ("c_permit", "COVERED", 0),
    ] {
        let name = format!("state-{property}");
        let output = prove(&fixture, native, property, Some(Path::new(&name)));
        assert_eq!(
            output.status.code(),
            Some(exit),
            "{}",
            String::from_utf8_lossy(&output.stderr)
        );
        let actual = report(&output);
        assert_eq!(actual.at("status").unwrap().string().unwrap(), status);
        let bundle = fixture.0.join(&name);
        assert_eq!(
            Path::new(actual.at("bundle_dir").unwrap().string().unwrap()),
            bundle
        );
        let verified = fixture
            .command(native)
            .arg("--verify-bundle")
            .arg(&bundle)
            .output()
            .unwrap();
        assert!(
            verified.status.success(),
            "{}",
            String::from_utf8_lossy(&verified.stderr)
        );
        if let Some(reference) = &reference {
            let cpp_name = format!("cpp-{property}");
            let cpp = prove(&fixture, reference, property, Some(Path::new(&cpp_name)));
            assert_eq!(output.status.code(), cpp.status.code());
            assert_eq!(
                actual.at("properties").unwrap(),
                report(&cpp).at("properties").unwrap()
            );
            assert_eq!(markers(&output.stderr), markers(&cpp.stderr));
        }
    }
}

#[test]
fn legacy_contradiction_bundle_reports_regenerated_drat() {
    let Some(reference) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") else {
        return;
    };
    let fixture = Fixture::new();
    fs::write(
        fixture.0.join("project.q3a"),
        "Q3AFORMAL_PROJECT 2\ntop m\nsource systemverilog \"source.sv\"\ninitial q 0\noption profile Q3A-P0-R0.9.1\n",
    ).unwrap();
    fs::write(
        fixture.0.join("source.sv"),
        "module m(input logic clk, a, b);\n\
         logic q; always_ff @(posedge clk) q <= a;\n\
         q_high: assume property (@(posedge clk) q);\n\
         p_a: assert property (@(posedge clk) a);\nendmodule\n",
    )
    .unwrap();
    let bundle = fixture.0.join("legacy-contradiction");
    let archived = fixture
        .command(&reference)
        .args([
            "--bmc",
            "project.q3a",
            "--property",
            "p_a",
            "--frames",
            "0",
            "--bundle-dir",
        ])
        .arg(&bundle)
        .output()
        .unwrap();
    assert!(
        archived.status.success(),
        "{}",
        String::from_utf8_lossy(&archived.stderr)
    );
    assert!(!bundle.join("properties/p_a/property.q3adrat").exists());

    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let checked = fixture
        .command(native)
        .arg("--verify-bundle")
        .arg(bundle)
        .output()
        .unwrap();
    let stdout = String::from_utf8_lossy(&checked.stdout);
    assert!(
        checked.status.success(),
        "{stdout}\n{}",
        String::from_utf8_lossy(&checked.stderr)
    );
    assert!(stdout.contains("Q3A_BUNDLE_DRAT_REGENERATED ACCEPTED"));
}
