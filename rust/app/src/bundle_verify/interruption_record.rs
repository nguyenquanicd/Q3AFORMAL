use q3aformal_json::{JsonValue, parse};
use std::collections::HashSet;
use std::fmt::Write as _;
use std::fs::File;
use std::io::{self, Read as _, Write as _};
use std::path::Path;
use std::process::ExitCode;

const MAX_RECORD_BYTES: u64 = 64 * 1024;
const MAX_TIMEOUT_MS: u64 = 86_400_000;
const MAX_PDR_DEPTH: u64 = 128;

pub(super) fn try_run(path: &Path) -> Option<ExitCode> {
    let file = File::open(path).ok()?;
    let metadata = file.metadata().ok()?;
    if !metadata.is_file() || metadata.len() > MAX_RECORD_BYTES {
        return None;
    }
    let mut content = Vec::new();
    file.take(MAX_RECORD_BYTES + 1)
        .read_to_end(&mut content)
        .ok()?;
    if content.len() as u64 > MAX_RECORD_BYTES {
        return None;
    }
    let record = parse(std::str::from_utf8(&content).ok()?).ok()?;
    let digest = q3aformal_sat::sha256_hex(&content).ok()?;
    let output = describe(&record, &digest)?;
    let output = if cfg!(windows) {
        output.replace('\n', "\r\n")
    } else {
        output
    };
    Some(match io::stdout().lock().write_all(output.as_bytes()) {
        Ok(()) => ExitCode::SUCCESS,
        Err(_) => ExitCode::FAILURE,
    })
}

fn describe(record: &JsonValue, digest: &str) -> Option<String> {
    let fields = record.object().ok()?;
    let status = record.at("status").ok()?.string().ok()?;
    let timed_out = status == "TIMEOUT";
    if record.at("schema_version").ok()?.number().ok()? != 1
        || record.at("exit_code").ok()?.number().ok()? != 1
        || (!timed_out && status != "CANCELLED")
        || !fields.keys().all(|name| {
            matches!(
                name.as_str(),
                "schema_version"
                    | "exit_code"
                    | "status"
                    | "elapsed_ms"
                    | "timeout_ms"
                    | "engine"
                    | "build_id"
                    | "source_set_sha256"
                    | "completed_work"
                    | "properties"
                    | "resolved_configuration"
            ) || (timed_out && name == "timeout_stage")
                || (!timed_out
                    && matches!(name.as_str(), "cancellation_stage" | "cancellation_cause"))
        })
    {
        return None;
    }
    let elapsed = record.at("elapsed_ms").ok()?.number().ok()?;
    if timed_out || fields.contains_key("timeout_ms") {
        let timeout = record.at("timeout_ms").ok()?.number().ok()?;
        if !(1..=MAX_TIMEOUT_MS).contains(&timeout) || (timed_out && elapsed < timeout) {
            return None;
        }
    }
    let stage_key = if timed_out {
        "timeout_stage"
    } else {
        "cancellation_stage"
    };
    let stage = record.at(stage_key).ok()?.string().ok()?;
    let loading = stage == "source_loading";
    let engine = fields
        .get("engine")
        .map_or(Ok(""), JsonValue::string)
        .ok()?;
    let build = record.at("build_id").ok()?.string().ok()?;
    let source = fields
        .get("source_set_sha256")
        .map_or(Ok(""), JsonValue::string)
        .ok()?;
    if !is_digest(build)
        || (loading && fields.contains_key("source_set_sha256"))
        || (!loading && !is_digest(source))
    {
        return None;
    }
    let cause = if timed_out {
        "deadline"
    } else {
        let cause = record.at("cancellation_cause").ok()?.string().ok()?;
        if !matches!(
            cause,
            "cancel_file" | "ctrl_c" | "ctrl_break" | "sigint" | "sigterm"
        ) {
            return None;
        }
        cause
    };
    let bounded_stage = matches!(stage, "bounded_query" | "witness_replay");
    if !(matches!(engine, "bmc" | "induction" | "pdr") || loading && engine.is_empty())
        || !(loading
            || stage == "elaboration"
            || stage == "induction_obligations" && engine == "induction"
            || bounded_stage && engine != "induction"
            || matches!(stage, "pdr_search" | "pdr_certificate") && engine == "pdr")
    {
        return None;
    }
    let properties = record.at("properties").ok()?.array().ok()?;
    let property = match properties {
        [] if loading && engine.is_empty() => "",
        [property] if !loading || !engine.is_empty() => {
            let name = property.at("name").ok()?.string().ok()?;
            if property.object().ok()?.len() != 2
                || property.at("status").ok()?.string().ok()? != status
                || name.is_empty()
                || !name.bytes().all(|byte| (0x21..=0x7e).contains(&byte))
            {
                return None;
            }
            name
        }
        _ => return None,
    };

    let work = record.at("completed_work").ok()?.array().ok()?;
    let mut seen = HashSet::new();
    for entry in work {
        let item = entry.string().ok()?;
        let allowed = match item {
            "project_loaded" => true,
            "model_elaborated" => seen.contains("project_loaded"),
            _ if !seen.contains("model_elaborated") => false,
            "induction_base_resolved" | "induction_step_resolved" => engine == "induction",
            "pdr_search_resolved" => engine == "pdr",
            _ if engine != "bmc" && !seen.contains("pdr_search_resolved") => false,
            "feasibility_decided" => true,
            "bounded_query_decided" => seen.contains("feasibility_decided"),
            "witness_replayed" => seen.contains("bounded_query_decided"),
            _ => false,
        };
        if !allowed || !seen.insert(item) {
            return None;
        }
    }
    if (loading && !seen.is_empty())
        || (!loading && !seen.contains("project_loaded"))
        || (!loading && stage != "elaboration" && !seen.contains("model_elaborated"))
        || (engine == "pdr"
            && (stage == "pdr_certificate" || bounded_stage)
            && !seen.contains("pdr_search_resolved"))
        || (stage == "witness_replay" && !seen.contains("bounded_query_decided"))
    {
        return None;
    }
    let mut output = String::new();
    if let Some(configuration) = fields.get("resolved_configuration") {
        if !seen.contains("model_elaborated") {
            return None;
        }
        let config_digest = validate_configuration(configuration, engine)?;
        writeln!(
            output,
            "Q3A_RUN_RESOLVED_CONFIGURATION_SHA256 {config_digest}"
        )
        .ok()?;
    }
    writeln!(output, "Q3A_RUN_RECORD_SHA256 {digest}").ok()?;
    writeln!(output, "Q3A_RUN_RECORDED_STATUS {status}").ok()?;
    writeln!(
        output,
        "Q3A_RUN_INTERRUPTION {cause} phase={stage} elapsed_ms={elapsed}"
    )
    .ok()?;
    if !property.is_empty() {
        let escaped = property.replace('\\', "\\\\").replace('"', "\\\"");
        writeln!(output, "Q3A_RUN_PROPERTY \"{escaped}\" engine={engine}").ok()?;
    }
    writeln!(output, "Q3A_RUN_BUILD_ID {build}").ok()?;
    if !loading {
        writeln!(output, "Q3A_RUN_SOURCE_SET_SHA256 {source}").ok()?;
    }
    for entry in work {
        writeln!(output, "Q3A_RUN_COMPLETED {}", entry.string().ok()?).ok()?;
    }
    output.push_str(
        "Q3A_RUN_EVIDENCE INTERRUPTION_METADATA_ONLY\nQ3A_RUN_RECORD_STATUS STRUCTURE_VALID\n",
    );
    Some(output)
}

fn validate_configuration<'a>(configuration: &'a JsonValue, engine: &str) -> Option<&'a str> {
    let manifest = configuration
        .at("project_manifest_sha256")
        .ok()?
        .string()
        .ok()?;
    let digest = configuration
        .at("configuration_sha256")
        .ok()?
        .string()
        .ok()?;
    let version = configuration.at("manifest_version").ok()?.number().ok()?;
    let goal = configuration.at("goal").ok()?.string().ok()?;
    if !is_digest(manifest)
        || !is_digest(digest)
        || !matches!(version, 1 | 2)
        || !(goal == "safety"
            || goal == "cover" && engine != "induction"
            || goal == "activation" && engine == "pdr")
        || configuration.object().ok()?.len() != if engine == "pdr" { 9 } else { 7 }
    {
        return None;
    }
    let number = |key| configuration.at(key).ok()?.number().ok();
    number("search_private_limit_bytes")?;
    number("search_physical_reserve_bytes")?;
    match engine {
        "pdr" => {
            if !(1..=MAX_PDR_DEPTH).contains(&number("maximum_depth")?)
                || number("maximum_search_queries")? == 0
                || number("minimum_feasibility_bound")? > MAX_PDR_DEPTH
            {
                return None;
            }
        }
        "induction" => {
            if !(1..=10_000).contains(&number("induction_depth")?) {
                return None;
            }
        }
        _ => {
            number("transition_count")?;
        }
    }
    Some(digest)
}

fn is_digest(value: &str) -> bool {
    value.len() == 64
        && value
            .bytes()
            .all(|byte| matches!(byte, b'0'..=b'9' | b'a'..=b'f'))
}
