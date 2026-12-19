use q3aformal_bundle::ArtifactPayload;
use q3aformal_model::{TIRModule, TIRProperty};
use std::fmt::Write as _;
use std::sync::Arc;

const BLOCK_FRAMES: usize = 256;
const MAX_FRAMES: usize = 10_001;
const MAX_SIGNALS: usize = 100_000;
const MAX_NAME: usize = 4_096;
const MAX_DICTIONARY_BYTES: usize = 16 * 1024 * 1024;

pub(super) fn indexed_artifacts(
    model: &TIRModule,
    property: &TIRProperty,
    frames: &[Vec<u64>],
    candidate: u64,
) -> Result<[ArtifactPayload; 2], String> {
    let indexed = encode_indexed_witness(model, &property.name, frames, candidate)?;
    Ok([
        capture_artifact(model, property, false, &[])?,
        ArtifactPayload {
            path: format!("properties/{}/trace.q3atrace", property.name),
            role: "indexed_witness_trace".to_owned(),
            contents: Arc::from(indexed),
            sha256: String::new(),
        },
    ])
}

pub(super) fn capture_artifact(
    model: &TIRModule,
    property: &TIRProperty,
    all: bool,
    requested: &[&str],
) -> Result<ArtifactPayload, String> {
    let captured = q3aformal_waveform::select_capture_signals(model, property, all, requested)
        .map_err(|error| error.to_string())?;
    let mut capture = String::from("{\"schema\":\"Q3A-WAVEFORM-CAPTURE-1\",\"property\":");
    super::append_json_string(&mut capture, &property.name);
    write!(capture, ",\"all\":{all},\"requested\":[").unwrap();
    for (position, name) in requested.iter().enumerate() {
        if position != 0 {
            capture.push(',');
        }
        super::append_json_string(&mut capture, name);
    }
    capture.push_str("],\"signals\":[");
    for (position, index) in captured.into_iter().enumerate() {
        let signal = &model.signals[index];
        if position != 0 {
            capture.push(',');
        }
        capture.push_str("{\"name\":");
        super::append_json_string(&mut capture, &signal.name);
        write!(capture, ",\"width\":{},\"role\":", signal.width).unwrap();
        super::append_json_string(&mut capture, &signal.role);
        capture.push('}');
    }
    capture.push_str("]}\n");
    Ok(ArtifactPayload {
        path: "trace/capture.json".to_owned(),
        role: "waveform_capture".to_owned(),
        contents: Arc::from(capture.into_bytes()),
        sha256: String::new(),
    })
}

fn valid_name(name: &str) -> bool {
    !name.is_empty()
        && name.len() <= MAX_NAME
        && name.bytes().all(|byte| (0x21..=0x7e).contains(&byte))
}

fn push_name(output: &mut Vec<u8>, name: &str) {
    output.extend_from_slice(&(name.len() as u32).to_le_bytes());
    output.extend_from_slice(name.as_bytes());
}

pub(super) fn encode_indexed_witness(
    model: &TIRModule,
    property: &str,
    frames: &[Vec<u64>],
    candidate: u64,
) -> Result<Vec<u8>, String> {
    if frames.is_empty()
        || frames.len() > MAX_FRAMES
        || model.signals.is_empty()
        || model.signals.len() > MAX_SIGNALS
        || candidate >= frames.len() as u64
        || !valid_name(property)
        || frames
            .iter()
            .any(|sample| sample.len() != model.signals.len())
    {
        return Err("invalid indexed witness dimensions".to_owned());
    }
    let mut signal_order: Vec<_> = model.signals.iter().enumerate().collect();
    signal_order.sort_unstable_by_key(|(_, signal)| signal.name.as_str());
    let mut dictionary_size = property.len();
    let mut previous_name = None;
    let mut output = b"Q3ATRC1\n".to_vec();
    output.extend_from_slice(&(frames.len() as u64).to_le_bytes());
    output.extend_from_slice(&candidate.to_le_bytes());
    output.extend_from_slice(&(signal_order.len() as u32).to_le_bytes());
    push_name(&mut output, property);
    for (_, signal) in &signal_order {
        dictionary_size += signal.name.len();
        if !valid_name(&signal.name)
            || !(1..=64).contains(&signal.width)
            || previous_name == Some(signal.name.as_str())
            || dictionary_size > MAX_DICTIONARY_BYTES
        {
            return Err("invalid indexed witness signal dictionary".to_owned());
        }
        previous_name = Some(signal.name.as_str());
        push_name(&mut output, &signal.name);
        output.extend_from_slice(&(signal.width as u32).to_le_bytes());
    }

    let mut block_offsets = Vec::new();
    let mut series_offsets = Vec::with_capacity(signal_order.len() + 1);
    for block in frames.chunks(BLOCK_FRAMES) {
        let block_offset = output.len();
        block_offsets.push(block_offset as u64);
        series_offsets.clear();
        for (index, signal) in &signal_order {
            series_offsets.push((output.len() - block_offset) as u64);
            let mut previous_value = None;
            for (sample, values) in block.iter().enumerate() {
                let current_value = values[*index];
                if signal.width < 64 && current_value >> signal.width != 0 {
                    return Err("indexed witness signal value exceeds its width".to_owned());
                }
                if Some(current_value) != previous_value {
                    output.extend_from_slice(&(sample as u32).to_le_bytes());
                    output.extend_from_slice(&current_value.to_le_bytes());
                    previous_value = Some(current_value);
                }
            }
        }
        series_offsets.push((output.len() - block_offset) as u64);
        for offset in &series_offsets {
            output.extend_from_slice(&offset.to_le_bytes());
        }
    }
    block_offsets.push(output.len() as u64);
    for offset in block_offsets {
        output.extend_from_slice(&offset.to_le_bytes());
    }
    Ok(output)
}
