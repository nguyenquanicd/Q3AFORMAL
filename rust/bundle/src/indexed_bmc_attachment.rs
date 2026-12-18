use super::ReplayedIndexedTrace;
use crate::VerifiedBundle;
use q3aformal_json::parse;
use q3aformal_model::{TIRModule, TIRProperty};
use q3aformal_waveform::{IndexedTrace, select_capture_signals, write_bounded_vcd};
use std::collections::HashMap;
use std::fmt::Write as _;
use std::io::{self, Cursor};

const CAPTURE_PATH: &str = "trace/capture.json";
const CAPTURE_ROLE: &str = "waveform_capture";
const INDEX_ROLE: &str = "indexed_witness_trace";
const VCD_ROLE: &str = "vcd_export";
const MAX_CAPTURE_BYTES: u64 = 4 * 1024 * 1024;
const MAX_VCD_BYTES: u64 = 8 * 1024 * 1024;

pub(super) fn saved_vcd_exceeds_limit(bundle: &VerifiedBundle, property_name: &str) -> bool {
    let vcd_path = format!("trace/{property_name}.vcd");
    bundle.artifacts().iter().any(|(path, record)| {
        (path == &vcd_path || record.role == VCD_ROLE) && record.size_bytes > MAX_VCD_BYTES
    })
}

pub(super) fn is_present(bundle: &VerifiedBundle, property_name: &str) -> bool {
    let index_path = format!("properties/{property_name}/trace.q3atrace");
    bundle.artifacts().iter().any(|(path, record)| {
        path == CAPTURE_PATH
            || path == &index_path
            || matches!(record.role.as_str(), CAPTURE_ROLE | INDEX_ROLE)
    })
}

/// Compare authenticated companion artifacts with the independently replayed
/// JSON trace and with the model's canonical capture selection.
pub(super) fn verify(
    bundle: &VerifiedBundle,
    model: &TIRModule,
    property: &TIRProperty,
    frames: &[Vec<u64>],
    candidate: u64,
) -> Result<Option<ReplayedIndexedTrace>, String> {
    let index_path = format!("properties/{}/trace.q3atrace", property.name);
    let mut found_capture = false;
    let mut found_index = false;
    for (path, record) in bundle.artifacts() {
        if path == CAPTURE_PATH || record.role == CAPTURE_ROLE {
            if path != CAPTURE_PATH || record.role != CAPTURE_ROLE || found_capture {
                return Err("BMC waveform capture artifact identity is invalid".to_owned());
            }
            found_capture = true;
        }
        if path == &index_path || record.role == INDEX_ROLE {
            if path != &index_path || record.role != INDEX_ROLE || found_index {
                return Err("BMC indexed witness artifact identity is invalid".to_owned());
            }
            found_index = true;
        }
    }
    if !found_capture && !found_index {
        return Ok(None);
    }
    if !found_capture || !found_index {
        return Err("BMC indexed witness and waveform capture must be present together".to_owned());
    }

    let capture = bundle.read_artifact(CAPTURE_PATH, MAX_CAPTURE_BYTES)?;
    let (selected, requested) = verify_capture(&capture, model, property)?;
    let binary = bundle.read_artifact(&index_path, super::MAX_TRACE_BYTES)?;
    verify_indexed(binary, model, property, frames, candidate)?;
    let captured_signals: Vec<_> = selected
        .into_iter()
        .map(|index| model.signals[index].name.clone())
        .collect();
    let mut default_signals = Vec::new();
    for name in requested.iter().chain(&captured_signals) {
        if !default_signals.contains(name) {
            default_signals.push(name.clone());
            if default_signals.len() == 8 {
                break;
            }
        }
    }
    let sha256 = bundle.artifacts()[&index_path].sha256.clone();
    Ok(Some(ReplayedIndexedTrace {
        path: index_path,
        sha256,
        captured_signals,
        default_signals,
    }))
}

/// Check a saved VCD against the same validated frames as the binary trace.
/// The recompiled model retains the original source-level packed ranges.
pub(super) fn verify_saved_vcd(
    bundle: &VerifiedBundle,
    model: &TIRModule,
    property: &TIRProperty,
    frames: &[Vec<u64>],
) -> Result<bool, String> {
    let vcd_path = format!("trace/{}.vcd", property.name);
    let mut found = false;
    for (path, record) in bundle.artifacts() {
        if path == &vcd_path || record.role == VCD_ROLE {
            if path != &vcd_path || record.role != VCD_ROLE || found {
                return Err("BMC VCD artifact identity is invalid".to_owned());
            }
            found = true;
        }
    }
    if !found {
        return Ok(false);
    }

    let capture = bundle.read_artifact(CAPTURE_PATH, MAX_CAPTURE_BYTES)?;
    let (selected, _) = verify_capture(&capture, model, property)?;
    let vcd = bundle.read_artifact(&vcd_path, MAX_VCD_BYTES)?;
    let mut comparison = CompareVcd(&vcd);
    write_bounded_vcd(&mut comparison, model, frames, &selected, None)
        .map_err(|error| error.to_string())?;
    if !comparison.0.is_empty() {
        return Err(vcd_mismatch().to_string());
    }
    Ok(true)
}

struct CompareVcd<'a>(&'a [u8]);

impl io::Write for CompareVcd<'_> {
    fn write(&mut self, chunk: &[u8]) -> io::Result<usize> {
        self.0 = self.0.strip_prefix(chunk).ok_or_else(vcd_mismatch)?;
        Ok(chunk.len())
    }

    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

fn vcd_mismatch() -> io::Error {
    io::Error::new(
        io::ErrorKind::InvalidData,
        "VCD differs from the replay witness's canonical waveform",
    )
}

fn verify_capture(
    bytes: &[u8],
    model: &TIRModule,
    property: &TIRProperty,
) -> Result<(Vec<usize>, Vec<String>), String> {
    let json = std::str::from_utf8(bytes).map_err(|_| "waveform capture is not UTF-8")?;
    let saved = parse(json).map_err(|error| error.to_string())?;
    let request = saved.at("requested")?.array()?;
    let requested: Vec<_> = request
        .iter()
        .map(|name| name.string())
        .collect::<Result<_, _>>()?;
    let all = saved.at("all")?.boolean()?;
    let selected = select_capture_signals(model, property, all, &requested)
        .map_err(|error| format!("invalid waveform capture request: {error}"))?;

    // Match the released capture representation, including order and spelling.
    // The expected signal list is recomputed from the model, not the archive.
    let mut expected = String::from("{\"schema\":\"Q3A-WAVEFORM-CAPTURE-1\",\"property\":");
    quoted(&mut expected, &property.name)?;
    write!(expected, ",\"all\":{all},\"requested\":[").unwrap();
    for (position, name) in requested.iter().enumerate() {
        if position != 0 {
            expected.push(',');
        }
        quoted(&mut expected, name)?;
    }
    expected.push_str("],\"signals\":[");
    for (position, &index) in selected.iter().enumerate() {
        if position != 0 {
            expected.push(',');
        }
        let signal = &model.signals[index];
        expected.push_str("{\"name\":");
        quoted(&mut expected, &signal.name)?;
        write!(expected, ",\"width\":{},\"role\":", signal.width).unwrap();
        quoted(&mut expected, &signal.role)?;
        expected.push('}');
    }
    expected.push_str("]}\n");
    if expected.as_bytes() != bytes {
        return Err("waveform capture differs from the model signal selection".to_owned());
    }
    Ok((selected, requested.into_iter().map(str::to_owned).collect()))
}

fn quoted(output: &mut String, value: &str) -> Result<(), String> {
    if value.chars().any(|character| character <= '\u{1f}') {
        return Err("invalid control character in waveform capture identity".to_owned());
    }
    output.push('"');
    for character in value.chars() {
        if matches!(character, '"' | '\\') {
            output.push('\\');
        }
        output.push(character);
    }
    output.push('"');
    Ok(())
}

/// The reference verifier regenerates its compatibility JSON from the
/// indexed trace and checks the exact bytes. Compare against each expected
/// fragment to avoid allocating a second serialized copy of the trace.
pub(super) fn verify_compatibility_json(
    mut json: &str,
    model: &TIRModule,
    property: &str,
    frames: &[Vec<u64>],
    candidate: u64,
) -> Result<(), String> {
    let mut ordered_signals: Vec<_> = model.signals.iter().enumerate().collect();
    ordered_signals.sort_unstable_by_key(|(_, signal)| signal.name.as_str());
    let mut expected = String::from("{\"schema_version\":\"Q3A-TRACE-JSON-1\",\"property\":");
    quoted(&mut expected, property)?;
    write!(
        expected,
        ",\"candidate_frame\":{candidate},\"validated\":true,\"frames\":["
    )
    .unwrap();
    let mismatch = || "indexed witness differs from replay-validated JSON bytes".to_owned();
    json = json.strip_prefix(expected.as_str()).ok_or_else(mismatch)?;
    for (index, frame) in frames.iter().enumerate() {
        expected.clear();
        if index != 0 {
            expected.push(',');
        }
        write!(expected, "{{\"index\":{index},\"signals\":{{").unwrap();
        for (position, (column, signal)) in ordered_signals.iter().enumerate() {
            if position != 0 {
                expected.push(',');
            }
            quoted(&mut expected, &signal.name)?;
            write!(expected, ":\"0x{:x}\"", frame[*column]).unwrap();
        }
        expected.push_str("}}");
        json = json.strip_prefix(expected.as_str()).ok_or_else(mismatch)?;
    }
    if json != "]}\n" {
        return Err(mismatch());
    }
    Ok(())
}

fn verify_indexed(
    binary: Vec<u8>,
    model: &TIRModule,
    property: &TIRProperty,
    frames: &[Vec<u64>],
    candidate: u64,
) -> Result<(), String> {
    let mut indexed = IndexedTrace::new(Cursor::new(binary)).map_err(|error| error.to_string())?;
    if indexed.frame_count() != frames.len() as u64
        || indexed.candidate_frame() != candidate
        || indexed.property() != property.name
        || indexed.signals().len() != model.signals.len()
    {
        return Err(
            "indexed witness dimensions or identity disagree with the JSON trace".to_owned(),
        );
    }
    let model_by_name: HashMap<_, _> = model
        .signals
        .iter()
        .enumerate()
        .map(|(index, signal)| (signal.name.as_str(), (index, signal.width)))
        .collect();
    for id in 0..indexed.signals().len() {
        let signal = &indexed.signals()[id];
        let (column, width) = model_by_name
            .get(signal.name.as_str())
            .copied()
            .ok_or_else(|| format!("indexed witness has unknown signal '{}'", signal.name))?;
        if signal.width as u64 != width {
            return Err(format!(
                "indexed witness width disagrees for '{}'",
                signal.name
            ));
        }
        let mismatch = || {
            io::Error::new(
                io::ErrorKind::InvalidData,
                "indexed witness differs from replay-validated JSON values",
            )
        };
        let mut previous = None;
        let mut next_frame = 0;
        indexed
            .visit_signal_changes(id, |frame, value| {
                let frame = usize::try_from(frame).map_err(|_| mismatch())?;
                let run = frames.get(next_frame..frame).ok_or_else(mismatch)?;
                if run.iter().any(|sample| Some(sample[column]) != previous) {
                    return Err(mismatch());
                }
                previous = Some(value.to_uint64().map_err(|_| mismatch())?);
                next_frame = frame;
                Ok(())
            })
            .map_err(|error| error.to_string())?;
        if frames[next_frame..]
            .iter()
            .any(|sample| Some(sample[column]) != previous)
        {
            return Err(mismatch().to_string());
        }
    }
    Ok(())
}
