use q3aformal_bundle::{
    ReplayedBmcWitness, VerifiedBundle, verify_bmc_indexed_debug_witness, verify_integrity,
};
use q3aformal_json::{JsonValue, parse};
use q3aformal_model::{SourceLocation, parse_tir_model_for_replay};
use q3aformal_waveform::IndexedTrace;
use std::collections::BTreeMap;
use std::ffi::OsStr;
use std::fmt::Write as _;
use std::io::{Cursor, Write};
use std::path::Path;
use std::process::ExitCode;

const PAGE: &str = include_str!("debug_page.html");
const SOURCE_LIMIT: u64 = 8 * 1024 * 1024;
const TRACE_LIMIT: u64 = 32 * 1024 * 1024;

pub fn try_run(directory: &OsStr) -> Option<ExitCode> {
    if ["Q3A_MEMORY_LIMIT_MIB", "Q3A_MEMORY_RESERVE_MIB"]
        .iter()
        .any(|name| std::env::var_os(name).is_some())
    {
        return None;
    }
    let bundle = verify_integrity(Path::new(directory)).ok()?;
    if !matches!(
        get(bundle.manifest(), "result").and_then(|result| string(result, "status"))?,
        "COVERED" | "BOUNDED_FAIL"
    ) {
        return None;
    }
    let witness = verify_bmc_indexed_debug_witness(&bundle).ok()??;
    if !witness.source_tir_recompiled
        || !witness.query_cnf_regenerated
        || !witness.indexed_attachments_verified
        || witness.vcd_verified
    {
        return None;
    }
    let data = render_data(&bundle, &witness)?;
    let (header, script) = PAGE.split_once("@@Q3A_DEBUG_DATA@@")?;
    let mut html = String::with_capacity(header.len() + data.len() + script.len());
    html.push_str(header);
    html.push_str(&data);
    html.push_str(script);
    let mut output = std::io::stdout().lock();
    // The reference streams its output through Windows text mode.
    let html = if cfg!(windows) {
        html.replace('\n', "\r\n")
    } else {
        html
    };
    Some(
        if output
            .write_all(html.as_bytes())
            .and_then(|()| output.flush())
            .is_ok()
        {
            ExitCode::SUCCESS
        } else {
            eprintln!("Q3A_DEBUG_ERROR cannot write debug view");
            ExitCode::from(3)
        },
    )
}

fn render_data(bundle: &VerifiedBundle, witness: &ReplayedBmcWitness) -> Option<String> {
    let m = bundle.manifest();
    let session = witness.debug_session.as_ref()?;
    let r = get(m, "resource_limits")?;
    let model_entry = get(m, "model")?;
    let model = String::from_utf8(
        bundle
            .read_artifact(string(model_entry, "path")?, TRACE_LIMIT)
            .ok()?,
    )
    .ok()?;
    let model = parse_tir_model_for_replay(&model).ok()?;
    let property_report = bundle
        .artifacts()
        .iter()
        .find(|(_, artifact)| artifact.role == "property_result")?;
    let property_report =
        String::from_utf8(bundle.read_artifact(property_report.0, SOURCE_LIMIT).ok()?).ok()?;
    if string(&parse(&property_report).ok()?, "schema_version")? != "Q3A-PROPERTY-RESULT-2" {
        return None;
    }
    let project = get(m, "project")?;
    let mut sources = BTreeMap::new();
    let mut source_bytes = 0_u64;
    for field in ["sources", "headers"] {
        if let Some(entries) = get(project, field) {
            for entry in entries.array().ok()? {
                let size = get(entry, "size_bytes")?.number().ok()?;
                source_bytes = source_bytes.checked_add(size)?;
                if source_bytes > SOURCE_LIMIT {
                    return None;
                }
                let source = String::from_utf8(
                    bundle
                        .read_artifact(string(entry, "snapshot_path")?, size)
                        .ok()?,
                )
                .ok()?;
                sources.entry(string(entry, "path")?).or_insert(source);
            }
        }
    }
    let indexed = session.indexed_trace.path.as_str();
    let trace_bytes = bundle.read_artifact(indexed, TRACE_LIMIT).ok()?;
    let indexed_size = trace_bytes.len();
    let mut trace = IndexedTrace::new(Cursor::new(trace_bytes)).ok()?;
    let count = u64::try_from(witness.frame_count).ok()?;
    let first = witness
        .candidate_frame
        .saturating_sub(16)
        .min(count.saturating_sub(32));
    let selected = session
        .indexed_trace
        .default_signals
        .iter()
        .map(String::as_str)
        .collect::<Vec<_>>();
    let mut initial = Vec::new();
    trace
        .write_window_json(&mut initial, first, (count - 1).min(first + 31), &selected)
        .ok()?;
    initial.push(b'\n');
    let initial = String::from_utf8(initial)
        .ok()?
        .replace('<', "\\u003c")
        .replace('>', "\\u003e")
        .replace('&', "\\u0026");
    let trace_name = indexed.rsplit('/').next()?;
    let run = BTreeMap::from([
        ("Algorithm", "bounded-model-checking".to_owned()),
        ("Bound", witness.bound.to_string()),
        ("Bundle", session.bundle_sha256.clone()),
        (
            "Decision limit",
            get(r, "decisions")?.number().ok()?.to_string(),
        ),
        ("Obligation", "bounded".to_owned()),
        (
            "Propagation limit",
            get(r, "propagations")?.number().ok()?.to_string(),
        ),
        ("Property", witness.property.clone()),
        ("Result", witness.result_status.clone()),
        ("Run", witness.run_id.clone()),
        ("Trace", trace_name.to_owned()),
        ("Witness frame", witness.candidate_frame.to_string()),
    ]);
    // Preserve the paired C++ viewer's log for a Rust encoder bundle. The
    // Rust entry point has separately verified the source and regenerated query.
    let encoder = get(m, "components")?
        .array()
        .ok()?
        .iter()
        .find(|component| string(component, "id") == Some("sat_bit_blaster"))?;
    let expected_encoder =
        q3aformal_sat::sha256_hex(include_bytes!("../../transition/src/lib.rs")).ok()?;
    if string(encoder, "source_sha256")? != expected_encoder {
        return None;
    }
    let vacuity = if witness.result_status == "BOUNDED_FAIL" {
        "Q3A_BUNDLE_BMC_VACUITY NONVACUOUS\n"
    } else {
        ""
    };
    let log = format!(
        "Q3A_BUNDLE_SOURCE_MODEL UNVERIFIED\nQ3A_BUNDLE_PROPERTY_SIGNALS VERIFIED\nQ3A_BUNDLE_MODEL_CONTEXT VERIFIED\nQ3A_BUNDLE_WAVEFORM_CAPTURE VERIFIED\nQ3A_BUNDLE_INDEXED_TRACE VERIFIED\n{vacuity}Q3A_BUNDLE_BMC_BOUNDARY_OBLIGATIONS UNVERIFIED\nQ3A_BUNDLE_BMC_WITNESS_QUERY UNVERIFIED\nQ3A_BUNDLE_TRACE_REPLAY VALIDATED frames={count} candidate_frame={}\nQ3A_BUNDLE_INTEGRITY VERIFIED\nQ3A_BUNDLE_RUN_ID \"{}\"\nQ3A_BUNDLE_RESULT_STATUS {}\nQ3A_BUNDLE_MODEL_SHA256 {}\nQ3A_BUNDLE_SCOPE REPLAYED_BMC_WITNESS_FOR_SERIALIZED_TIR\nQ3A_BUNDLE_STATUS REVALIDATED\n",
        witness.candidate_frame,
        witness.run_id.replace('\\', "\\\\").replace('"', "\\\""),
        witness.result_status,
        witness.model_sha256,
    );
    let mut signals = model.signals.iter().collect::<Vec<_>>();
    signals.sort_by_key(|signal| signal.name.as_str());
    let signals = signals
        .iter()
        .map(|signal| {
            format!(
                "{{\"name\":{},\"role\":{},\"width\":{},\"source\":{}}}",
                quote(&signal.name),
                quote(&signal.role),
                signal.width,
                location(&signal.location)
            )
        })
        .collect::<Vec<_>>()
        .join(",");
    let assumptions = model
        .properties
        .iter()
        .filter(|property| property.kind == "assume")
        .map(|property| property.name.as_str());
    let groups = session
        .default_groups
        .iter()
        .map(|(key, names)| {
            format!(
                "{}:{}",
                quote(key),
                strings(names.iter().map(String::as_str))
            )
        })
        .collect::<Vec<_>>()
        .join(",");
    Some(format!(
        "{{\"run\":{},\"sources\":{},\"assumptions\":{},\"clocks\":{},\"selected\":{},\"resets\":{{}},\"groups\":{{{groups}}},\"assertion\":{},\"signals\":[{signals}],\"indexedBytes\":{indexed_size},\"log\":{},\"initial\":{initial}}}",
        string_map(run),
        string_map(sources),
        strings(assumptions),
        strings(model.clocks.iter().map(String::as_str)),
        strings(selected),
        location(&session.default_source),
        quote(&log)
    ))
}

fn get<'a>(value: &'a JsonValue, field: &str) -> Option<&'a JsonValue> {
    value.at(field).ok()
}

fn string<'a>(value: &'a JsonValue, field: &str) -> Option<&'a str> {
    get(value, field)?.string().ok()
}

fn strings<'a>(values: impl IntoIterator<Item = &'a str>) -> String {
    format!(
        "[{}]",
        values.into_iter().map(quote).collect::<Vec<_>>().join(",")
    )
}

fn string_map(map: BTreeMap<&str, String>) -> String {
    let fields = map
        .iter()
        .map(|(key, value)| format!("{}:{}", quote(key), quote(value)))
        .collect::<Vec<_>>();
    format!("{{{}}}", fields.join(","))
}

fn location(location: &SourceLocation) -> String {
    format!(
        "{{\"file\":{},\"line\":{},\"column\":{}}}",
        quote(&location.file),
        location.line,
        location.column
    )
}

fn quote(value: &str) -> String {
    let mut output = String::with_capacity(value.len() + 2);
    output.push('"');
    for character in value.chars() {
        match character {
            '\\' | '"' => {
                output.push('\\');
                output.push(character);
            }
            '<' | '>' | '&' | '\0'..='\u{001f}' => {
                let _ = write!(output, "\\u{:04x}", character as u32);
            }
            _ => output.push(character),
        }
    }
    output.push('"');
    output
}
