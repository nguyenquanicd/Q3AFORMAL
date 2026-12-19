use q3aformal_json::parse;
use std::ffi::OsStr;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

#[derive(Clone, Copy)]
enum Outcome {
    Checked,
    Witness(u64),
}

struct Case<'a> {
    manifest: &'a Path,
    property: &'a str,
    depth: u64,
    bound: u64,
    status: &'a str,
    activation: &'a str,
    complete: bool,
    obligations: Option<(Outcome, Outcome)>,
}

#[test]
fn induction_constrains_assumptions_on_their_qualified_prefix() {
    use Outcome::{Checked, Witness};

    let scratch = tempfile::tempdir().unwrap();
    let history = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("../source-manager/fixtures/lower-history-assumptions");
    let hierarchy = history.join("hierarchy.q3a");
    let direct = history.join("direct.q3a");
    let implication = history.join("implication.q3a");
    let scope = scratch.path().join("scope.q3a");
    let tail = scratch.path().join("tail.q3a");
    for (module, clauses) in [
        (
            "scope",
            concat!(
                "a_pin: assume property (@(posedge clk) a);\n",
                "a_long: assume property (@(posedge clk) a ##3 a);\n",
                "p_blocked: assert property (@(posedge clk) !a |-> b);\n",
                "p_free: assert property (@(posedge clk) b);\n",
            ),
        ),
        (
            "tail",
            concat!(
                "a_tail: assume property (@(posedge clk) a[*1:2] |-> b);\n",
                "p_match: assert property (@(posedge clk) a |-> b);\n",
            ),
        ),
    ] {
        fs::write(
            scratch.path().join(format!("{module}.q3a")),
            format!(
                "Q3AFORMAL_PROJECT 2\ntop {module}\nsource systemverilog \"{module}.sv\"\noption profile Q3A-P0-R0.9.1\n"
            ),
        )
        .unwrap();
        fs::write(
            scratch.path().join(format!("{module}.sv")),
            format!("module {module}(input logic clk, a, b);\n{clauses}endmodule\n"),
        )
        .unwrap();
    }
    let cases = [
        Case {
            manifest: &hierarchy,
            property: "p_link",
            depth: 1,
            bound: 2,
            status: "PROVEN",
            activation: "REACHED",
            complete: false,
            obligations: Some((Checked, Checked)),
        },
        Case {
            manifest: &direct,
            property: "p_false",
            depth: 1,
            bound: 1,
            status: "FAIL",
            activation: "REACHED",
            complete: true,
            obligations: Some((Witness(0), Checked)),
        },
        Case {
            manifest: &direct,
            property: "p_false",
            depth: 2,
            bound: 2,
            status: "INCONSISTENT_MODEL_OR_ASSUMPTIONS",
            activation: "NOT_CHECKED",
            complete: true,
            obligations: None,
        },
        Case {
            manifest: &implication,
            property: "p_false",
            depth: 2,
            bound: 2,
            status: "INCONSISTENT_MODEL_OR_ASSUMPTIONS",
            activation: "NOT_CHECKED",
            complete: false,
            obligations: None,
        },
        Case {
            manifest: &scope,
            property: "p_blocked",
            depth: 1,
            bound: 3,
            status: "PROVEN",
            activation: "NOT_REACHED",
            complete: false,
            obligations: Some((Checked, Checked)),
        },
        Case {
            manifest: &scope,
            property: "p_free",
            depth: 1,
            bound: 3,
            status: "FAIL",
            activation: "REACHED",
            complete: false,
            obligations: Some((Witness(0), Witness(1))),
        },
        Case {
            manifest: &tail,
            property: "p_match",
            depth: 1,
            bound: 1,
            status: "FAIL",
            activation: "REACHED",
            complete: false,
            obligations: Some((Witness(0), Witness(1))),
        },
    ];
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let fallback = scratch.path().join("fallback.log");
    for (index, case) in cases.iter().enumerate() {
        let run = |binary: &OsStr, tag: &str| {
            let prefix = scratch.path().join(format!("{tag}-{index}"));
            let output = Command::new(binary)
                .current_dir(scratch.path())
                .arg("prove")
                .arg(case.manifest)
                .args(["--engine", "induction", "--property", case.property, "--k"])
                .arg(case.depth.to_string())
                .arg("--output-prefix")
                .arg(&prefix)
                .env_remove("RUST_ANYTHING_MODE")
                .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
                .output()
                .unwrap();
            let stdout = String::from_utf8(output.stdout).unwrap();
            let stderr = String::from_utf8_lossy(&output.stderr);
            let feasible = case.obligations.is_some();
            assert_eq!(
                output.status.code(),
                Some(i32::from(!feasible)),
                "{stdout}\n{stderr}"
            );
            let report = parse(stdout.trim()).unwrap();
            assert_eq!(report.at("status").unwrap().string().unwrap(), case.status);
            let property = &report.at("properties").unwrap().array().unwrap()[0];
            let environment = property.at("environment_feasibility").unwrap();
            assert_eq!(
                environment.at("status").unwrap().string().unwrap(),
                if feasible { "SAT" } else { "UNSAT" }
            );
            assert_eq!(
                environment.at("bound").unwrap().number().unwrap(),
                case.bound
            );
            let vacuity = property.at("vacuity").unwrap();
            assert_eq!(
                vacuity.at("activation").unwrap().string().unwrap(),
                case.activation
            );
            assert_eq!(vacuity.at("bound").unwrap().number().unwrap(), case.bound);
            assert_eq!(
                vacuity
                    .at("boundary_obligations")
                    .unwrap()
                    .string()
                    .unwrap(),
                if case.complete {
                    "COMPLETE"
                } else {
                    "INCOMPLETE"
                }
            );
            let model_hash = case.obligations.map(|(base, step)| {
                let model_hash = field(&stderr, "Q3A_INDUCTION_MODEL_SHA256 ").unwrap();
                check_obligation(&prefix, "base", base, case.property, model_hash, &stderr);
                check_obligation(&prefix, "step", step, case.property, model_hash, &stderr);
                model_hash.to_owned()
            });
            if !feasible {
                assert!(!prefix.with_extension("base.cnf").exists());
                assert!(!prefix.with_extension("step.cnf").exists());
                if tag == "native" {
                    let model_hash = field(&stderr, "Q3A_INDUCTION_MODEL_SHA256 ").unwrap();
                    check_obligation(
                        &prefix,
                        "initial",
                        Checked,
                        case.property,
                        model_hash,
                        &stderr,
                    );
                }
            }
            let assumptions = report
                .at("run_configuration")
                .unwrap()
                .at("assumptions")
                .unwrap();
            (property.clone(), model_hash, assumptions.clone())
        };
        let actual = run(native, "native");
        if let Some(reference) = &reference {
            assert_eq!(
                actual,
                run(reference, "cpp"),
                "case {index}, {}",
                case.property
            );
        }
    }
    // The same assumption also has a shorter match which fits in BMC's tail.
    let bmc = Command::new(native)
        .current_dir(scratch.path())
        .arg("--bmc")
        .arg(&tail)
        .args(["--property", "p_match", "--frames", "1"])
        .env_remove("RUST_ANYTHING_MODE")
        .env("RUST_ANYTHING_FALLBACK_LOG", &fallback)
        .output()
        .unwrap();
    assert!(bmc.status.success(), "{bmc:?}");
    assert!(
        String::from_utf8_lossy(&bmc.stdout)
            .lines()
            .any(|line| line == "Q3A_BMC_STATUS BOUNDED_PASS"),
        "{bmc:?}"
    );
    assert_eq!(fs::read_to_string(&fallback).unwrap(), "");
}

fn check_obligation(
    prefix: &Path,
    phase: &str,
    outcome: Outcome,
    property: &str,
    model_hash: &str,
    diagnostic: &str,
) {
    let query = prefix.with_extension(format!("{phase}.cnf"));
    match outcome {
        Outcome::Checked => {
            let label = if phase == "initial" {
                "initial-feasibility"
            } else {
                phase
            };
            assert!(
                diagnostic.contains(&format!("Q3A_INDUCTION_OBLIGATION {label} CHECKED")),
                "{diagnostic}"
            );
            let artifact = prefix.with_extension(format!("{phase}.q3adrat"));
            let text = fs::read_to_string(&artifact).unwrap();
            let query_kind = field(&text, "query_kind ").unwrap();
            let checked = Command::new(env!("CARGO_BIN_EXE_q3aformal-proofcheck"))
                .arg("--check-drat")
                .arg(query)
                .arg(artifact)
                .args(["--model-sha256", model_hash, "--query-kind", query_kind])
                .output()
                .unwrap();
            assert!(checked.status.success(), "{phase} {property}: {checked:?}");
        }
        Outcome::Witness(start) => {
            assert!(
                diagnostic
                    .lines()
                    .any(|line| line
                        == format!("Q3A_INDUCTION_REPLAY {phase} VALIDATED frame={start}")),
                "{diagnostic}"
            );
            let text =
                fs::read_to_string(prefix.with_extension(format!("{phase}.witness.txt"))).unwrap();
            let query_hash = q3aformal_sat::sha256_hex(&fs::read(query).unwrap()).unwrap();
            assert_eq!(field(&text, "query_sha256 "), Some(query_hash.as_str()));
            assert!(
                text.lines()
                    .any(|line| line == format!("property {property} frame={start} value=FALSE"))
            );
        }
    }
}

fn field<'a>(text: &'a str, prefix: &str) -> Option<&'a str> {
    text.lines().find_map(|line| line.strip_prefix(prefix))
}
