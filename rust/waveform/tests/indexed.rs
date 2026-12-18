use q3aformal_waveform::{IndexedTrace, open_indexed_trace, write_indexed_window};
use std::io::{self, Cursor, ErrorKind, Read, Seek, SeekFrom};

fn put(bytes: &mut Vec<u8>, number: u64, width: usize) {
    bytes.extend_from_slice(&number.to_le_bytes()[..width]);
}

fn narrow_fixture() -> (Vec<u8>, [usize; 2]) {
    let mut bytes = b"Q3ATRC1\n".to_vec();
    put(&mut bytes, 260, 8);
    put(&mut bytes, 257, 8);
    put(&mut bytes, 2, 4);
    for (name, width) in [("p", None), ("a", Some(1)), ("u.\\z", Some(4))] {
        put(&mut bytes, name.len() as u64, 4);
        bytes.extend_from_slice(name.as_bytes());
        if let Some(width) = width {
            put(&mut bytes, width, 4);
        }
    }
    let mut directory = Vec::new();
    let mut unselected = [0; 2];
    for (index, (a, z)) in [
        ([(0, 0), (254, 1)], [(0, 2), (254, 3)]),
        ([(0, 1), (2, 0)], [(0, 3), (1, 7)]),
    ]
    .into_iter()
    .enumerate()
    {
        directory.push(bytes.len() as u64);
        unselected[index] = bytes.len();
        for (frame, value) in a.into_iter().chain(z) {
            put(&mut bytes, frame, 4);
            put(&mut bytes, value, 8);
        }
        for offset in [0, 24, 48] {
            put(&mut bytes, offset, 8);
        }
    }
    directory.push(bytes.len() as u64);
    for offset in directory {
        put(&mut bytes, offset, 8);
    }
    (bytes, unselected)
}

struct SparseRead {
    input: Cursor<Vec<u8>>,
    forbidden: [usize; 2],
}

impl Read for SparseRead {
    fn read(&mut self, output: &mut [u8]) -> io::Result<usize> {
        let start = self.input.position() as usize;
        let end = start + output.len();
        assert!(
            self.forbidden
                .iter()
                .all(|&offset| end <= offset || start >= offset + 24)
        );
        self.input.read(output)
    }
}

impl Seek for SparseRead {
    fn seek(&mut self, position: SeekFrom) -> io::Result<u64> {
        self.input.seek(position)
    }
}

#[test]
fn seeks_only_selected_series_and_carries_state_across_blocks() {
    let (bytes, forbidden) = narrow_fixture();
    let input = SparseRead {
        input: Cursor::new(bytes),
        forbidden,
    };
    let mut trace = IndexedTrace::new(input).unwrap();
    assert_eq!(trace.property(), "p");
    assert_eq!(trace.frame_count(), 260);
    assert_eq!(trace.candidate_frame(), 257);
    let mut output = Vec::new();
    trace
        .write_window(&mut output, 255, 259, &["u.\\z"])
        .unwrap();
    assert_eq!(
        String::from_utf8(output).unwrap(),
        "{\"schema\":\"Q3A-TRACE-WINDOW-1\",\"property\":\"p\",\"candidate_frame\":257,\"frame_count\":260,\"first\":255,\"last\":259,\"signals\":[{\"id\":1,\"name\":\"u.\\\\z\",\"width\":4,\"changes\":[[255,\"0x3\"],[257,\"0x7\"]]}]}\n"
    );
}

#[test]
fn distinguishes_raw_block_anchors_from_display_changes() {
    let mut trace = IndexedTrace::new(Cursor::new(narrow_fixture().0)).unwrap();
    let mut raw = Vec::new();
    trace
        .visit_signal_changes(1, |frame, value| {
            raw.push((frame, value.limb(0)));
            Ok(())
        })
        .unwrap();
    assert_eq!(raw, [(0, 2), (254, 3), (256, 3), (257, 7)]);
    let mut changes = Vec::new();
    trace
        .visit_signal_window(1, 255, 259, |frame, value| {
            changes.push((frame, value.limb(0)));
            Ok(())
        })
        .unwrap();
    assert_eq!(changes, [(255, 3), (257, 7)]);
}

#[test]
fn validates_selection_directory_and_selected_record_corruption() {
    let (bytes, starts) = narrow_fixture();
    for (first, last, names, detail) in [
        (260, 260, vec![], "window exceeds the trace frame range"),
        (2, 1, vec![], "window exceeds the trace frame range"),
        (1, 2, vec!["missing"], "unknown signal selection"),
        (1, 2, vec!["a", "a"], "duplicate signal selection"),
    ] {
        let mut output = Vec::new();
        let error = write_indexed_window(Cursor::new(&bytes), &mut output, first, last, &names)
            .unwrap_err();
        assert_eq!(error.kind(), ErrorKind::InvalidData);
        assert!(error.to_string().contains(detail));
        assert!(output.is_empty());
    }
    let mut corrupt = bytes.clone();
    corrupt[starts[0] + 24] = 1;
    let error =
        write_indexed_window(Cursor::new(&corrupt), Vec::new(), 0, 0, &["u.\\z"]).unwrap_err();
    assert!(error.to_string().contains("invalid signal change record"));
    let mut corrupt = bytes;
    let block_index = corrupt.len() - 24;
    corrupt[block_index..block_index + 8].copy_from_slice(&0_u64.to_le_bytes());
    let error = write_indexed_window(Cursor::new(&corrupt), Vec::new(), 0, 0, &[]).unwrap_err();
    assert!(error.to_string().contains("invalid block offset"));
}

#[test]
fn matches_live_cpp_narrow_and_wide_windows() {
    let Some(reference) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") else {
        return;
    };
    let nonce = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let bundle =
        std::env::temp_dir().join(format!("q3a-indexed-oracle-{}-{nonce}", std::process::id()));
    let _cleanup = BundleCleanup(&bundle);
    let manifest =
        std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("tests/fixtures/indexed.q3a");
    let run = std::process::Command::new(&reference)
        .arg("--bmc")
        .arg(manifest)
        .args(["--property", "p_fail", "--frames", "258", "--bundle-dir"])
        .arg(&bundle)
        .output()
        .unwrap();
    assert!(
        run.status.success(),
        "{}",
        String::from_utf8_lossy(&run.stderr)
    );
    let path = bundle.join("properties/p_fail/trace.q3atrace");
    let mut magic = [0; 8];
    std::fs::File::open(&path)
        .unwrap()
        .read_exact(&mut magic)
        .unwrap();
    assert_eq!(&magic, b"Q3ATRC2\n");
    let mut trace = open_indexed_trace(&path).unwrap();
    for (first, last, names) in [
        (0, 0, vec![]),
        (254, 257, vec!["wide_o", "toggle"]),
        (258, 258, vec!["wide_o"]),
    ] {
        compare_with_cpp(&reference, &path, &mut trace, first, last, &names);
    }
    let path = bundle.join("reader-fixture.q3atrace");
    std::fs::write(&path, narrow_fixture().0).unwrap();
    let mut trace = open_indexed_trace(&path).unwrap();
    compare_with_cpp(&reference, &path, &mut trace, 253, 259, &[]);
}

fn compare_with_cpp(
    executable: &std::ffi::OsStr,
    path: &std::path::Path,
    trace: &mut IndexedTrace<impl Read + Seek>,
    first: u64,
    last: u64,
    names: &[&str],
) {
    let mut command = std::process::Command::new(executable);
    command
        .args(["trace", "window"])
        .arg(path)
        .arg("--first")
        .arg(first.to_string())
        .arg("--last")
        .arg(last.to_string());
    for name in names {
        command.arg("--signal").arg(name);
    }
    let expected = command.output().unwrap();
    assert!(
        expected.status.success(),
        "{}",
        String::from_utf8_lossy(&expected.stderr)
    );
    let mut output = Vec::new();
    trace
        .write_window_json(&mut output, first, last, names)
        .unwrap();
    assert_eq!(
        String::from_utf8(output).unwrap(),
        String::from_utf8(expected.stdout)
            .unwrap()
            .trim_end_matches(['\r', '\n'])
    );
}

struct BundleCleanup<'a>(&'a std::path::Path);

impl Drop for BundleCleanup<'_> {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(self.0);
    }
}
