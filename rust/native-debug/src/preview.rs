//! Bounded, platform-neutral preview preparation.

use crate::waveform::Waveform;
use q3aformal_waveform::{VcdTrace, import_vcd};
use std::fmt::Write;
use std::fs::{File, OpenOptions};
use std::io::{self, BufReader, Cursor, Read, Seek};
use std::path::Path;
#[cfg(windows)]
use std::rc::Rc;

pub const MAX_PREVIEW_BYTES: u64 = 128 * 1024;
const MAX_BUNDLE_TRACE_BYTES: u64 = 2 * 1024 * 1024;
const MAX_BUNDLE_INDEXED_BYTES: u64 = 32 * 1024 * 1024;
const MAX_BINARY_PREVIEW_BYTES: usize = 4096;
const WAVEFORM_ROWS: usize = 40;
const WAVEFORM_COLUMNS: usize = 16;
const WAVEFORM_VALUE_CHARS: usize = 72;
const INTEGRITY_ONLY: &str =
    "Bundle integrity checked. Formal evidence has not been replayed by this inspector.";

#[derive(Debug, PartialEq, Eq)]
pub struct Preview {
    pub label: String,
    pub text: String,
}

pub struct Inspection {
    pub preview: Preview,
    pub waveform: Option<Waveform>,
    #[cfg(windows)]
    pub(crate) bundle: Option<BundleView>,
}

#[cfg(windows)]
pub(crate) struct BundleView {
    pub(crate) inventory: Rc<q3aformal_bundle::VerifiedBundle>,
    pub(crate) indexed_path: Option<String>,
}

#[cfg(windows)]
impl Preview {
    pub(crate) fn mark_replayed(&mut self) {
        self.text = self.text.replacen(
            INTEGRITY_ONLY,
            "Bundle integrity checked and formal witness replayed.",
            1,
        );
    }
}

/// Load a local file or select a listed trace from an integrity-checked bundle.
pub fn load(path: &Path) -> Result<Preview, String> {
    inspect(path).map(|inspection| inspection.preview)
}

/// Read the preview and prepare any waveform plotting data.
pub fn inspect(path: &Path) -> Result<Inspection, String> {
    if path.is_dir() {
        return bundle_trace(path);
    }
    if path.file_name().is_some_and(|name| name == "manifest.json")
        && let Some(directory) = path.parent()
    {
        // Checking the literal manifest path keeps trace loading confined to
        // explicit user selections and avoids searching adjacent directories.
        return bundle_trace(if directory.as_os_str().is_empty() {
            Path::new(".")
        } else {
            directory
        });
    }
    let file = open_regular_file(path)
        .map_err(|error| format!("Could not open {}: {error}", path.display()))?;
    let extension = path
        .extension()
        .and_then(|ext| ext.to_str())
        .unwrap_or_default();
    if extension.eq_ignore_ascii_case("q3atrace") {
        return indexed_inspection(path.display().to_string(), BufReader::new(file), false);
    }
    if extension.eq_ignore_ascii_case("vcd") {
        let trace = import_vcd(BufReader::new(file))
            .map_err(|error| format!("Could not read waveform {}: {error}", path.display()))?;
        return Ok(Inspection {
            preview: waveform_preview(path.display().to_string(), &trace),
            waveform: Waveform::from_vcd(&trace),
            #[cfg(windows)]
            bundle: None,
        });
    }
    let mut bytes = Vec::new();
    file.take(MAX_PREVIEW_BYTES + 1)
        .read_to_end(&mut bytes)
        .map_err(|error| format!("Could not read {}: {error}", path.display()))?;
    Ok(text_only(make_preview(path.display().to_string(), &bytes)))
}

fn text_only(preview: Preview) -> Inspection {
    Inspection {
        preview,
        waveform: None,
        #[cfg(windows)]
        bundle: None,
    }
}

pub(crate) fn open_regular_file(path: &Path) -> io::Result<File> {
    let mut options = OpenOptions::new();
    options.read(true);

    // Open the final path itself on Windows, where junctions and other
    // reparse points must not be followed by the local read-only preview.
    #[cfg(windows)]
    {
        use std::os::windows::fs::OpenOptionsExt;
        const OPEN_REPARSE_POINT: u32 = 0x0020_0000;
        const SHARE_READ: u32 = 1;
        options
            .custom_flags(OPEN_REPARSE_POINT)
            .share_mode(SHARE_READ);
    }

    if !std::fs::symlink_metadata(path)?.is_file() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "expected a regular file",
        ));
    }
    let file = options.open(path)?;
    let metadata = file.metadata()?;
    #[cfg(windows)]
    {
        use std::os::windows::fs::MetadataExt;
        const REPARSE_POINT: u32 = 0x0400;
        if metadata.file_attributes() & REPARSE_POINT != 0 {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "reparse points are not previewable",
            ));
        }
    }
    if !metadata.is_file() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "expected a regular file",
        ));
    }
    Ok(file)
}

fn bundle_trace(directory: &Path) -> Result<Inspection, String> {
    let bundle = q3aformal_bundle::verify_integrity(directory)?;
    if let Some((path, _)) = bundle
        .artifacts()
        .iter()
        .filter(|(path, artifact)| {
            matches!(
                artifact.role.as_str(),
                "indexed_witness_trace" | "indexed_induction_witness"
            ) && path.ends_with(".q3atrace")
        })
        .min_by_key(|(path, artifact)| (artifact.role != "indexed_witness_trace", *path))
    {
        let bytes = bundle.read_artifact(path, MAX_BUNDLE_INDEXED_BYTES)?;
        let label = format!("{}  /  {path}", directory.display());
        let inspection = indexed_inspection(label, Cursor::new(bytes), true)?;
        #[cfg(windows)]
        return Ok(Inspection {
            bundle: Some(BundleView {
                indexed_path: Some(path.clone()),
                inventory: Rc::new(bundle),
            }),
            ..inspection
        });
        #[cfg(not(windows))]
        return Ok(inspection);
    }
    let (path, _) = bundle
        .artifacts()
        .iter()
        .find(|(path, artifact)| {
            artifact.role == "replay_validated_trace" && path.ends_with("/trace.json")
        })
        .ok_or_else(|| "The bundle does not contain a listed witness trace".to_owned())?;
    let bytes = bundle.read_artifact(path, MAX_BUNDLE_TRACE_BYTES)?;
    let inspection = text_only(make_preview(
        format!("{}  /  {path}  (integrity checked)", directory.display()),
        &bytes,
    ));
    #[cfg(windows)]
    return Ok(Inspection {
        bundle: Some(BundleView {
            inventory: Rc::new(bundle),
            indexed_path: None,
        }),
        ..inspection
    });
    #[cfg(not(windows))]
    Ok(inspection)
}

fn indexed_inspection(
    source: String,
    input: impl Read + Seek + 'static,
    integrity_checked: bool,
) -> Result<Inspection, String> {
    let waveform = Waveform::from_indexed(input)
        .map_err(|error| format!("Could not read waveform {source}: {error}"))?;
    let (property, frames, candidate) = waveform.indexed_identity().expect("indexed metadata");
    let provenance = if integrity_checked {
        INTEGRITY_ONLY
    } else {
        "Direct trace file. Bundle integrity and formal evidence have not been verified."
    };
    let mut text = format!(
        "Indexed Q3ATRC witness trace\n{provenance}\n\nProperty: {property}\nFrames: {frames}\nCandidate frame: {candidate}\n\nPlot signal order\n"
    );
    for track in &waveform.tracks {
        let _ = writeln!(text, "{}", track.name);
    }
    if waveform.omitted_tracks > 0 {
        let _ = writeln!(
            text,
            "[{} other signals in the dictionary]",
            waveform.omitted_tracks
        );
    }
    let label = if integrity_checked {
        format!("{source}  (integrity checked)")
    } else {
        source
    };
    Ok(Inspection {
        preview: Preview { label, text },
        waveform: Some(waveform),
        #[cfg(windows)]
        bundle: None,
    })
}

fn make_preview(label: String, bytes: &[u8]) -> Preview {
    let limit = bytes.len().min(MAX_PREVIEW_BYTES as usize);
    let shown = &bytes[..limit];
    let mut text = match std::str::from_utf8(shown) {
        Ok(text) if !text.contains('\0') => text.trim_start_matches('\u{feff}').to_owned(),
        Err(error)
            if bytes.len() > limit
                && error.error_len().is_none()
                && !shown[..error.valid_up_to()].contains(&0) =>
        {
            // A valid text prefix can end in the middle of a Unicode scalar.
            std::str::from_utf8(&shown[..error.valid_up_to()])
                .expect("valid UTF-8 prefix")
                .trim_start_matches('\u{feff}')
                .to_owned()
        }
        _ => binary_preview(shown),
    };
    if bytes.len() > limit {
        text.push_str("\n\n[Text preview truncated at 128 KiB]");
    }
    Preview { label, text }
}

fn waveform_preview(label: String, trace: &VcdTrace) -> Preview {
    let mut text = String::new();
    let _ = writeln!(
        text,
        "Value Change Dump · {} · {} signals · {} samples\n",
        trace.timescale,
        trace.signals.len(),
        trace.samples.len()
    );
    let _ = writeln!(text, "SIGNALS");
    for (index, signal) in trace.signals.iter().take(WAVEFORM_ROWS).enumerate() {
        let name = signal
            .scope
            .iter()
            .map(String::as_str)
            .chain([signal.name.as_str()])
            .collect::<Vec<_>>()
            .join(".");
        let _ = writeln!(
            text,
            "{index:>4}  {:<8}  {}",
            format!("{} bit", signal.width),
            bounded_cell(&name)
        );
    }
    if trace.signals.len() > WAVEFORM_ROWS {
        let _ = writeln!(
            text,
            "[{} additional signals]",
            trace.signals.len() - WAVEFORM_ROWS
        );
    }
    let _ = writeln!(text, "\nSAMPLES / VALUE CHANGES");
    for sample in trace.samples.iter().take(WAVEFORM_ROWS) {
        let _ = writeln!(text, "\n#{}", sample.timestamp);
        for change in sample.changes.iter().take(WAVEFORM_COLUMNS) {
            let Some(signal) = trace.signals.get(change.signal) else {
                continue;
            };
            let _ = writeln!(
                text,
                "{:>4}  {} = {}",
                change.signal,
                bounded_cell(&signal.name),
                bounded_cell(&change.bits)
            );
        }
        if sample.changes.len() > WAVEFORM_COLUMNS {
            let _ = writeln!(
                text,
                "[{} additional changes]",
                sample.changes.len() - WAVEFORM_COLUMNS
            );
        }
    }
    if trace.samples.len() > WAVEFORM_ROWS {
        let _ = writeln!(
            text,
            "[{} additional samples]",
            trace.samples.len() - WAVEFORM_ROWS
        );
    }
    Preview { label, text }
}

fn bounded_cell(text: &str) -> String {
    if let Some((end, _)) = text.char_indices().nth(WAVEFORM_VALUE_CHARS) {
        format!("{}…", &text[..end])
    } else {
        text.to_owned()
    }
}

fn binary_preview(bytes: &[u8]) -> String {
    let limit = bytes.len().min(MAX_BINARY_PREVIEW_BYTES);
    let mut output = String::new();
    for (offset, line) in bytes[..limit].chunks(16).enumerate() {
        let _ = write!(output, "{:08x}  ", offset * 16);
        for byte in line {
            let _ = write!(output, "{byte:02x} ");
        }
        output.push('\n');
    }
    if bytes.len() > limit {
        output.push_str("[Binary preview truncated at 4 KiB]");
    }
    output
}

#[cfg(test)]
mod tests {
    use super::{MAX_PREVIEW_BYTES, make_preview};

    #[test]
    fn previews_utf8_and_binary_without_replacing_data() {
        assert_eq!(
            make_preview("x".into(), "\u{feff}Mẫu\n".as_bytes()).text,
            "Mẫu\n"
        );
        assert_eq!(
            make_preview("x".into(), &[0, 0xff]).text,
            "00000000  00 ff \n"
        );
    }

    #[test]
    fn preview_cap_preserves_a_valid_unicode_prefix() {
        let mut bytes = vec![b'a'; MAX_PREVIEW_BYTES as usize - 1];
        bytes.extend_from_slice("ồ".as_bytes());
        let preview = make_preview("x".into(), &bytes);
        assert!(
            preview
                .text
                .starts_with(&"a".repeat(MAX_PREVIEW_BYTES as usize - 1))
        );
        assert!(
            preview
                .text
                .ends_with("[Text preview truncated at 128 KiB]")
        );
    }
}
