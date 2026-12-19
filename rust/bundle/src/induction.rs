//! Verify proof-only Rust k-induction bundles against regenerated queries.

use crate::bmc_witness::{
    recompile_source_snapshot, validate_assumption_names, validate_property_signals,
    validate_result_document,
};
use crate::{BUNDLE_SCHEMA, VerifiedBundle, verify_integrity};
use q3aformal_json::{JsonValue, parse};
use q3aformal_sat::{
    ARTIFACT_SCHEMA, CHECKER_ID, SolveLimits, artifact_checker_limits, sha256_hex,
    verify_drat_artifact_for_inputs,
};
use q3aformal_transition::{
    InductionConclusion, bounded_assumptions_boundary_incomplete, check_direct_k_induction,
    induction_assertion_horizon,
};
use std::fs::File;
use std::io::Read;
use std::path::Path;

const MAX_METADATA: u64 = 4 * 1024 * 1024;
const MAX_EVIDENCE: u64 = 64 * 1024 * 1024;
const MAX_SOURCE_BYTES: u64 = 1024 * 1024;
const MAX_SOURCES: usize = 32;
pub const INDUCTION_BUNDLE_LIMITS: SolveLimits = SolveLimits {
    decisions: 10_000,
    propagations: 1_000_000,
    restart_search: false,
};
const ALGORITHM: &str = "k-induction";
const STATUS: &str = "PROVEN";

pub fn induction_query_kind(depth: u64, phase: &str) -> String {
    if depth == 1 {
        format!("induction-{phase}")
    } else {
        format!("induction-k{depth}-{phase}")
    }
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct VerifiedInductionProof {
    pub run_id: String,
    pub property: String,
    pub model_sha256: String,
    pub depth: u64,
    pub feasibility_bound: u64,
    pub drat_records: u64,
}

/// Only the current Rust encoder's proof-only bundles use this route;
/// older encoder fingerprints and other result classes retain the reference path.
pub fn verify_induction_proven_bundle(
    directory: &Path,
) -> Option<Result<VerifiedInductionProof, String>> {
    let mut bytes = Vec::new();
    File::open(directory.join("manifest.json"))
        .ok()?
        .take(MAX_METADATA + 1)
        .read_to_end(&mut bytes)
        .ok()?;
    if bytes.len() as u64 > MAX_METADATA {
        return None;
    }
    let manifest = parse(std::str::from_utf8(&bytes).ok()?).ok()?;
    if string(&manifest, "schema_version").ok()? != BUNDLE_SCHEMA
        || string(&manifest, "command").ok()? != ALGORITHM
        || string(manifest.at("result").ok()?, "status").ok()? != STATUS
        || !string(manifest.at("build").ok()?, "id")
            .ok()?
            .starts_with("q3aformal-rust-")
    {
        return None;
    }
    let encoder = fingerprint(include_bytes!("../../transition/src/lib.rs")).ok()?;
    if component(&manifest, "sat_bit_blaster").is_ok_and(|digest| digest != encoder) {
        return None;
    }
    Some(verify_integrity(directory).and_then(|bundle| verify(&bundle, &encoder)))
}

fn verify(bundle: &VerifiedBundle, encoder: &str) -> Result<VerifiedInductionProof, String> {
    let manifest = bundle.manifest();
    let result = manifest.at("result")?;
    require_string(manifest, "command", ALGORITHM)?;
    require_string(result, "status", STATUS)?;
    require_string(result, "algorithm", ALGORITHM)?;
    require_string(result, "vacuity", "NOT_APPLICABLE")?;
    let limits = manifest.at("resource_limits")?;
    if limits.at("decisions")?.number()? != INDUCTION_BUNDLE_LIMITS.decisions
        || limits.at("propagations")?.number()? != INDUCTION_BUNDLE_LIMITS.propagations
        || limits.at("zero_means_unlimited")? != &JsonValue::Bool(true)
    {
        return Err(
            "bundle induction resource limits differ from the native proof profile".to_owned(),
        );
    }
    let property_name = string(result, "property")?;
    let depth = result.at("bound")?.number()?;
    if !(1..=8).contains(&depth) || component(manifest, "sat_bit_blaster")? != encoder {
        return Err("bundle induction depth or SAT encoder is unsupported".to_owned());
    }
    let checker = manifest.at("checker")?;
    let checker_fingerprint = fingerprint(include_bytes!("../../sat/src/drat.rs"))?;
    require_string(checker, "id", CHECKER_ID)?;
    require_string(
        checker,
        "proof_artifact_schema",
        &ARTIFACT_SCHEMA.to_string(),
    )?;
    require_string(checker, "fingerprint_sha256", &checker_fingerprint)?;
    if component(manifest, "proof_checker")? != checker_fingerprint {
        return Err("bundle proof checker component disagrees with its checker".to_owned());
    }
    let model_record = manifest.at("model")?;
    let project = manifest.at("project")?;
    let sources = project.at("sources")?.array()?;
    if !(1..=MAX_SOURCES).contains(&sources.len())
        || !sources
            .iter()
            .try_fold(0_u64, |total, source| {
                total.checked_add(source.at("size_bytes").ok()?.number().ok()?)
            })
            .is_some_and(|total| total <= MAX_SOURCE_BYTES)
        || bundle
            .artifacts()
            .values()
            .any(|record| record.role == "rtl_filelist")
        || project
            .object()?
            .get("headers")
            .is_some_and(|value| !value.array().is_ok_and(|headers| headers.is_empty()))
    {
        return Err("bundled induction sources exceed the native proof envelope".to_owned());
    }
    artifact(
        bundle,
        "source-snapshot/project.q3a",
        "project_manifest",
        MAX_SOURCE_BYTES,
    )?;
    require_string(model_record, "path", "model/model.json")?;
    let model_hash = string(model_record, "sha256")?;
    let model_bytes = artifact(bundle, "model/model.json", "canonical_tir", MAX_EVIDENCE)?;
    if model_record.at("size_bytes")?.number()? != model_bytes.len() as u64
        || model_hash != fingerprint(&model_bytes)?
    {
        return Err("bundle induction model identity disagrees with its artifact".to_owned());
    }
    let model = recompile_source_snapshot(bundle, &model_bytes, true, true)?
        .ok_or_else(|| "induction source snapshot is outside the Rust proof profile".to_owned())?;
    if model.signals.len() > 32
        || model
            .signals
            .iter()
            .try_fold(0_u64, |sum, signal| sum.checked_add(signal.width))
            .is_none_or(|sum| sum > 128)
        || model.combinational_equations.len() + model.next_state_equations.len() > 64
    {
        return Err("bundle induction model exceeds the native proof envelope".to_owned());
    }
    let profile = manifest.at("profile")?;
    require_string(model_record, "schema_version", &model.schema_version)?;
    require_string(project, "top_module", &model.name)?;
    require_string(profile, "id", &model.semantic_profile)?;
    require_string(profile, "source_set_sha256", &model.input_hash)?;
    let property = model
        .properties
        .iter()
        .find(|property| property.name == property_name && property.kind == "assert")
        .ok_or_else(|| "induction assertion is missing from the bundled model".to_owned())?;
    let sampling = manifest.at("sampling_context")?;
    require_string(sampling, "clock", &property.clock)?;
    require_string(sampling, "edge", "posedge")?;
    let assumptions: Vec<_> = model
        .properties
        .iter()
        .filter(|property| property.kind == "assume")
        .map(|property| property.name.as_str())
        .collect();
    validate_assumption_names(manifest.at("assumptions")?.array()?, &assumptions)?;
    let property_path = format!("properties/{property_name}/property.json");
    let property_result = json_artifact(bundle, &property_path, "property_result")?;
    let summary = json_artifact(bundle, "summary.json", "run_summary")?;
    validate_result_document(
        &property_result,
        "Q3A-PROPERTY-RESULT-2",
        property_name,
        STATUS,
        ALGORITHM,
        &assumptions,
    )?;
    validate_result_document(
        &summary,
        "Q3A-RUN-SUMMARY-1",
        property_name,
        STATUS,
        ALGORITHM,
        &assumptions,
    )?;
    validate_property_signals(&property_result, &model, property)?;
    let run_id = string(manifest, "run_id")?;
    require_string(&summary, "run_id", run_id)?;
    require_string(&summary, "model_sha256", model_hash)?;
    for key in ["detail", "vacuity", "boundary_obligations"] {
        require_string(&summary, key, string(result, key)?)?;
    }
    verify_run_configuration(bundle, property_name, &property.clock, depth, &assumptions)?;
    let queries = manifest.at("queries")?.array()?;
    let property_queries = property_result.at("queries")?.array()?;
    let summary_queries = summary.at("queries")?.array()?;
    if [queries, property_queries, summary_queries]
        .iter()
        .any(|queries| queries.len() != 2)
    {
        return Err("proven induction bundle requires exactly base and step queries".to_owned());
    }
    let generated = check_direct_k_induction(&model, property_name, depth, INDUCTION_BUNDLE_LIMITS)
        .map_err(|error| error.to_string())?;
    if generated.conclusion != InductionConclusion::Proven {
        return Err(
            "induction query re-execution did not certify feasibility, base and step".to_owned(),
        );
    }
    let feasibility_bound = generated.initial_feasibility.transitions;
    let incomplete =
        induction_assertion_horizon(&model, property).map_err(|error| error.to_string())? != 0
            || bounded_assumptions_boundary_incomplete(&model, feasibility_bound)
                .map_err(|error| error.to_string())?;
    require_string(
        result,
        "boundary_obligations",
        if incomplete { "INCOMPLETE" } else { "COMPLETE" },
    )?;
    let mut drat_records = 0;
    for (index, (id, regenerated)) in [("base", generated.base), ("step", generated.step)]
        .into_iter()
        .enumerate()
    {
        let query = &queries[index];
        let kind = induction_query_kind(depth, id);
        let path = format!("queries/{property_name}.{id}.cnf");
        let proof_path = format!("properties/{property_name}/{id}.q3adrat");
        let digest = string(query, "cnf_sha256")?;
        for document in [query, &property_queries[index], &summary_queries[index]] {
            for (key, expected) in [
                ("id", id),
                ("kind", kind.as_str()),
                ("status", "UNSAT_CHECKED"),
                ("cnf_sha256", digest),
            ] {
                require_string(document, key, expected)?;
            }
        }
        require_string(query, "algorithm", ALGORITHM)?;
        require_string(query, "property", property_name)?;
        require_string(query, "cnf_path", &path)?;
        require_string(&property_queries[index], "cnf_path", &path)?;
        if query.at("bound")?.number()? != depth {
            return Err(format!(
                "saved {id} induction query depth disagrees with the proof"
            ));
        }
        let saved_query = artifact(bundle, &path, "query_cnf", MAX_EVIDENCE)?;
        if digest != fingerprint(&saved_query)?
            || regenerated
                .as_ref()
                .and_then(|entry| entry.query_cnf.as_deref())
                != Some(saved_query.as_slice())
        {
            return Err(format!(
                "regenerated induction query CNF differs from the saved {id} obligation"
            ));
        }
        let proof = artifact(bundle, &proof_path, "checked_drat_proof", MAX_EVIDENCE)?;
        let checked = verify_drat_artifact_for_inputs(
            &kind,
            model_bytes.as_slice(),
            &saved_query,
            proof.as_slice(),
            artifact_checker_limits(&kind),
        )
        .map_err(|error| error.to_string())?;
        if !checked.accepted || checked.proof_records == 0 {
            return Err(format!(
                "saved {id} induction proof was rejected: {}",
                checked.message
            ));
        }
        drat_records += checked.proof_records;
    }
    let ordinary = [
        "project_manifest",
        "rtl_source",
        "rtl_filelist",
        "canonical_tir",
        "run_configuration",
        "property_result",
        "run_summary",
        "query_cnf",
        "checked_drat_proof",
    ];
    if bundle
        .artifacts()
        .values()
        .any(|record| !ordinary.contains(&record.role.as_str()))
        || bundle
            .artifacts()
            .values()
            .filter(|record| record.role == "checked_drat_proof")
            .count()
            != 2
        || bundle
            .artifacts()
            .values()
            .filter(|record| record.role == "query_cnf")
            .count()
            != 2
    {
        return Err("proven induction bundle contains unexpected evidence".to_owned());
    }
    Ok(VerifiedInductionProof {
        run_id: run_id.to_owned(),
        property: property_name.to_owned(),
        model_sha256: model_hash.to_owned(),
        depth,
        feasibility_bound,
        drat_records,
    })
}

fn verify_run_configuration(
    bundle: &VerifiedBundle,
    property: &str,
    clock: &str,
    depth: u64,
    assumptions: &[&str],
) -> Result<(), String> {
    let config = json_artifact(
        bundle,
        "reports/run-configuration.json",
        "run_configuration",
    )?;
    let manifest = bundle.manifest();
    let project = manifest.at("project")?;
    let profile = manifest.at("profile")?;
    let build = manifest.at("build")?;
    for (key, expected) in [
        ("engine", "induction"),
        ("property", property),
        ("property_kind", "assert"),
        ("goal", "safety"),
        ("clock", clock),
        ("top_module", string(project, "top_module")?),
        ("source_set_sha256", string(profile, "source_set_sha256")?),
        ("semantic_profile", string(profile, "id")?),
        (
            "project_manifest_sha256",
            string(project, "manifest_sha256")?,
        ),
        (
            "reset_initial_policy",
            string(manifest, "reset_initial_policy")?,
        ),
    ] {
        require_string(&config, key, expected)?;
    }
    let build_id = string(&config, "build_id")?;
    if build_id != string(build, "id")? && build_id != string(build, "executable_sha256")? {
        return Err("bundle induction run configuration has a different build identity".to_owned());
    }
    let version = config.at("manifest_version")?.number()?;
    if version != 2
        || config.at("induction_depth")?.number()? != depth
        || config.at("workers")?.number()? != 1
        || !config.at("parameters")?.object()?.is_empty()
        || !config.at("macros")?.object()?.is_empty()
        || !config.at("include_dirs")?.array()?.is_empty()
        || !config.at("headers")?.array()?.is_empty()
    {
        return Err(
            "bundle induction run configuration has an unsupported manifest or depth".to_owned(),
        );
    }
    require_string(
        project,
        "manifest_schema",
        &format!("Q3AFORMAL_PROJECT_{version}"),
    )?;
    let actual_sources = config.at("sources")?.array()?;
    let expected_sources = project.at("sources")?.array()?;
    if actual_sources.len() != expected_sources.len() {
        return Err("bundle induction run configuration has a different source roster".to_owned());
    }
    for (actual, expected) in actual_sources.iter().zip(expected_sources) {
        for key in ["path", "sha256"] {
            require_string(actual, key, string(expected, key)?)?;
        }
    }
    validate_assumption_names(config.at("assumptions")?.array()?, assumptions)
}

fn component<'a>(manifest: &'a JsonValue, id: &str) -> Result<&'a str, String> {
    let mut matches = manifest
        .at("components")?
        .array()?
        .iter()
        .filter(|entry| string(entry, "id").ok() == Some(id));
    let entry = matches
        .next()
        .ok_or_else(|| format!("bundle component {id} is missing"))?;
    if matches.next().is_some() {
        return Err(format!("bundle component {id} is duplicated"));
    }
    string(entry, "source_sha256")
}

fn artifact(
    bundle: &VerifiedBundle,
    path: &str,
    role: &str,
    limit: u64,
) -> Result<Vec<u8>, String> {
    if !bundle
        .artifacts()
        .get(path)
        .is_some_and(|record| record.role == role)
    {
        return Err(format!(
            "bundle artifact is missing or has an unexpected role: {path}"
        ));
    }
    bundle.read_artifact(path, limit)
}

fn json_artifact(bundle: &VerifiedBundle, path: &str, role: &str) -> Result<JsonValue, String> {
    let bytes = artifact(bundle, path, role, MAX_METADATA)?;
    parse(std::str::from_utf8(&bytes).map_err(|error| error.to_string())?)
        .map_err(|error| error.to_string())
}

fn string<'a>(value: &'a JsonValue, key: &str) -> Result<&'a str, String> {
    value.at(key)?.string()
}

fn require_string(value: &JsonValue, key: &str, expected: &str) -> Result<(), String> {
    if string(value, key)? != expected {
        return Err(format!("bundle induction metadata differs on {key}"));
    }
    Ok(())
}

fn fingerprint(bytes: &[u8]) -> Result<String, String> {
    sha256_hex(bytes).map_err(|error| error.to_string())
}
