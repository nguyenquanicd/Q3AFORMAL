use crate::memory_budget::MemoryBudget;
use q3aformal_json::{JsonValue, parse};
use q3aformal_model::{TIRModule, parse_tir_model_for_replay};
use q3aformal_sat::{DratLimits, sha256_hex, verify_drat_artifact_for_inputs};
use q3aformal_source_manager::{
    ProjectSourceSnapshot, capture_project_source_snapshot, lower_pdr_project_json,
};
use q3aformal_transition::{PdrInvariant, regenerate_product_pdr_obligations};
use std::collections::BTreeSet;
use std::ffi::OsString;
use std::fs;
use std::io::{self, Read};
use std::path::Path;
use std::process::ExitCode;

const MAX_CERTIFICATE_FILE_BYTES: u64 = 64 * 1024 * 1024;
const MAX_INVARIANT_LITERALS: usize = 1_000_000;

/// Verify the product's aggregate PDR artifacts only when Rust can regenerate
/// byte-identical query CNFs. Every unsupported or non-parity input stays on
/// the frozen reference implementation.
pub fn try_run(arguments: &[OsString]) -> Option<ExitCode> {
    if arguments.len() != 6
        || arguments[0] != "verify-pdr"
        || arguments[2] != "--property"
        || arguments[4] != "--evidence-dir"
    {
        return None;
    }
    let project = Path::new(arguments[1].to_str()?);
    let property_name = arguments[3].to_str()?;
    if property_name.is_empty()
        || !property_name
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || b"_.$-".contains(&byte))
    {
        return None;
    }
    let directory = Path::new(arguments[5].to_str()?);
    if !directory.is_dir() {
        return None;
    }

    let memory = MemoryBudget::new().ok()?;
    memory.check(0).ok()?;
    let before = capture_project_source_snapshot(project)?;
    if !eligible_snapshot(&before) {
        return None;
    }
    let serialized_model = lower_pdr_project_json(project)?;
    if serialized_model.len() > 1024 * 1024 {
        return None;
    }
    let Ok(model) = parse_tir_model_for_replay(&serialized_model) else {
        return None;
    };
    if !eligible_model(&model, &before) {
        return None;
    }
    let invariant_path = directory.join("invariant.txt");
    let invariant_contents =
        read_certificate(&invariant_path, MAX_CERTIFICATE_FILE_BYTES, &memory).ok()?;
    let invariant = parse_invariant(&invariant_contents, &serialized_model, property_name)?;
    let Ok(obligations) = regenerate_product_pdr_obligations(&model, property_name, &invariant)
    else {
        return None;
    };

    let mut checked_obligations = Vec::with_capacity(obligations.len());
    for obligation in obligations {
        let kind = format!("pdr-{}", obligation.kind);
        let query_path = directory.join(format!("{}.cnf", obligation.kind));
        let proof_path = directory.join(format!("{}.q3adrat", obligation.kind));
        let generated_query = obligation.cnf.to_dimacs().into_bytes();
        let saved_query =
            read_certificate(&query_path, generated_query.len() as u64, &memory).ok()?;
        if saved_query != generated_query {
            return None;
        }
        drop(saved_query);
        let proof = read_certificate(&proof_path, MAX_CERTIFICATE_FILE_BYTES, &memory).ok()?;
        let limits = DratLimits {
            maximum_memory_bytes: memory.remaining().ok()?,
            reported_memory_limit_bytes: memory.reported_limit(),
            ..DratLimits::default()
        };
        let checked = match verify_drat_artifact_for_inputs(
            kind.clone(),
            serialized_model.as_bytes(),
            &generated_query,
            &proof,
            limits,
        ) {
            Ok(result) => result,
            Err(_) => {
                return None;
            }
        };
        if !checked.accepted {
            if checked.resource_limited {
                return None;
            }
            eprintln!(
                "Q3A_PDR_CERTIFICATE REJECTED independent Rust DRAT check failed: {}",
                checked.message
            );
            return Some(ExitCode::from(3));
        }
        checked_obligations.push((
            kind,
            sha256_hex(&generated_query).ok()?,
            sha256_hex(&proof).ok()?,
        ));
    }
    let configuration = verify_run_configuration(
        directory,
        &before,
        &model,
        property_name,
        &serialized_model,
        &checked_obligations,
        &memory,
    )
    .ok()?;
    if capture_project_source_snapshot(project).as_ref() != Some(&before) {
        return None;
    }
    if let Some(digest) = configuration {
        println!("Q3A_PDR_RUN_CONFIGURATION VERIFIED sha256={digest}");
    }
    println!("Q3A_PDR_CERTIFICATE VERIFIED");
    if model
        .properties
        .iter()
        .any(|property| property.name == property_name && property.kind == "cover")
    {
        println!("Q3A_PDR_RESULT UNREACHABLE");
    }
    Some(ExitCode::SUCCESS)
}

/// Bound each read on the opened handle even if the file grows after stat.
fn read_certificate(path: &Path, maximum: u64, memory: &MemoryBudget) -> io::Result<Vec<u8>> {
    if !fs::symlink_metadata(path)?.file_type().is_file() {
        return Err(io::Error::other(
            "certificate artifact must be a regular file",
        ));
    }
    let file = fs::File::open(path)?;
    let size = file.metadata()?.len();
    if size > maximum {
        return Err(io::Error::other(
            "certificate artifact exceeds its read limit",
        ));
    }
    memory.check(size).map_err(io::Error::other)?;
    let mut contents = Vec::with_capacity(size as usize);
    file.take(size + 1).read_to_end(&mut contents)?;
    if contents.len() as u64 != size {
        return Err(io::Error::other(
            "certificate artifact changed size during the read",
        ));
    }
    Ok(contents)
}

/// Validate the product certificate's provenance record before accepting the
/// native Rust verification route. Missing records remain supported for older
/// certificate directories; malformed records delegate to the reference path.
fn verify_run_configuration(
    directory: &Path,
    snapshot: &ProjectSourceSnapshot,
    model: &TIRModule,
    property_name: &str,
    serialized_model: &str,
    checked_obligations: &[(String, String, String)],
    memory: &MemoryBudget,
) -> Result<Option<String>, ()> {
    let path = directory.join("run-configuration.json");
    match fs::symlink_metadata(&path) {
        Ok(_) => {}
        Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(None),
        Err(_) => return Err(()),
    }
    let contents = read_certificate(&path, MAX_CERTIFICATE_FILE_BYTES, memory).map_err(|_| ())?;
    let Ok(text) = std::str::from_utf8(&contents) else {
        return Err(());
    };
    let Ok(envelope) = parse(text) else {
        return Err(());
    };
    let Ok(model_hash) = sha256_hex(serialized_model.as_bytes()) else {
        return Err(());
    };
    if envelope
        .at("schema_version")
        .and_then(JsonValue::number)
        .ok()
        != Some(1)
        || envelope.at("model_sha256").and_then(JsonValue::string).ok() != Some(model_hash.as_str())
    {
        return Err(());
    }
    let Ok(records) = envelope.at("obligations").and_then(JsonValue::array) else {
        return Err(());
    };
    if records.len() != checked_obligations.len()
        || !records
            .iter()
            .zip(checked_obligations)
            .all(|(record, expected)| {
                record.at("kind").and_then(JsonValue::string).ok() == Some(expected.0.as_str())
                    && record.at("query_sha256").and_then(JsonValue::string).ok()
                        == Some(expected.1.as_str())
                    && record.at("proof_sha256").and_then(JsonValue::string).ok()
                        == Some(expected.2.as_str())
            })
    {
        return Err(());
    }
    let Ok(config) = envelope.at("run_configuration") else {
        return Err(());
    };
    let Some(property) = model
        .properties
        .iter()
        .find(|entry| entry.name == property_name)
    else {
        return Err(());
    };
    let manifest_version = config
        .at("manifest_version")
        .and_then(JsonValue::number)
        .ok();
    let depth = config.at("maximum_depth").and_then(JsonValue::number).ok();
    let expected_reset_policy = if model
        .signals
        .iter()
        .any(|signal| signal.role == "initial_predicate")
    {
        "frame zero follows the declared startup reset edges; induction steps omit the startup constraint"
    } else {
        "Q3A-P0-R0.9.1: synchronous reset is modeled in each transition; RTL initial state is unconstrained; generated $past history-valid state is false in base/BMC frame zero and arbitrary in the induction step"
    };
    if config.at("engine").and_then(JsonValue::string).ok() != Some("pdr")
        || config.at("property").and_then(JsonValue::string).ok() != Some(property_name)
        || config.at("property_kind").and_then(JsonValue::string).ok()
            != Some(property.kind.as_str())
        || config.at("goal").and_then(JsonValue::string).ok()
            != Some(if property.kind == "cover" {
                "cover"
            } else {
                "safety"
            })
        || config.at("clock").and_then(JsonValue::string).ok() != Some(property.clock.as_str())
        || config
            .at("source_set_sha256")
            .and_then(JsonValue::string)
            .ok()
            != Some(snapshot.source_set_sha256.as_str())
        || config
            .at("project_manifest_sha256")
            .and_then(JsonValue::string)
            .ok()
            != Some(snapshot.manifest.sha256.as_str())
        || manifest_version != Some(u64::from(snapshot.manifest_version))
        || config.at("top_module").and_then(JsonValue::string).ok()
            != Some(snapshot.top_module.as_str())
        || config
            .at("semantic_profile")
            .and_then(JsonValue::string)
            .ok()
            != Some(snapshot.profile_id.as_str())
        || config
            .at("reset_initial_policy")
            .and_then(JsonValue::string)
            .ok()
            != Some(expected_reset_policy)
        || !matches!(manifest_version, Some(1 | 2))
        || !matches!(depth, Some(1..=128))
        || config
            .at("maximum_search_queries")
            .and_then(JsonValue::number)
            .ok()
            .unwrap_or(0)
            == 0
        || config
            .at("minimum_feasibility_bound")
            .and_then(JsonValue::number)
            .ok()
            .unwrap_or(u64::MAX)
            > 128
        || config.at("workers").and_then(JsonValue::number).ok() != Some(1)
        || config
            .at("timeout_ms")
            .and_then(JsonValue::number)
            .ok()
            .unwrap_or(u64::MAX)
            > 86_400_000
    {
        return Err(());
    }
    for key in ["project_manifest_sha256", "build_id"] {
        let Ok(identity) = config.at(key).and_then(JsonValue::string) else {
            return Err(());
        };
        if identity.len() != 64
            || !identity
                .bytes()
                .all(|byte| byte.is_ascii_digit() || (b'a'..=b'f').contains(&byte))
        {
            return Err(());
        }
    }
    let assumptions: Vec<_> = model
        .properties
        .iter()
        .filter(|item| item.kind == "assume")
        .map(|item| item.name.clone())
        .collect();
    let valid = settings_match(config, "parameters", &snapshot.parameters)
        && settings_match(config, "macros", &snapshot.macros)
        && roster_match(config, "sources", &snapshot.sources)
        && roster_match(config, "headers", &snapshot.headers)
        && string_array_match(config, "include_dirs", &snapshot.include_dirs)
        && string_array_match(config, "assumptions", &assumptions)
        && config
            .at("search_private_limit_bytes")
            .and_then(JsonValue::number)
            .is_ok()
        && config
            .at("search_physical_reserve_bytes")
            .and_then(JsonValue::number)
            .is_ok();
    if !valid {
        return Err(());
    }
    sha256_hex(&contents).map(Some).map_err(|_| ())
}

fn settings_match(
    config: &JsonValue,
    field: &str,
    expected: &std::collections::BTreeMap<String, String>,
) -> bool {
    let Ok(saved) = config.at(field).and_then(JsonValue::object) else {
        return false;
    };
    saved.len() == expected.len()
        && expected.iter().all(|(key, value)| {
            saved
                .get(key)
                .and_then(|saved_value| saved_value.string().ok())
                == Some(value.as_str())
        })
}

fn roster_match(
    config: &JsonValue,
    field: &str,
    expected: &[q3aformal_source_manager::SnapshotFile],
) -> bool {
    let Ok(saved) = config.at(field).and_then(JsonValue::array) else {
        return false;
    };
    saved.len() == expected.len()
        && saved.iter().zip(expected).all(|(entry, file)| {
            entry.at("path").and_then(JsonValue::string).ok() == Some(file.relative_path.as_str())
                && entry.at("sha256").and_then(JsonValue::string).ok() == Some(file.sha256.as_str())
        })
}

fn string_array_match(config: &JsonValue, field: &str, expected: &[String]) -> bool {
    let Ok(saved) = config.at(field).and_then(JsonValue::array) else {
        return false;
    };
    saved.len() == expected.len()
        && saved
            .iter()
            .zip(expected)
            .all(|(value, expected)| value.string().ok() == Some(expected.as_str()))
}

fn eligible_snapshot(snapshot: &ProjectSourceSnapshot) -> bool {
    snapshot.manifest_version == 2
        && snapshot.profile_id == "Q3A-P0-R0.9.1"
        && snapshot.sources.len() == 1
        && snapshot.headers.is_empty()
        && snapshot.filelists.is_empty()
        && snapshot.parameters.is_empty()
        && snapshot.macros.is_empty()
        && snapshot.include_dirs.is_empty()
        && snapshot.external_source_root_count == 0
        && snapshot.manifest.contents.len() <= 1024 * 1024
        && snapshot.sources[0].contents.len() <= 1024 * 1024
}

fn eligible_model(model: &TIRModule, snapshot: &ProjectSourceSnapshot) -> bool {
    let has_initial_input = model.initial_values.iter().any(|initial| {
        model
            .signals
            .iter()
            .any(|signal| signal.name == initial.signal && signal.role == "input")
    });
    model.input_hash == snapshot.source_set_sha256
        && model.semantic_profile == snapshot.profile_id
        && model.name == snapshot.top_module
        && model.clocks.len() == 1
        && model.history_guards.is_empty()
        && !has_initial_input
        && !model.four_state_mixed_edges()
        && !model.four_state_falling_edge
}

fn parse_invariant(
    contents: &[u8],
    serialized_model: &str,
    property: &str,
) -> Option<PdrInvariant> {
    let text = std::str::from_utf8(contents).ok()?;
    if !text.ends_with('\n') {
        return None;
    }
    let mut lines = text.split_terminator('\n');
    let schema = lines.next()?;
    if !matches!(schema, "Q3A_PDR_INVARIANT 1" | "Q3A_PDR_INVARIANT 3") {
        return None;
    }
    let model_hash = lines.next()?;
    if model_hash != sha256_hex(serialized_model.as_bytes()).ok()?.as_str() {
        return None;
    }
    if lines.next()? != property {
        return None;
    }
    if schema == "Q3A_PDR_INVARIANT 3" && lines.next()? != "property-cone-v1" {
        return None;
    }
    let mut invariant = BTreeSet::new();
    let mut literal_count = 0_usize;
    for (clause_count, line) in lines.enumerate() {
        if line.len() > 512 * 1024 || clause_count >= MAX_INVARIANT_LITERALS {
            return None;
        }
        let mut clause = Vec::new();
        let mut previous = 0_u32;
        let mut ended = false;
        let mut tokens = line.split_ascii_whitespace();
        while let Some(token) = tokens.next() {
            let literal = token.parse::<i32>().ok()?;
            if literal == 0 {
                ended = tokens.next().is_none();
                break;
            }
            let index = literal.unsigned_abs();
            if index <= previous {
                return None;
            }
            previous = index;
            clause.push(literal);
            literal_count = literal_count.checked_add(1)?;
            if literal_count > MAX_INVARIANT_LITERALS {
                return None;
            }
        }
        if !ended || !invariant.insert(clause) {
            return None;
        }
    }
    Some(invariant)
}
