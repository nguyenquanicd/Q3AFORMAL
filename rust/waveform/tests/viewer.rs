use q3aformal_waveform::{import_vcd, load_vcd, write_vcd_viewer};
use std::io::Cursor;
use std::path::Path;

#[test]
fn preserves_viewer_controls_and_embeds_parseable_sparse_trace_data() {
    let fixture = include_str!("fixtures/external.vcd.txt");
    let trace = import_vcd(Cursor::new(fixture)).unwrap();
    let mut output = Vec::new();
    write_vcd_viewer(&mut output, &trace).unwrap();
    let html = String::from_utf8(output).unwrap();

    for control in [
        "search",
        "signals",
        "sample",
        "previous-change",
        "next-change",
        "pin",
    ] {
        assert!(html.contains(&format!("id=\"{control}\"")));
    }
    assert!(html.contains("value.title = bits"));
    assert!(html.contains("timestamp.title = timestamp.textContent"));
    assert!(html.contains("default-src 'none'"));
    assert!(!html.contains("script src="));
    let json = q3aformal_json::parse(embedded_json(&html)).unwrap();
    assert!(!json.at("formal_evidence").unwrap().boolean().unwrap());
    assert_eq!(json.at("timescale").unwrap().string().unwrap(), "10ps");
    let samples = json.at("samples").unwrap().array().unwrap();
    assert_eq!(samples.len(), 5);
    assert_eq!(samples[3].at("timestamp").unwrap().string().unwrap(), "12");
}

#[test]
fn escapes_hostile_display_metadata_in_json_script_element() {
    let fixture = r#"
$timescale 1ns $end
$scope module \</script><img/> $end
$var wire 1 ! \foo&"</script> $end
$upscope $end
$enddefinitions $end
#0
1!
"#;
    let trace = import_vcd(Cursor::new(fixture)).unwrap();
    let mut output = Vec::new();
    write_vcd_viewer(&mut output, &trace).unwrap();
    let html = String::from_utf8(output).unwrap();
    assert_eq!(html.matches("</script>").count(), 2);
    assert!(!html.contains("<img/>"));
    assert!(html.contains("\\u003c/script\\u003e"));
    let json = q3aformal_json::parse(embedded_json(&html)).unwrap();
    let signal = &json.at("signals").unwrap().array().unwrap()[0];
    assert_eq!(
        signal.at("scope").unwrap().array().unwrap()[0]
            .string()
            .unwrap(),
        "</script><img/>"
    );
    assert_eq!(
        signal.at("name").unwrap().string().unwrap(),
        "foo&\"</script>"
    );
}

#[test]
fn matches_reference_html_after_platform_line_ending_normalization() {
    let Some(reference) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") else {
        return;
    };
    for file in ["external.vcd.txt", "bounded.reference.txt"] {
        let path = Path::new(env!("CARGO_MANIFEST_DIR"))
            .join("tests/fixtures")
            .join(file);
        let expected = std::process::Command::new(&reference)
            .args(["trace", "view-vcd"])
            .arg(&path)
            .output()
            .unwrap();
        assert!(
            expected.status.success(),
            "{}",
            String::from_utf8_lossy(&expected.stderr)
        );
        let mut output = Vec::new();
        write_vcd_viewer(&mut output, &load_vcd(path).unwrap()).unwrap();
        assert_eq!(
            String::from_utf8(output).unwrap(),
            String::from_utf8(expected.stdout)
                .unwrap()
                .replace("\r\n", "\n")
        );
    }
}

fn embedded_json(html: &str) -> &str {
    html.split_once("<script type=\"application/json\" id=\"trace-data\">\n")
        .unwrap()
        .1
        .split_once("</script>")
        .unwrap()
        .0
        .trim()
}
