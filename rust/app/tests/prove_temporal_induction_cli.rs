use q3aformal_json::{JsonValue, parse};
use std::ffi::OsStr;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

#[derive(Clone, Copy)]
enum Obligation {
    Proof,
    Witness(u64),
}

struct Case<'a> {
    manifest: &'a Path,
    property: &'a str,
    depth: u64,
    horizon: u64,
    status: &'a str,
    activated: bool,
    base: Obligation,
    step: Obligation,
}

#[test]
fn temporal_induction_reports_attempt_starts_and_matches_frozen_reference() {
    use Obligation::{Proof, Witness};

    let scratch = tempfile::tempdir().unwrap();
    let root = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let fixtures = root.join("../source-manager/fixtures");
    let hierarchy = fixtures.join("lower-hierarchy-fixed-temporal/project.q3a");
    let history = fixtures.join("lower-history-implication/project.q3a");
    let repetition = scratch.path().join("repetition.q3a");
    fs::write(
        &repetition,
        "Q3AFORMAL_PROJECT 2\ntop dut\nsource systemverilog \"dut.sv\"\noption profile Q3A-P0-R0.9.1\n",
    )
    .unwrap();
    fs::write(
        scratch.path().join("dut.sv"),
        concat!(
            "module dut(input logic clk, a);\n",
            "  p_all: assert property (@(posedge clk) a[*1:3] |-> a);\n",
            "  p_next: assert property (@(posedge clk) a[*1:3] |=> a);\n",
            "endmodule\n",
        ),
    )
    .unwrap();
    let journal = scratch.path().join("fallback.log");
    let rust = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let cases = [
        Case {
            manifest: &hierarchy,
            property: "p_inactive",
            depth: 1,
            horizon: 2,
            status: "PROVEN",
            activated: false,
            base: Proof,
            step: Proof,
        },
        Case {
            manifest: &history,
            property: "p_ante",
            depth: 1,
            horizon: 0,
            status: "NOT_1_INDUCTIVE",
            activated: false,
            base: Proof,
            step: Witness(1),
        },
        Case {
            manifest: &history,
            property: "p_ante",
            depth: 2,
            horizon: 0,
            status: "NOT_2_INDUCTIVE",
            activated: true,
            base: Proof,
            step: Witness(2),
        },
        Case {
            manifest: &history,
            property: "p_delayed",
            depth: 2,
            horizon: 3,
            status: "FAIL",
            activated: true,
            base: Witness(1),
            step: Witness(2),
        },
        Case {
            manifest: &repetition,
            property: "p_all",
            depth: 1,
            horizon: 2,
            status: "PROVEN",
            activated: true,
            base: Proof,
            step: Proof,
        },
        Case {
            manifest: &repetition,
            property: "p_next",
            depth: 1,
            horizon: 3,
            status: "FAIL",
            activated: true,
            base: Witness(0),
            step: Witness(1),
        },
    ];

    for case in &cases {
        let run = |program: &OsStr, engine: &str| {
            let prefix = scratch
                .path()
                .join(format!("{engine}-{}-{}", case.property, case.depth));
            let output = Command::new(program)
                .current_dir(scratch.path())
                .arg("prove")
                .arg(case.manifest)
                .args(["--engine", "induction", "--property", case.property, "--k"])
                .arg(case.depth.to_string())
                .arg("--output-prefix")
                .arg(&prefix)
                .env_remove("RUST_ANYTHING_MODE")
                .env("RUST_ANYTHING_FALLBACK_LOG", &journal)
                .output()
                .unwrap();
            let diagnostic = String::from_utf8_lossy(&output.stderr);
            let stdout = String::from_utf8(output.stdout).unwrap();
            let should_return_inconclusive = case.status.starts_with("NOT_");
            assert_eq!(
                output.status.code(),
                Some(i32::from(should_return_inconclusive)),
                "{}: {stdout}\n{diagnostic}",
                case.property,
            );
            let report = parse(stdout.trim()).unwrap();
            assert_eq!(report.at("status").unwrap().string().unwrap(), case.status);
            let property = &report.at("properties").unwrap().array().unwrap()[0];
            let vacuity = property.at("vacuity").unwrap();
            let feasibility = property.at("environment_feasibility").unwrap();
            assert_eq!(
                feasibility.at("bound").unwrap().number().unwrap(),
                case.depth + case.horizon
            );
            assert_eq!(
                vacuity.at("bound").unwrap().number().unwrap(),
                case.depth + case.horizon
            );
            assert_eq!(
                vacuity.at("activation").unwrap().string().unwrap(),
                if case.activated {
                    "REACHED"
                } else {
                    "NOT_REACHED"
                },
            );
            assert_eq!(
                vacuity
                    .at("boundary_obligations")
                    .unwrap()
                    .string()
                    .unwrap(),
                if case.horizon == 0 {
                    "COMPLETE"
                } else {
                    "INCOMPLETE"
                },
            );
            assert!(
                diagnostic.contains("Q3A_INDUCTION_SCOPE GENERATED_TIR_MODEL")
                    || should_return_inconclusive,
                "{diagnostic}"
            );
            let model_hash = diagnostic
                .lines()
                .find_map(|line| line.strip_prefix("Q3A_INDUCTION_MODEL_SHA256 "))
                .unwrap();
            for (phase, obligation) in [("base", case.base), ("step", case.step)] {
                match obligation {
                    Proof => {
                        assert!(
                            diagnostic
                                .contains(&format!("Q3A_INDUCTION_OBLIGATION {phase} CHECKED")),
                            "{diagnostic}"
                        );
                        let artifact = prefix.with_extension(format!("{phase}.q3adrat"));
                        let proof = fs::read_to_string(&artifact).unwrap();
                        let query_kind = proof
                            .lines()
                            .find_map(|line| line.strip_prefix("query_kind "))
                            .unwrap();
                        let checked = Command::new(env!("CARGO_BIN_EXE_q3aformal-proofcheck"))
                            .arg("--check-drat")
                            .arg(prefix.with_extension(format!("{phase}.cnf")))
                            .arg(artifact)
                            .args(["--model-sha256", model_hash, "--query-kind", query_kind])
                            .output()
                            .unwrap();
                        assert!(
                            checked.status.success(),
                            "{engine} {} {phase}: {checked:?}",
                            case.property
                        );
                    }
                    Witness(start) => {
                        assert!(
                            diagnostic.lines().any(|line| line
                                == format!("Q3A_INDUCTION_REPLAY {phase} VALIDATED frame={start}")),
                            "{diagnostic}"
                        );
                        let witness = fs::read_to_string(
                            prefix.with_extension(format!("{phase}.witness.txt")),
                        )
                        .unwrap();
                        assert!(witness.lines().any(|line| line
                            == format!("property {} frame={start} value=FALSE", case.property)));
                        let frame_count = witness
                            .lines()
                            .filter(|line| line.starts_with("frame "))
                            .count();
                        assert_eq!(
                            frame_count as u64,
                            case.depth + case.horizon + u64::from(phase == "step")
                        );
                    }
                }
            }
            (property.clone(), model_hash.to_owned())
        };
        let native: (JsonValue, String) = run(rust, "native");
        if let Some(reference) = &reference {
            assert_eq!(
                native,
                run(reference, "cpp"),
                "{} at k={}",
                case.property,
                case.depth
            );
        }
    }
    assert_eq!(fs::read_to_string(&journal).unwrap(), "");
}
