use std::fs;
use std::process::Command;

#[test]
fn indexed_witness_debug_matches_reference_html_without_delegation() {
    let directory = tempfile::tempdir().unwrap();
    let root = directory.path();
    fs::write(
        root.join("project.q3a"),
        "Q3AFORMAL_PROJECT 2\ntop top\nsource systemverilog \"source.sv\"\noption profile Q3A-P0-R0.9.1\n",
    ).unwrap();
    fs::write(root.join("source.sv"),
        "module top(input logic clk, req);\n // Escape </script> and a & b\n p_hit: cover property (@(posedge clk) 1'b1 ##40 req);\n p_fail: assert property (@(posedge clk) req);\nendmodule\n"
    ).unwrap();
    let journal = root.join("fallback.log");
    let binary = env!("CARGO_BIN_EXE_q3aformal-sourcecheck");
    let run = |args: &[&str]| {
        Command::new(binary)
            .args(args)
            .current_dir(root)
            .env_remove("Q3A_MEMORY_LIMIT_MIB")
            .env_remove("Q3A_MEMORY_RESERVE_MIB")
            .env_remove("RUST_ANYTHING_MODE")
            .env("RUST_ANYTHING_FALLBACK_LOG", &journal)
            .output()
            .unwrap()
    };
    let created = run(&[
        "--bmc",
        "project.q3a",
        "--property",
        "p_hit",
        "--frames",
        "42",
        "--bundle-dir",
        "evidence",
    ]);
    assert!(
        created.status.success(),
        "{}",
        String::from_utf8_lossy(&created.stderr)
    );
    let failed = run(&[
        "prove",
        "project.q3a",
        "--engine",
        "bmc",
        "--property",
        "p_fail",
        "--frames",
        "3",
        "--bundle-dir",
        "failure",
    ]);
    assert!(
        failed.status.success(),
        "{}",
        String::from_utf8_lossy(&failed.stderr)
    );
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let frozen = |args: &[&str]| {
        Command::new(reference.as_ref().unwrap())
            .args(args)
            .current_dir(root)
            .env_remove("Q3A_MEMORY_LIMIT_MIB")
            .env_remove("Q3A_MEMORY_RESERVE_MIB")
            .output()
            .unwrap()
    };
    for (bundle, expected) in [
        (
            "evidence",
            r#""candidate_frame":40,"frame_count":43,"first":11,"last":42"#,
        ),
        ("failure", r#""frame_count":4,"first":0,"last":3"#),
    ] {
        let args = ["debug", bundle];
        let actual = run(&args);
        assert!(
            actual.status.success(),
            "{}",
            String::from_utf8_lossy(&actual.stderr)
        );
        let page = String::from_utf8_lossy(&actual.stdout);
        assert!(page.contains(expected));
        assert!(page.contains(r#"\u003c/script\u003e and a \u0026 b"#));
        if reference.is_some() {
            let expected = frozen(&args);
            assert!(
                expected.status.success(),
                "{}",
                String::from_utf8_lossy(&expected.stderr)
            );
            let first_difference = actual
                .stdout
                .iter()
                .zip(&expected.stdout)
                .position(|(a, b)| a != b)
                .unwrap_or_else(|| actual.stdout.len().min(expected.stdout.len()));
            assert!(
                actual.stdout == expected.stdout,
                "HTML differs from byte {first_difference}, actual: {:?} expected: {:?}",
                String::from_utf8_lossy(
                    &actual.stdout
                        [first_difference..actual.stdout.len().min(first_difference + 120)]
                ),
                String::from_utf8_lossy(
                    &expected.stdout
                        [first_difference..expected.stdout.len().min(first_difference + 120)]
                )
            );
        }
    }
    assert!(fs::read_to_string(&journal).unwrap().is_empty());
    if reference.is_some() {
        let options = ["debug", "evidence", "--group", "Debug selection", "req"];
        let actual = run(&options);
        let expected = frozen(&options);
        assert!(expected.status.success());
        assert_eq!(actual, expected);
        assert!(
            fs::read_to_string(journal)
                .unwrap()
                .starts_with("debug evidence --group")
        );
    }
}
