#![cfg(windows)]

use std::fmt::Write;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

struct ScratchDir(PathBuf);

impl ScratchDir {
    fn new() -> Self {
        let nonce = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let root =
            std::env::temp_dir().join(format!("q3a-native-debug-{}-{nonce}", std::process::id()));
        fs::create_dir(&root).unwrap();
        Self(root)
    }
}

impl Drop for ScratchDir {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

#[test]
fn native_project_tree_expands_and_previews_a_source_read_only() {
    let scratch = ScratchDir::new();
    let rtl = scratch.0.join("rtl");
    fs::create_dir(&rtl).unwrap();
    let source = rtl.join("top mẫu.sv");
    let text = "module gui_smoke; endmodule\n";
    fs::write(&source, text).unwrap();
    q3aformal_native_debug::smoke_project(&scratch.0).unwrap();
    assert_eq!(fs::read_to_string(source).unwrap(), text);
}

#[test]
fn windows_window_opens_empty_and_displays_a_unicode_vcd_selection() {
    let scratch = ScratchDir::new();
    let waveform = scratch.0.join("wave & mẫu.vcd");
    let mut fixture = String::from(concat!(
        "$timescale 1ns $end\n",
        "$scope module top $end\n$var wire 1 ! clk $end\n$upscope $end\n",
        "$enddefinitions $end\n#0\n0!\n#5\n1!\n#9\nx!\n#13\nz!\n",
    ));
    for tick in 14..90 {
        writeln!(fixture, "#{tick}\n{}!", tick % 2).unwrap();
    }
    fs::write(&waveform, fixture).unwrap();
    let preview = q3aformal_native_debug::preview::load(&waveform).unwrap();
    assert!(preview.text.contains("top.clk"));
    assert!(preview.text.contains("#5"));
    assert!(preview.text.contains("clk = 1"));

    smoke(None);
    smoke(Some(&waveform));
}

#[test]
fn indexed_trace_uses_selected_windows_and_opens_from_a_verified_manifest() {
    use q3aformal_native_debug::{
        preview,
        waveform::{Level, Navigation},
    };

    let scratch = ScratchDir::new();
    fs::create_dir_all(scratch.0.join("properties/p")).unwrap();
    let relative = "properties/p/trace.q3atrace";
    let path = scratch.0.join(relative);
    let fixture = indexed_fixture();
    fs::write(&path, &fixture).unwrap();

    let inspection = preview::inspect(&path).unwrap();
    assert!(
        inspection
            .preview
            .text
            .contains("Bundle integrity and formal evidence have not been verified.")
    );
    let mut waveform = inspection.waveform.unwrap();
    assert_eq!(waveform.indexed_identity(), Some(("p", 260, 257)));
    assert_eq!(waveform.tracks.len(), 8);
    assert_eq!(waveform.omitted_tracks, 1);
    for _ in 0..8 {
        waveform.navigate(Navigation::Later).unwrap();
    }
    let view = waveform.viewport();
    assert_eq!(view.ticks(), [248, 254, 260]);
    let segments = waveform.tracks[0].segments(view, 120);
    let changes = segments
        .iter()
        .map(|segment| (segment.start, segment.bits, segment.level()))
        .collect::<Vec<_>>();
    assert_eq!(
        changes,
        [
            (0, "0", Level::Low),
            (60, "1", Level::High),
            (100, "0", Level::Low)
        ]
    );
    assert_eq!(
        waveform.tracks[1].segments(view, 120)[0].level(),
        Level::Bus
    );
    drop(waveform);
    smoke(Some(&path));

    let hash = q3aformal_sat::sha256_hex(&fixture).unwrap();
    let manifest = format!(
        "{{\"schema_version\":\"Q3A-RUN-BUNDLE-1\",\"artifacts\":[{{\"path\":\"{relative}\",\"role\":\"indexed_witness_trace\",\"size_bytes\":{},\"sha256\":\"{hash}\"}}]}}",
        fixture.len(),
    );
    let manifest_path = scratch.0.join("manifest.json");
    fs::write(&manifest_path, &manifest).unwrap();
    fs::write(
        scratch.0.join("manifest.sha256"),
        q3aformal_sat::sha256_hex(manifest.as_bytes()).unwrap(),
    )
    .unwrap();
    let verified = preview::inspect(&manifest_path).unwrap();
    assert!(
        verified
            .preview
            .text
            .contains("Bundle integrity checked. Formal evidence has not been replayed")
    );
    assert!(verified.waveform.is_some());
    smoke(Some(&manifest_path));

    let mut altered = fixture;
    altered[22] ^= 0x01;
    fs::write(&path, altered).unwrap();
    assert!(
        preview::inspect(&scratch.0)
            .err()
            .unwrap()
            .contains("SHA-256 mismatch")
    );
}

fn smoke(path: Option<&Path>) {
    let mut command = Command::new(env!("CARGO_BIN_EXE_q3aformal-native-debug"));
    command.arg("--smoke");
    if let Some(path) = path {
        command.arg(path);
    }
    let output = command.output().unwrap();
    assert!(
        output.status.success(),
        "{}",
        String::from_utf8_lossy(&output.stderr)
    );
}

#[test]
fn native_session_controls_restore_view_and_require_matching_manifest() {
    use q3aformal_native_debug::smoke_with_sessions;

    let scratch = ScratchDir::new();
    let (manifest, fixture, expected) = session_fixture();
    let manifest_path = scratch.0.join("manifest.json");
    let session_path = scratch.0.join("debug mẫu.json");
    let trace_path = scratch.0.join(&expected.trace_path);
    fs::create_dir_all(trace_path.parent().unwrap()).unwrap();
    fs::write(trace_path, fixture).unwrap();
    let archived = scratch.0.join("source-snapshot/rtl").join(ARCHIVED_SOURCE);
    fs::create_dir_all(archived.parent().unwrap()).unwrap();
    fs::write(&archived, ARCHIVED_TEXT).unwrap();
    fs::write(&manifest_path, &manifest).unwrap();
    let sidecar = scratch.0.join("manifest.sha256");
    fs::write(&sidecar, &expected.bundle).unwrap();

    smoke_with_sessions(
        &manifest_path,
        |_| Ok(Some(session_fixture().2)),
        &session_path,
    )
    .unwrap();
    let session = fs::read_to_string(&session_path).unwrap();
    assert!(session.contains(&format!("q3a-debug:{}:bounded", expected.bundle)));
    assert!(session.contains("\"viewportStart\":228"));
    assert!(session.contains(ARCHIVED_SOURCE));

    // An integrity-valid rewrite of the inventory must not inherit the
    // formal verification result of the original manifest.
    let altered = format!("{manifest}\n");
    fs::write(&manifest_path, altered.as_bytes()).unwrap();
    fs::write(
        &sidecar,
        q3aformal_sat::sha256_hex(altered.as_bytes()).unwrap(),
    )
    .unwrap();
    let error = smoke_with_sessions(
        &manifest_path,
        |_| Ok(Some(session_fixture().2)),
        &session_path,
    )
    .unwrap_err();
    assert!(error.contains("differs from the formally verified trace"));
    assert_eq!(fs::read_to_string(session_path).unwrap(), session);
}

const ARCHIVED_SOURCE: &str = "top mẫu.sv";
const ARCHIVED_TEXT: &str = "module fixture;\n  p: assert property (1'b1);\nendmodule\n";

fn session_fixture() -> (String, Vec<u8>, q3aformal_native_debug::VerifiedSession) {
    use q3aformal_native_debug::{VerifiedSession, session::SourceLocation};

    let fixture = indexed_fixture();
    let trace_path = "properties/p/trace.q3atrace";
    let trace_sha256 = q3aformal_sat::sha256_hex(&fixture).unwrap();
    let source_sha256 = q3aformal_sat::sha256_hex(ARCHIVED_TEXT.as_bytes()).unwrap();
    let manifest = format!(
        concat!(
            "{{\"schema_version\":\"Q3A-RUN-BUNDLE-1\",\"artifacts\":[",
            "{{\"path\":\"{0}\",\"role\":\"indexed_witness_trace\",\"size_bytes\":{1},\"sha256\":\"{2}\"}},",
            "{{\"path\":\"source-snapshot/rtl/{3}\",\"role\":\"source_file\",\"size_bytes\":{4},\"sha256\":\"{5}\"}}]}}",
        ),
        trace_path,
        fixture.len(),
        trace_sha256,
        ARCHIVED_SOURCE,
        ARCHIVED_TEXT.len(),
        source_sha256,
    );
    let bundle = q3aformal_sat::sha256_hex(manifest.as_bytes()).unwrap();
    (
        manifest,
        fixture,
        VerifiedSession {
            bundle,
            obligation: "bounded".into(),
            trace: "trace.q3atrace".into(),
            trace_path: trace_path.into(),
            trace_sha256,
            frame_count: 260,
            candidate_frame: 257,
            known_signals: ('a'..='i').map(|name| name.to_string()).collect(),
            default_signals: vec!["a".into(), "b".into()],
            default_groups: Default::default(),
            known_sources: [ARCHIVED_SOURCE.into()].into(),
            signal_sources: [(
                "a".into(),
                SourceLocation {
                    file: ARCHIVED_SOURCE.into(),
                    line: 1,
                    column: 1,
                },
            )]
            .into(),
            default_source: SourceLocation {
                file: ARCHIVED_SOURCE.into(),
                line: 2,
                column: 3,
            },
        },
    )
}

fn indexed_fixture() -> Vec<u8> {
    const SIGNALS: usize = 9;
    let mut bytes = b"Q3ATRC1\n".to_vec();
    bytes.extend_from_slice(&260_u64.to_le_bytes());
    bytes.extend_from_slice(&257_u64.to_le_bytes());
    bytes.extend_from_slice(&(SIGNALS as u32).to_le_bytes());
    bytes.extend_from_slice(&1_u32.to_le_bytes());
    bytes.push(b'p');
    for id in 0..SIGNALS {
        bytes.extend_from_slice(&1_u32.to_le_bytes());
        bytes.push(b'a' + id as u8);
        bytes.extend_from_slice(&(if id == 1 { 4_u32 } else { 1 }).to_le_bytes());
    }
    let mut block_directory = Vec::new();
    for block in 0..2 {
        let start = bytes.len();
        block_directory.push(start as u64);
        let mut signal_directory = Vec::new();
        for signal in 0..SIGNALS {
            signal_directory.push((bytes.len() - start) as u64);
            let values: &[(u32, u64)] = match (block, signal) {
                (0, 0) => &[(0, 0), (254, 1)],
                (1, 0) => &[(0, 1), (2, 0)],
                (_, 1) => &[(0, 7)],
                // A deliberately invalid record proves the viewer does not
                // fetch the ninth, undisplayed track when it decodes a page.
                (_, 8) => &[(1, 0)],
                _ => &[(0, 0)],
            };
            for (frame, value) in values {
                bytes.extend_from_slice(&frame.to_le_bytes());
                bytes.extend_from_slice(&value.to_le_bytes());
            }
        }
        signal_directory.push((bytes.len() - start) as u64);
        for offset in signal_directory {
            bytes.extend_from_slice(&offset.to_le_bytes());
        }
    }
    block_directory.push(bytes.len() as u64);
    for offset in block_directory {
        bytes.extend_from_slice(&offset.to_le_bytes());
    }
    bytes
}
