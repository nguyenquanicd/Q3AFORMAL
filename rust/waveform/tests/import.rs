use q3aformal_waveform::{VcdTrace, import_vcd, load_vcd};
use std::io::{BufReader, Cursor, ErrorKind};
use std::path::Path;
use std::sync::Arc;

const FIXTURE: &str = include_str!("fixtures/external.vcd.txt");

#[test]
fn preserves_hierarchy_aliases_widths_events_and_sparse_timestamps() {
    let trace = import_vcd(BufReader::with_capacity(3, Cursor::new(FIXTURE))).unwrap();
    assert_eq!(trace.timescale, "10ps");
    assert_eq!(trace.signals.len(), 5);
    assert_eq!(trace.signals[0].scope, ["top.fixt"]);
    assert_eq!(trace.signals[0].range, "[5]");
    assert_eq!(trace.signals[1].scope, ["top.fixt", "u_data"]);
    assert_eq!(trace.signals[1].name, "bus.data");
    assert_eq!(trace.signals[1].range, "[-1:-4]");
    assert_eq!(trace.signals[2].kind, "reg");
    assert_eq!(trace.signals[3].width, 70);
    assert_eq!(trace.signals[4].kind, "event");
    assert!(trace.four_state);
    assert_eq!(
        trace
            .samples
            .iter()
            .map(|sample| sample.timestamp)
            .collect::<Vec<_>>(),
        [0, 3, 9, 12, 20]
    );
    let initial = &trace.samples[0].changes;
    assert_eq!(initial[1].signal, 1);
    assert_eq!(initial[2].signal, 2);
    assert_eq!(&*initial[1].bits, "xxxx");
    assert!(Arc::ptr_eq(&initial[1].bits, &initial[2].bits));
    assert_eq!(&*initial[3].bits, format!("{}1", "0".repeat(69)));
    let changed = &trace.samples[1].changes;
    assert_eq!(&*changed[0].bits, "0001");
    assert_eq!(&*changed[2].bits, "z".repeat(70));
    assert!(trace.samples[2].changes.is_empty());
    assert_eq!(&*trace.samples[3].changes[1].bits, "zzz1");
}

#[test]
fn accepts_late_first_timestamp_and_tracks_declarations_without_expanding_values() {
    let trace = import_vcd(Cursor::new(format!("{HEADER}\x0b#49000\n#50000\n1!"))).unwrap();
    assert_eq!(trace.samples[0].timestamp, 49_000);
    assert!(trace.samples[0].changes.is_empty());
    assert_eq!(trace.samples[1].timestamp, 50_000);
    assert!(!trace.four_state);
}

#[test]
fn rejects_non_file_paths_before_parsing() {
    let directory = Path::new(env!("CARGO_MANIFEST_DIR")).join("tests/fixtures");
    assert_eq!(
        load_vcd(directory).unwrap_err().kind(),
        ErrorKind::InvalidInput
    );
}

const HEADER: &str = "$timescale 1ns $end\n$scope module t $end\n$var wire 1 ! a $end\n$upscope $end\n$enddefinitions $end";

#[test]
fn rejects_invalid_width_alias_scope_and_trace_data() {
    let nested = "$scope module x $end\n".repeat(129);
    for input in [
        format!("{HEADER}\n#9\n#8"),
        format!("{HEADER}\n#18446744073709551616"),
        format!("{HEADER}\n#1\n0?"),
        format!("{HEADER}\n#1\nb111 !"),
        format!("{HEADER}\n#1\n2!"),
        format!("{HEADER}\n#1\n$dumpvars\n#2\n$end"),
        format!("{HEADER}\n$dumpvars"),
        format!("{HEADER}\n{}", "x".repeat(65_537)),
        format!("{HEADER}\n$comment café $end\n#0"),
        HEADER.to_owned(),
        format!("{nested}{HEADER}"),
        HEADER.replace(
            "$var wire 1 ! a $end",
            "$var wire 1 ! a $end $var wire 2 ! alias $end",
        ),
        HEADER.replace(
            "$var wire 1 ! a $end",
            "$var wire 1 ! a $end $var event 1 ! alias $end",
        ),
        HEADER.replace(
            "$var wire 1 ! a $end",
            "$var wire 1 ! a $end $var wire 1 ~ a $end",
        ),
        HEADER.replace("$var wire 1 ! a $end", "$var wire 2 ! a [2:0] $end"),
        HEADER.replace("$var wire 1 ! a $end", "$var real 1 ! a $end"),
    ] {
        let result = import_vcd(Cursor::new(input));
        assert_eq!(result.unwrap_err().kind(), ErrorKind::InvalidData);
    }
}

#[test]
fn matches_live_cpp_ordinary_display_schema_when_reference_is_available() {
    let Some(executable) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") else {
        return;
    };
    for file in ["external.vcd.txt", "bounded.reference.txt"] {
        let fixture = Path::new(env!("CARGO_MANIFEST_DIR"))
            .join("tests/fixtures")
            .join(file);
        let output = std::process::Command::new(&executable)
            .args(["trace", "import-vcd"])
            .arg(&fixture)
            .output()
            .unwrap();
        assert!(
            output.status.success(),
            "{}",
            String::from_utf8_lossy(&output.stderr)
        );
        let oracle = q3aformal_json::parse(std::str::from_utf8(&output.stdout).unwrap()).unwrap();
        assert_matches_display_json(&load_vcd(&fixture).unwrap(), &oracle);
    }
}

fn assert_matches_display_json(trace: &VcdTrace, oracle: &q3aformal_json::JsonValue) {
    assert_eq!(
        oracle.at("schema").unwrap().string().unwrap(),
        "Q3A-VCD-IMPORT-1"
    );
    assert_eq!(
        oracle.at("provenance").unwrap().string().unwrap(),
        "external-non-formal"
    );
    assert!(!oracle.at("formal_evidence").unwrap().boolean().unwrap());
    assert_eq!(
        oracle.at("timescale").unwrap().string().unwrap(),
        trace.timescale
    );
    assert_eq!(
        oracle.at("four_state").unwrap().boolean().unwrap(),
        trace.four_state
    );
    let signals = oracle.at("signals").unwrap().array().unwrap();
    assert_eq!(signals.len(), trace.signals.len());
    for (index, (expected, actual)) in signals.iter().zip(&trace.signals).enumerate() {
        let scope = expected
            .at("scope")
            .unwrap()
            .array()
            .unwrap()
            .iter()
            .map(|value| value.string().unwrap())
            .collect::<Vec<_>>();
        assert_eq!(scope, actual.scope);
        assert_eq!(expected.at("id").unwrap().number().unwrap(), index as u64);
        assert_eq!(expected.at("name").unwrap().string().unwrap(), actual.name);
        assert_eq!(
            expected.at("range").unwrap().string().unwrap(),
            actual.range
        );
        assert_eq!(
            expected.at("width").unwrap().number().unwrap(),
            actual.width as u64
        );
        assert_eq!(expected.at("type").unwrap().string().unwrap(), actual.kind);
    }
    let samples = oracle.at("samples").unwrap().array().unwrap();
    assert_eq!(samples.len(), trace.samples.len());
    for (expected, actual) in samples.iter().zip(&trace.samples) {
        assert_eq!(
            expected.at("timestamp").unwrap().string().unwrap(),
            actual.timestamp.to_string()
        );
        let changes = expected.at("changes").unwrap().array().unwrap();
        assert_eq!(changes.len(), actual.changes.len());
        for (expected, actual) in changes.iter().zip(&actual.changes) {
            let expected = expected.array().unwrap();
            assert_eq!(expected[0].number().unwrap(), actual.signal as u64);
            assert_eq!(expected[1].string().unwrap(), actual.bits.as_ref());
        }
    }
}
