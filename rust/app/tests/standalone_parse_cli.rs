use std::ffi::OsStr;
use std::fs;
use std::path::Path;
use std::process::{Command, Output};
use std::time::{SystemTime, UNIX_EPOCH};

fn parse(binary: &OsStr, source: &Path, journal: &Path) -> Output {
    Command::new(binary)
        .arg("--parse")
        .arg(source)
        .env_remove("RUST_ANYTHING_MODE")
        .env("RUST_ANYTHING_FALLBACK_LOG", journal)
        .output()
        .unwrap()
}

#[test]
fn standalone_parse_matches_reference_and_keeps_unqualified_inputs_on_fallback() {
    let nonce = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let root = std::env::temp_dir().join(format!(
        "q3a-standalone-parse-{}-{nonce}",
        std::process::id()
    ));
    fs::create_dir(&root).unwrap();
    struct Cleanup<'a>(&'a Path);
    impl Drop for Cleanup<'_> {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(self.0);
        }
    }
    let _cleanup = Cleanup(&root);
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let journal = root.join("fallback.log");
    let sample = root.join("sample file.sv");
    let missing = root.join("missing.sv");
    let missing_output = parse(native, &missing, &journal);
    assert_eq!(missing_output.status.code(), Some(1));
    assert!(
        String::from_utf8_lossy(&missing_output.stderr)
            .contains("Q3A_PARSE_ERROR cannot open input source")
    );
    assert!(fs::read_to_string(&journal).unwrap().is_empty());
    if let Some(reference) = &reference {
        let expected = parse(reference, &missing, &journal);
        assert_eq!(expected.status.code(), missing_output.status.code());
        assert_eq!(expected.stdout, missing_output.stdout);
        assert_eq!(expected.stderr, missing_output.stderr);
    }
    let cases = [
        (
            "  module leaf(input logic a, output logic z); assign z=a; endmodule\n\
             module top(input logic clk, a, output logic q);\n\
             always_ff @(posedge clk) q <= a;\n\
             check_q: assert property (@(posedge clk) q);\n\
             endmodule\n",
            true,
            0,
            "Q3A_SYNTAX_OK \"sample file.sv\" modules=2",
        ),
        ("module m; /* unclosed", true, 1, "Q3A_LEX_ERROR"),
        (
            "module m(x, y); input x; endmodule",
            false,
            1,
            "missing direction declaration for non-ANSI port",
        ),
        (
            "unexpected module m; endmodule",
            false,
            1,
            "Q3A_PARSE_ERROR",
        ),
        (
            "module m(input logic clk,a); property p; @(posedge clk) a; endproperty\n\
             assert property (p); endmodule",
            false,
            0,
            "property_declarations=1 property_checks=1",
        ),
    ];
    for (source, native_expected, status, marker) in cases {
        if !native_expected && reference.is_none() {
            continue;
        }
        fs::write(&sample, source).unwrap();
        fs::write(&journal, "").unwrap();
        let output = parse(native, &sample, &journal);
        assert_eq!(
            output.status.code(),
            Some(status),
            "{}",
            String::from_utf8_lossy(&output.stderr)
        );
        let channel = if status == 0 {
            &output.stdout
        } else {
            &output.stderr
        };
        assert!(String::from_utf8_lossy(channel).contains(marker));
        assert_eq!(
            fs::read_to_string(&journal).unwrap().is_empty(),
            native_expected
        );
        if let Some(reference) = &reference {
            let expected = parse(reference, &sample, &journal);
            assert_eq!(expected.status.code(), output.status.code());
            assert_eq!(expected.stdout, output.stdout);
            assert_eq!(expected.stderr, output.stderr);
        }
    }
}
