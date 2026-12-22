//! Semantic revalidation for a deliberately bounded BMC witness-bundle slice.

use crate::{VerifiedBundle, verify_integrity};
use q3aformal_json::{JsonValue, parse};
use q3aformal_model::{
    PropertySignalIndex, SourceLocation, TIRModule, TIRProperty, antecedent_history_guard,
    parse_tir_model_for_replay, serialize_tir,
};
use q3aformal_sat::{
    ARTIFACT_SCHEMA, CHECKER_ID, SatStatus, SolveLimits, artifact_checker_limits, sha256_hex,
    verify_drat_artifact_for_inputs,
};
use q3aformal_transition::{
    bounded_assertion_horizon, bounded_assumptions_boundary_incomplete, bounded_cover_horizon,
    check_bounded_assertion_activation, check_bounded_environment,
    check_bounded_environment_with_query_cnf, check_direct_assertion_with_query_cnf,
    check_direct_cover_with_query_cnf, encode_bounded_cover_query, encode_direct_assertion_query,
    induction_feasibility_bound, supports_bmc_counterexample_replay, supports_bmc_cover_replay,
    validate_bmc_counterexample, validate_bmc_cover_witness,
};
use std::collections::{BTreeMap, BTreeSet};
use std::fs;
use std::io::Read;
use std::path::Path;
use std::sync::Arc;

#[path = "indexed_bmc_attachment.rs"]
mod indexed_bmc_attachment;

const BUNDLE_SCHEMA: &str = "Q3A-RUN-BUNDLE-1";
const MAX_MODEL_BYTES: u64 = 64 * 1024 * 1024;
const MAX_RESULT_BYTES: u64 = 16 * 1024 * 1024;
const MAX_TRACE_BYTES: u64 = 64 * 1024 * 1024;
const MAX_QUERY_BYTES: u64 = 64 * 1024 * 1024;
const MAX_PROOF_BYTES: u64 = 64 * 1024 * 1024;
const MAX_MANIFEST_BYTES: u64 = 64 * 1024 * 1024;
const MAX_TRANSITIONS: u64 = 64;
const MAX_FRAME_BITS: u64 = 131_072;
const MAX_INDUCTION_FEASIBILITY_TRANSITIONS: u64 = 10_000;
const MAX_INDUCTION_FEASIBILITY_FRAME_BITS: u64 = 4_000_000;
const RUN_CONFIGURATION_PATH: &str = "reports/run-configuration.json";
pub const INDUCTION_CONTRADICTION_DETAIL: &str =
    "induction model or assumptions are inconsistent before the proof obligations";
const PRODUCT_BMC_LIMITS: SolveLimits = SolveLimits {
    decisions: 10_000,
    propagations: 1_000_000,
    restart_search: false,
};

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ReplayedBmcWitness {
    pub run_id: String,
    pub property: String,
    pub result_status: String,
    pub model_sha256: String,
    pub bound: u64,
    pub candidate_frame: u64,
    pub frame_count: usize,
    pub source_tir_recompiled: bool,
    pub query_cnf_regenerated: bool,
    pub indexed_attachments_verified: bool,
    pub vcd_verified: bool,
    pub debug_session: Option<ReplayedBmcDebugSession>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ReplayedBmcDebugSession {
    pub bundle_sha256: String,
    pub indexed_trace: ReplayedIndexedTrace,
    pub known_signals: BTreeSet<String>,
    pub default_groups: BTreeMap<String, Vec<String>>,
    pub known_sources: BTreeSet<String>,
    pub signal_sources: BTreeMap<String, SourceLocation>,
    pub default_source: SourceLocation,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ReplayedIndexedTrace {
    pub path: String,
    pub sha256: String,
    pub captured_signals: Vec<String>,
    pub default_signals: Vec<String>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ReexecutedBmcPass {
    pub run_id: String,
    pub property: String,
    pub result_status: String,
    pub model_sha256: String,
    pub bound: u64,
    pub variables: u32,
    pub clauses: usize,
    pub drat_records: u64,
    pub archived_drat_verified: bool,
    pub run_configuration_sha256: Option<String>,
    pub induction_depth: Option<u64>,
    pub boundary_incomplete: bool,
    pub query_cnf_regenerated: bool,
}

/// Verify an eligible BMC `BOUNDED_FAIL` bundle. Unsupported bundle classes
/// return `None` so the product front door can use the reference verifier.
/// Once the manifest identifies this result class, integrity or replay errors
/// are returned and must not be hidden by falling back.
pub fn verify_bmc_failure_bundle(
    bundle_directory: &Path,
) -> Option<Result<ReplayedBmcWitness, String>> {
    verify_bmc_witness_bundle(bundle_directory, "BOUNDED_FAIL")
}

/// Verify an eligible BMC `COVERED` bundle by independently replaying its
/// saved witness and regenerating the saved query. For Rust-authored bundles,
/// the verifier also recompiles the source snapshot to the exact saved T-IR.
pub fn verify_bmc_cover_bundle(
    bundle_directory: &Path,
) -> Option<Result<ReplayedBmcWitness, String>> {
    verify_bmc_witness_bundle(bundle_directory, "COVERED")
}

/// Replay an eligible witness from an already verified bundle inventory.
/// Artifact reads still verify their digests against this inventory.
pub fn verify_bmc_indexed_debug_witness(
    bundle: &VerifiedBundle,
) -> Result<Option<ReplayedBmcWitness>, String> {
    let manifest = bundle.manifest();
    let Ok(result) = manifest.at("result") else {
        return Ok(None);
    };
    if string_field(manifest, "command").ok() != Some("bmc")
        || string_field(result, "algorithm").ok() != Some("bounded-model-checking")
    {
        return Ok(None);
    }
    match string_field(result, "status").ok() {
        Some("BOUNDED_FAIL") => verify_bmc_witness(bundle, false),
        Some("COVERED") => verify_bmc_witness(bundle, true),
        _ => Ok(None),
    }
}

fn verify_bmc_witness_bundle(
    bundle_directory: &Path,
    expected_status: &str,
) -> Option<Result<ReplayedBmcWitness, String>> {
    if !bundle_directory.is_dir() {
        return None;
    }
    let manifest_path = bundle_directory.join("manifest.json");
    let metadata = fs::metadata(&manifest_path).ok()?;
    if !metadata.is_file() || metadata.len() > MAX_MANIFEST_BYTES {
        return None;
    }
    let mut manifest_bytes = Vec::new();
    manifest_bytes
        .try_reserve_exact(usize::try_from(metadata.len()).ok()?)
        .ok()?;
    let file = fs::File::open(&manifest_path).ok()?;
    file.take(MAX_MANIFEST_BYTES + 1)
        .read_to_end(&mut manifest_bytes)
        .ok()?;
    if manifest_bytes.len() as u64 != metadata.len()
        || manifest_bytes.len() as u64 > MAX_MANIFEST_BYTES
    {
        return None;
    }
    let manifest_text = std::str::from_utf8(&manifest_bytes).ok()?;
    let manifest = parse(manifest_text).ok()?;
    if string_field(&manifest, "schema_version").ok()? != BUNDLE_SCHEMA
        || string_field(&manifest, "command").ok()? != "bmc"
        || string_field(manifest.at("result").ok()?, "status").ok()? != expected_status
        || string_field(manifest.at("result").ok()?, "algorithm").ok()? != "bounded-model-checking"
    {
        return None;
    }
    match verify_integrity(bundle_directory) {
        Err(error) => Some(Err(error)),
        Ok(bundle) => match verify_bmc_witness(&bundle, expected_status == "COVERED") {
            Ok(Some(witness)) => Some(Ok(witness)),
            Ok(None) => None,
            Err(error) => Some(Err(error)),
        },
    }
}

/// Rebuild the saved BMC query from Rust-generated T-IR and solve it again.
/// Only Rust-authored PASS bundles are claimed by this path; other bundle
/// producers remain eligible for the reference verifier.
pub fn verify_bmc_pass_bundle(
    bundle_directory: &Path,
) -> Option<Result<ReexecutedBmcPass, String>> {
    verify_bmc_unsat_bundle(bundle_directory, "BOUNDED_PASS", Some("assert"), false)
}

/// Verify a Rust-authored bounded cover miss by regenerating its exact cover
/// query and checking the retained DRAT artifact.
pub fn verify_bmc_cover_miss_bundle(
    bundle_directory: &Path,
) -> Option<Result<ReexecutedBmcPass, String>> {
    verify_bmc_unsat_bundle(bundle_directory, "UNKNOWN", Some("cover"), false)
}

/// Revalidate an environment contradiction before a property query.
/// Legacy bundles are eligible when Rust reproduces their exact query and
/// independently verifies a newly generated DRAT proof.
pub fn verify_bmc_contradiction_bundle(
    bundle_directory: &Path,
) -> Option<Result<ReexecutedBmcPass, String>> {
    verify_bmc_unsat_bundle(
        bundle_directory,
        "INCONSISTENT_MODEL_OR_ASSUMPTIONS",
        None,
        false,
    )
}

/// Revalidate the BMC-shaped infeasibility archive emitted by k-induction.
pub fn verify_induction_contradiction_bundle(
    bundle_directory: &Path,
) -> Option<Result<ReexecutedBmcPass, String>> {
    verify_bmc_unsat_bundle(
        bundle_directory,
        "INCONSISTENT_MODEL_OR_ASSUMPTIONS",
        None,
        true,
    )
}

fn verify_bmc_unsat_bundle(
    bundle_directory: &Path,
    expected_status: &str,
    expected_property_kind: Option<&str>,
    induction_only: bool,
) -> Option<Result<ReexecutedBmcPass, String>> {
    if !bundle_directory.is_dir() {
        return None;
    }
    let manifest_path = bundle_directory.join("manifest.json");
    let metadata = fs::metadata(&manifest_path).ok()?;
    if !metadata.is_file() || metadata.len() > MAX_MANIFEST_BYTES {
        return None;
    }
    let mut manifest_bytes = Vec::new();
    manifest_bytes
        .try_reserve_exact(usize::try_from(metadata.len()).ok()?)
        .ok()?;
    fs::File::open(&manifest_path)
        .ok()?
        .take(MAX_MANIFEST_BYTES + 1)
        .read_to_end(&mut manifest_bytes)
        .ok()?;
    if manifest_bytes.len() as u64 != metadata.len()
        || manifest_bytes.len() as u64 > MAX_MANIFEST_BYTES
    {
        return None;
    }
    let manifest_text = std::str::from_utf8(&manifest_bytes).ok()?;
    let manifest = parse(manifest_text).ok()?;
    let build_id = string_field(manifest.at("build").ok()?, "id").ok()?;
    let rust_build = build_id.starts_with("q3aformal-rust-");
    let legacy_contradiction = expected_property_kind.is_none()
        && build_id.len() == 64
        && build_id.bytes().all(|byte| byte.is_ascii_hexdigit());
    let result = manifest.at("result").ok()?;
    let induction_marker =
        rust_build && string_field(result, "detail").ok() == Some(INDUCTION_CONTRADICTION_DETAIL);
    let has_configuration = manifest
        .at("artifacts")
        .ok()?
        .array()
        .ok()?
        .iter()
        .any(|entry| {
            string_field(entry, "path").ok() == Some(RUN_CONFIGURATION_PATH)
                || string_field(entry, "role").ok() == Some("run_configuration")
        });
    if string_field(&manifest, "schema_version").ok()? != BUNDLE_SCHEMA
        || string_field(&manifest, "command").ok()? != "bmc"
        || string_field(manifest.at("result").ok()?, "status").ok()? != expected_status
        || string_field(manifest.at("result").ok()?, "algorithm").ok()? != "bounded-model-checking"
        || (!rust_build && !legacy_contradiction)
        || (induction_only && !induction_marker && !(legacy_contradiction && has_configuration))
    {
        return None;
    }

    match verify_integrity(bundle_directory) {
        Err(error) => Some(Err(error)),
        Ok(bundle) => {
            match verify_bmc_unsat_query(
                &bundle,
                expected_status,
                expected_property_kind,
                legacy_contradiction,
                induction_only || induction_marker,
            ) {
                Ok(pass) => Some(Ok(pass)),
                // C++ retains authority for archives outside exact Rust parity.
                Err(_) if legacy_contradiction => None,
                Err(error) => Some(Err(error)),
            }
        }
    }
}

fn verify_bmc_unsat_query(
    bundle: &VerifiedBundle,
    expected_status: &str,
    expected_property_kind: Option<&str>,
    legacy_contradiction: bool,
    require_induction_configuration: bool,
) -> Result<ReexecutedBmcPass, String> {
    let manifest = bundle.manifest();
    let result = manifest.at("result")?;
    let run_id = string_field(manifest, "run_id")?.to_owned();
    let property_name = string_field(result, "property")?.to_owned();
    let result_status = string_field(result, "status")?;
    let algorithm = string_field(result, "algorithm")?;
    let bound = result.at("bound")?.number()?;
    if result_status != expected_status || algorithm != "bounded-model-checking" {
        return Err("bundle result is not the expected bounded UNSAT result".to_owned());
    }
    let maximum_bound = if require_induction_configuration {
        MAX_INDUCTION_FEASIBILITY_TRANSITIONS
    } else {
        MAX_TRANSITIONS
    };
    if bound > maximum_bound {
        return Err("PASS bundle is outside the Rust reexecution envelope".to_owned());
    }
    let contradiction = expected_property_kind.is_none();
    let expect_cover = expected_property_kind == Some("cover");
    let profile = manifest.at("profile")?;
    let profile_id = string_field(profile, "id")?;
    let source_hash = string_field(profile, "source_set_sha256")?;
    let project = manifest.at("project")?;
    let top_module = string_field(project, "top_module")?;
    let model_identity = manifest.at("model")?;
    let model_path = string_field(model_identity, "path")?;
    let model_record = bundle
        .artifacts()
        .get(model_path)
        .ok_or_else(|| format!("bundle model artifact is missing: {model_path}"))?;
    let model_hash = string_field(model_identity, "sha256")?.to_owned();
    let model_size = model_identity.at("size_bytes")?.number()?;
    if model_record.role != "canonical_tir"
        || model_record.sha256 != model_hash
        || model_record.size_bytes != model_size
    {
        return Err("bundle model artifact identity disagrees with its metadata".to_owned());
    }
    if model_size > MAX_MODEL_BYTES {
        return Err("saved T-IR exceeds the Rust PASS reexecution limit".to_owned());
    }
    let model_bytes = bundle.read_artifact(model_path, MAX_MODEL_BYTES)?;
    let model_text =
        std::str::from_utf8(&model_bytes).map_err(|_| "saved T-IR is not UTF-8".to_owned())?;
    let model = parse_tir_model_for_replay(model_text)?;
    if model.name != top_module
        || model.semantic_profile != profile_id
        || model.input_hash != source_hash
        || model.schema_version != string_field(model_identity, "schema_version")?
    {
        return Err("saved T-IR identity disagrees with the project metadata".to_owned());
    }
    let assumptions: Vec<_> = model
        .properties
        .iter()
        .filter(|item| item.kind == "assume")
        .map(|item| item.name.as_str())
        .collect();
    validate_assumption_names(manifest.at("assumptions")?.array()?, &assumptions)?;
    recompile_source_snapshot(
        bundle,
        model_bytes.as_slice(),
        !assumptions.is_empty(),
        false,
    )?;
    let property = model
        .properties
        .iter()
        .find(|candidate| {
            candidate.name == property_name
                && expected_property_kind.map_or_else(
                    || matches!(candidate.kind.as_str(), "assert" | "cover"),
                    |kind| candidate.kind == kind,
                )
        })
        .ok_or_else(|| format!("selected property is missing from saved T-IR: {property_name}"))?;
    let (run_configuration_sha256, induction_depth) = if contradiction {
        verify_bmc_contradiction_configuration(
            bundle,
            &model,
            property,
            bound,
            &assumptions,
            require_induction_configuration,
        )?
    } else {
        (None, None)
    };
    if !contradiction
        && !expect_cover
        && !supports_bmc_counterexample_replay(&model, &property_name)
    {
        return Err(
            "saved property is outside the Rust bounded UNSAT reexecution subset".to_owned(),
        );
    }
    let frame_bits = model
        .signals
        .iter()
        .try_fold(0_u64, |sum, signal| sum.checked_add(signal.width))
        .ok_or_else(|| "T-IR frame width overflows".to_owned())?;
    let maximum_frame_bits = if induction_depth.is_some() {
        MAX_INDUCTION_FEASIBILITY_FRAME_BITS
    } else {
        MAX_FRAME_BITS
    };
    if frame_bits
        .checked_mul(bound + 1)
        .is_none_or(|bits| bits > maximum_frame_bits)
    {
        return Err("saved model exceeds the Rust PASS frame-width limit".to_owned());
    }
    let expected_vacuity = if expect_cover || contradiction {
        "NOT_APPLICABLE"
    } else if is_supported_direct_property(property, &model, "assert")
        && antecedent_history_guard(property).is_empty()
    {
        "NONVACUOUS"
    } else {
        match check_bounded_assertion_activation(&model, &property_name, bound, PRODUCT_BMC_LIMITS)
            .map_err(|error| error.to_string())?
        {
            SatStatus::Satisfiable => "NONVACUOUS",
            SatStatus::Unsatisfiable => "VACUOUS",
            SatStatus::Unknown => {
                return Err("bounded assertion activation was inconclusive".to_owned());
            }
        }
    };
    let expected_boundary = property_boundary(&model, property, bound)?;
    if string_field(result, "vacuity")? != expected_vacuity
        || string_field(result, "boundary_obligations")? != expected_boundary
    {
        return Err("PASS bundle has unsupported vacuity or boundary claims".to_owned());
    }

    let queries = manifest.at("queries")?.array()?;
    if queries.len() != 1 {
        return Err("PASS bundle must contain exactly one query".to_owned());
    }
    let query = &queries[0];
    let query_id = string_field(query, "id")?;
    let query_kind = string_field(query, "kind")?;
    let query_status = string_field(query, "status")?;
    let query_path = string_field(query, "cnf_path")?;
    let query_hash = string_field(query, "cnf_sha256")?;
    let (expected_id, expected_kind) = if contradiction {
        ("feasibility", "model-feasibility")
    } else {
        ("property", if expect_cover { "cover" } else { "assertion" })
    };
    if query_id != expected_id
        || query_kind != expected_kind
        || query_status != "UNSAT"
        || string_field(query, "property")? != property_name
        || query.at("bound")?.number()? != bound
        || string_field(query, "algorithm")? != algorithm
    {
        return Err("saved bounded UNSAT query metadata disagrees with the result".to_owned());
    }
    let query_record = bundle
        .artifacts()
        .get(query_path)
        .ok_or_else(|| format!("bundle query artifact is missing: {query_path}"))?;
    if query_record.role != "query_cnf" || query_record.sha256 != query_hash {
        return Err("bundle query CNF artifact identity mismatch".to_owned());
    }
    if query_record.size_bytes > MAX_QUERY_BYTES {
        return Err("saved query exceeds the Rust PASS reexecution limit".to_owned());
    }
    let saved_query = bundle.read_artifact(query_path, MAX_QUERY_BYTES)?;

    let property_path = format!("properties/{property_name}/property.json");
    let property_record = bundle
        .artifacts()
        .get(property_path.as_str())
        .ok_or_else(|| format!("bundle property report is missing: {property_path}"))?;
    if property_record.role != "property_result" || property_record.size_bytes > MAX_RESULT_BYTES {
        return Err("bundle property report has an invalid role or size".to_owned());
    }
    let property_bytes = bundle.read_artifact(&property_path, MAX_RESULT_BYTES)?;
    let property_report = parse(
        std::str::from_utf8(&property_bytes)
            .map_err(|_| "bundle property report is not UTF-8".to_owned())?,
    )
    .map_err(|error| error.to_string())?;
    validate_result_document(
        &property_report,
        "Q3A-PROPERTY-RESULT-2",
        &property_name,
        result_status,
        algorithm,
        &assumptions,
    )?;
    if !legacy_contradiction {
        validate_property_signals(&property_report, &model, property)?;
    }
    validate_property_query(
        &property_report,
        query_id,
        query_kind,
        query_status,
        query_path,
        query_hash,
    )?;

    let summary_path = "summary.json";
    let summary_record = bundle
        .artifacts()
        .get(summary_path)
        .ok_or_else(|| "bundle summary artifact is missing".to_owned())?;
    if summary_record.role != "run_summary" || summary_record.size_bytes > MAX_RESULT_BYTES {
        return Err("bundle summary has an invalid role or size".to_owned());
    }
    let summary_bytes = bundle.read_artifact(summary_path, MAX_RESULT_BYTES)?;
    let summary = parse(
        std::str::from_utf8(&summary_bytes)
            .map_err(|_| "bundle summary is not UTF-8".to_owned())?,
    )
    .map_err(|error| error.to_string())?;
    validate_result_document(
        &summary,
        "Q3A-RUN-SUMMARY-1",
        &property_name,
        result_status,
        algorithm,
        &assumptions,
    )?;
    if string_field(&summary, "run_id")? != run_id
        || string_field(&summary, "model_sha256")? != model_hash
        || string_field(&summary, "vacuity")? != expected_vacuity
        || string_field(&summary, "boundary_obligations")? != expected_boundary
    {
        return Err("bundle summary disagrees with the manifest PASS result".to_owned());
    }
    validate_summary_query(&summary, query_id, query_kind, query_status, query_hash)?;

    let sampling = manifest.at("sampling_context")?;
    if string_field(sampling, "clock")? != property.clock
        || string_field(sampling, "edge")? != "posedge"
    {
        return Err("bundle sampling context disagrees with the saved assertion".to_owned());
    }

    // A vacuous assertion still requires a feasible bounded execution.
    if !contradiction {
        let feasibility = check_bounded_environment(&model, bound, PRODUCT_BMC_LIMITS)
            .map_err(|error| format!("cannot check BMC feasibility: {error}"))?;
        if feasibility.status != SatStatus::Satisfiable {
            return Err("saved BMC query has no feasible bounded execution".to_owned());
        }
    }
    let replayed = if contradiction {
        check_bounded_environment_with_query_cnf(&model, bound, PRODUCT_BMC_LIMITS)
    } else if expect_cover {
        check_direct_cover_with_query_cnf(&model, &property_name, bound, PRODUCT_BMC_LIMITS)
    } else {
        check_direct_assertion_with_query_cnf(&model, &property_name, bound, PRODUCT_BMC_LIMITS)
    }
    .map_err(|error| format!("cannot reexecute saved BMC query: {error}"))?;
    if replayed.status != SatStatus::Unsatisfiable || !replayed.drat_checked {
        return Err("regenerated BMC query did not produce a DRAT-checked UNSAT result".to_owned());
    }
    if replayed.query_cnf.as_deref() != Some(saved_query.as_slice()) {
        return Err("regenerated BMC query CNF differs from the saved query".to_owned());
    }

    let drat_records = if legacy_contradiction {
        let checker = manifest.at("checker")?;
        if string_field(checker, "id")? != "q3a-property-replay-0.1"
            || !string_field(checker, "proof_artifact_schema")?.is_empty()
            || bundle
                .artifacts()
                .keys()
                .any(|path| path.ends_with(".q3adrat"))
            || replayed.drat_records == 0
        {
            return Err(
                "legacy contradiction does not match the proof-free archive format".to_owned(),
            );
        }
        replayed.drat_records
    } else {
        verify_archived_drat(bundle, &property_name, &model_bytes, &saved_query)?
    };

    Ok(ReexecutedBmcPass {
        run_id,
        property: property_name,
        result_status: expected_status.to_owned(),
        model_sha256: model_hash,
        bound,
        variables: replayed.variables,
        clauses: replayed.clauses,
        drat_records,
        archived_drat_verified: !legacy_contradiction,
        run_configuration_sha256,
        induction_depth,
        boundary_incomplete: expected_boundary == "INCOMPLETE",
        query_cnf_regenerated: true,
    })
}

fn verify_bmc_contradiction_configuration(
    bundle: &VerifiedBundle,
    model: &TIRModule,
    property: &TIRProperty,
    bound: u64,
    assumptions: &[&str],
    require_induction: bool,
) -> Result<(Option<String>, Option<u64>), String> {
    const PATH: &str = RUN_CONFIGURATION_PATH;
    const ROLE: &str = "run_configuration";
    let mut records = bundle
        .artifacts()
        .iter()
        .filter(|(path, record)| path.as_str() == PATH || record.role == ROLE);
    let Some((path, record)) = records.next() else {
        return if require_induction {
            Err("induction infeasibility bundle is missing its run configuration".to_owned())
        } else {
            Ok((None, None))
        };
    };
    if path != PATH || record.role != ROLE || records.next().is_some() {
        return Err("invalid archived run configuration path or role".to_owned());
    }
    let bytes = bundle.read_artifact(PATH, MAX_RESULT_BYTES)?;
    let config = parse(std::str::from_utf8(&bytes).map_err(|error| error.to_string())?)
        .map_err(|error| error.to_string())?;
    if config.at("engine")?.string()? == "induction" {
        let depth = config.at("induction_depth")?.number()?;
        let build_id = string_field(bundle.manifest().at("build")?, "id")?;
        if build_id.starts_with("q3aformal-rust-") && !(1..=8).contains(&depth) {
            return Err("saved induction depth exceeds the native proof envelope".to_owned());
        }
        crate::induction::validate_run_configuration(
            bundle,
            &config,
            &property.name,
            &property.clock,
            depth,
            assumptions,
        )?;
        let reproduced = induction_feasibility_bound(model, property, depth)
            .map_err(|error| error.to_string())?;
        if bound != reproduced {
            return Err(
                "saved induction feasibility bound disagrees with the proof depth and horizons"
                    .to_owned(),
            );
        }
        return Ok((Some(record.sha256.clone()), Some(depth)));
    }
    if require_induction {
        return Err(
            "expected an induction run configuration for the infeasibility bundle".to_owned(),
        );
    }
    let manifest = bundle.manifest();
    let project = manifest.at("project")?;
    let profile = manifest.at("profile")?;
    let build = manifest.at("build")?;
    let version = config.at("manifest_version")?.number()?;
    let goal = if property.kind == "cover" {
        "cover"
    } else {
        "safety"
    };
    let reset_policy = if model
        .signals
        .iter()
        .any(|signal| signal.role == "initial_predicate")
    {
        "frame zero follows the declared startup reset edges; induction steps omit the startup constraint"
    } else {
        concat!(
            "Q3A-P0-R0.9.1: synchronous reset is modeled in each transition; RTL initial state is unconstrained; ",
            "generated $past history-valid state is false in base/BMC frame zero and arbitrary in the induction step"
        )
    };
    if !matches!(version, 1 | 2)
        || string_field(project, "manifest_schema")? != format!("Q3AFORMAL_PROJECT_{version}")
        || config.at("engine")?.string()? != "bmc"
        || config.at("workers")?.number()? != 1
        || config.at("timeout_ms")?.number()? > 86_400_000
        || config.at("transition_count")?.number()? != bound
        || string_field(manifest, "reset_initial_policy")? != reset_policy
    {
        return Err(
            "archived BMC run configuration has unsupported engine, manifest or bounds".into(),
        );
    }
    for (key, expected) in [
        (
            "project_manifest_sha256",
            string_field(project, "manifest_sha256")?,
        ),
        (
            "source_set_sha256",
            string_field(profile, "source_set_sha256")?,
        ),
        ("semantic_profile", string_field(profile, "id")?),
        ("top_module", string_field(project, "top_module")?),
        ("build_id", string_field(build, "id")?),
        ("property", property.name.as_str()),
        ("property_kind", property.kind.as_str()),
        ("clock", property.clock.as_str()),
        ("reset_initial_policy", reset_policy),
        ("goal", goal),
    ] {
        if string_field(&config, key)? != expected {
            return Err(format!(
                "archived BMC run configuration disagrees on '{key}'"
            ));
        }
    }
    validate_assumption_names(config.at("assumptions")?.array()?, assumptions)?;
    config.at("search_private_limit_bytes")?.number()?;
    config.at("search_physical_reserve_bytes")?.number()?;

    for key in ["parameters", "macros"] {
        let actual = config.at(key)?.object()?;
        let expected = project
            .object()?
            .get(key)
            .map(JsonValue::object)
            .transpose()?;
        if match expected {
            Some(expected) => actual != expected,
            None => !actual.is_empty(),
        } {
            return Err(format!(
                "archived BMC run configuration settings differ for '{key}'"
            ));
        }
        for value in actual.values() {
            value.string()?;
        }
    }
    let actual_includes = config.at("include_dirs")?.array()?;
    let expected_includes = project
        .object()?
        .get("include_dirs")
        .map(JsonValue::array)
        .transpose()?
        .unwrap_or_default();
    if actual_includes != expected_includes {
        return Err("archived BMC run configuration has different include paths".into());
    }
    for entry in actual_includes {
        entry.string()?;
    }
    for key in ["sources", "headers"] {
        let actual = config.at(key)?.array()?;
        let expected = project
            .object()?
            .get(key)
            .map(JsonValue::array)
            .transpose()?
            .unwrap_or_default();
        if actual.len() != expected.len() {
            return Err(format!(
                "archived BMC run configuration roster differs for '{key}'"
            ));
        }
        for (actual, expected) in actual.iter().zip(expected) {
            for field in ["path", "sha256"] {
                if string_field(actual, field)? != string_field(expected, field)? {
                    return Err(format!(
                        "archived BMC run configuration roster differs for '{key}'"
                    ));
                }
            }
        }
    }
    Ok((Some(record.sha256.clone()), None))
}

fn verify_archived_drat(
    bundle: &VerifiedBundle,
    property_name: &str,
    model_bytes: &[u8],
    saved_query: &[u8],
) -> Result<u64, String> {
    let manifest = bundle.manifest();
    let checker = manifest.at("checker")?;
    let expected_checker_fingerprint =
        sha256_hex(include_bytes!("../../sat/src/drat.rs")).map_err(|error| error.to_string())?;
    if string_field(checker, "id")? != CHECKER_ID
        || string_field(checker, "proof_artifact_schema")? != ARTIFACT_SCHEMA.to_string()
        || string_field(checker, "fingerprint_sha256")? != expected_checker_fingerprint
    {
        return Err("bundle checker identity does not match the Rust DRAT checker".to_owned());
    }
    let drat_component = manifest
        .at("components")?
        .array()?
        .iter()
        .find(|component| string_field(component, "id").ok() == Some("proof_checker"))
        .ok_or_else(|| "bundle component inventory is missing the DRAT checker".to_owned())?;
    if string_field(drat_component, "source_sha256")? != expected_checker_fingerprint {
        return Err("bundle DRAT component fingerprint is inconsistent".to_owned());
    }
    let proof_path = format!("properties/{property_name}/property.q3adrat");
    let proof_record = bundle
        .artifacts()
        .get(proof_path.as_str())
        .ok_or_else(|| format!("checked DRAT proof artifact is missing: {proof_path}"))?;
    if proof_record.role != "bmc_checked_drat_proof" || proof_record.size_bytes > MAX_PROOF_BYTES {
        return Err("BMC proof artifact has an invalid role or exceeds its size limit".to_owned());
    }
    let proof_artifact = bundle.read_artifact(&proof_path, MAX_PROOF_BYTES)?;
    let proof_check = verify_drat_artifact_for_inputs(
        "bounded-query",
        model_bytes,
        saved_query,
        proof_artifact.as_slice(),
        artifact_checker_limits("bounded-query"),
    )
    .map_err(|error| error.to_string())?;
    if !proof_check.accepted || proof_check.proof_records == 0 {
        return Err(format!(
            "saved BMC DRAT proof was rejected: {}",
            proof_check.message
        ));
    }

    Ok(proof_check.proof_records)
}

pub(super) fn recompile_source_snapshot(
    bundle: &VerifiedBundle,
    saved_model: &[u8],
    allow_assumptions: bool,
    retain_waveform_model: bool,
) -> Result<Option<TIRModule>, String> {
    const MAX_SOURCE_FILE_BYTES: u64 = 64 * 1024 * 1024;

    let project = bundle.manifest().at("project")?;
    if project
        .object()?
        .get("external_source_root_count")
        .is_some_and(|count| count.number().ok() != Some(0))
    {
        return Err("Rust source re-elaboration does not support external source roots".to_owned());
    }
    if string_field(project, "manifest_path")? != "source-snapshot/project.q3a" {
        return Err(
            "bundle project manifest is not in the supported source snapshot location".to_owned(),
        );
    }
    let manifest_path = "source-snapshot/project.q3a";
    let manifest_record = bundle
        .artifacts()
        .get(manifest_path)
        .ok_or_else(|| "bundled project manifest is missing".to_owned())?;
    if manifest_record.role != "project_manifest"
        || manifest_record.sha256 != string_field(project, "manifest_sha256")?
        || manifest_record.size_bytes > 4 * 1024 * 1024
    {
        return Err("bundled project manifest identity is invalid".to_owned());
    }
    let manifest_bytes = bundle.read_artifact(manifest_path, 4 * 1024 * 1024)?;
    let mut files = Vec::new();
    for roster_name in ["sources", "headers"] {
        let Some(roster) = project.object()?.get(roster_name) else {
            continue;
        };
        for item in roster.array()? {
            let relative_path = string_field(item, "path")?;
            let snapshot_path = string_field(item, "snapshot_path")?;
            let expected_path = format!("source-snapshot/rtl/{relative_path}");
            if snapshot_path != expected_path {
                return Err(
                    "source snapshot roster path does not match its logical path".to_owned(),
                );
            }
            let record = bundle
                .artifacts()
                .get(snapshot_path)
                .ok_or_else(|| format!("bundled RTL source is missing: {snapshot_path}"))?;
            if record.role != "rtl_source"
                || record.sha256 != string_field(item, "sha256")?
                || record.size_bytes != item.at("size_bytes")?.number()?
                || record.size_bytes > MAX_SOURCE_FILE_BYTES
            {
                return Err(format!(
                    "bundled RTL source identity is invalid: {snapshot_path}"
                ));
            }
            let contents = bundle.read_artifact(snapshot_path, MAX_SOURCE_FILE_BYTES)?;
            files.push(q3aformal_source_manager::SnapshotFile {
                relative_path: relative_path.to_owned(),
                sha256: record.sha256.clone(),
                contents: Arc::from(contents),
            });
        }
    }

    const FILELIST_PREFIX: &str = "source-snapshot/filelists/";
    for (path, record) in bundle.artifacts() {
        if record.role != "rtl_filelist" {
            continue;
        }
        let relative_path = path
            .strip_prefix(FILELIST_PREFIX)
            .filter(|relative| !relative.is_empty())
            .ok_or_else(|| format!("bundled filelist has an invalid path: {path}"))?;
        if record.size_bytes > MAX_SOURCE_FILE_BYTES {
            return Err(format!("bundled filelist exceeds its size limit: {path}"));
        }
        let contents = bundle.read_artifact(path, MAX_SOURCE_FILE_BYTES)?;
        files.push(q3aformal_source_manager::SnapshotFile {
            relative_path: relative_path.to_owned(),
            sha256: record.sha256.clone(),
            contents: Arc::from(contents),
        });
    }

    // Try the bounded source profile first. Earlier PDR binaries also wrote
    // BMC witness bundles, so retain their source lowering for those archives.
    if allow_assumptions
        && let Ok(model) =
            q3aformal_source_manager::lower_bmc_source_snapshot_model(&manifest_bytes, &files)
        && serialize_tir(&model).as_bytes() == saved_model
    {
        return Ok(retain_waveform_model.then_some(model));
    }
    let (regenerated, waveform_model) = if allow_assumptions {
        (
            q3aformal_source_manager::lower_pdr_source_snapshot_tir(&manifest_bytes, &files)?,
            None,
        )
    } else if retain_waveform_model {
        let model =
            q3aformal_source_manager::lower_bounded_source_snapshot_model(&manifest_bytes, &files)?;
        (serialize_tir(&model), Some(model))
    } else {
        (
            q3aformal_source_manager::lower_source_snapshot_tir(&manifest_bytes, &files)?,
            None,
        )
    };
    if regenerated.as_bytes() != saved_model {
        return Err(
            "re-elaborated RTL source does not reproduce the bundled canonical T-IR".to_owned(),
        );
    }
    Ok(waveform_model)
}

fn verify_bmc_witness(
    bundle: &VerifiedBundle,
    cover_goal: bool,
) -> Result<Option<ReplayedBmcWitness>, String> {
    let manifest = bundle.manifest();
    let result = manifest.at("result")?;
    let run_id = string_field(manifest, "run_id")?.to_owned();
    let property_name = string_field(result, "property")?.to_owned();
    let result_status = string_field(result, "status")?.to_owned();
    let algorithm = string_field(result, "algorithm")?;
    let expected_status = if cover_goal {
        "COVERED"
    } else {
        "BOUNDED_FAIL"
    };
    let expected_kind = if cover_goal { "cover" } else { "assert" };
    if algorithm != "bounded-model-checking" || result_status != expected_status {
        return Err("bundle result is not the selected bounded BMC witness class".to_owned());
    }
    let bound = result.at("bound")?.number()?;
    if bound > MAX_TRANSITIONS {
        return Ok(None);
    }
    let rust_build = string_field(manifest.at("build")?, "id")?.starts_with("q3aformal-rust-");
    let legacy_indexed = !rust_build && indexed_bmc_attachment::is_present(bundle, &property_name);
    let vcd_path = format!("trace/{property_name}.vcd");
    let verify_vcd = legacy_indexed
        && bundle
            .artifacts()
            .iter()
            .any(|(path, record)| path == &vcd_path || record.role == "vcd_export");
    if verify_vcd && indexed_bmc_attachment::saved_vcd_exceeds_limit(bundle, &property_name) {
        return Ok(None);
    }
    let saved_assumptions = manifest.at("assumptions")?.array()?;
    if !rust_build && !saved_assumptions.is_empty() {
        return Ok(None);
    }

    let profile_id = string_field(manifest.at("profile")?, "id")?;
    let expected_source_hash = string_field(manifest.at("profile")?, "source_set_sha256")?;
    let project = manifest.at("project")?;
    let top_module = string_field(project, "top_module")?;
    let model_identity = manifest.at("model")?;
    let model_path = string_field(model_identity, "path")?;
    let model_record = bundle
        .artifacts()
        .get(model_path)
        .ok_or_else(|| format!("bundle model artifact is missing: {model_path}"))?;
    let model_hash = string_field(model_identity, "sha256")?.to_owned();
    let model_size = model_identity.at("size_bytes")?.number()?;
    if model_record.role != "canonical_tir"
        || model_record.sha256 != model_hash
        || model_record.size_bytes != model_size
    {
        return Err("bundle model artifact identity disagrees with its metadata".to_owned());
    }
    if model_size > MAX_MODEL_BYTES {
        return Ok(None);
    }
    let model_bytes = bundle.read_artifact(model_path, MAX_MODEL_BYTES)?;
    let Ok(model_text) = std::str::from_utf8(&model_bytes) else {
        return Ok(None);
    };
    let Ok(model) = parse_tir_model_for_replay(model_text) else {
        return Ok(None);
    };
    if model.name != top_module
        || model.semantic_profile != profile_id
        || model.input_hash != expected_source_hash
        || model.schema_version != string_field(model_identity, "schema_version")?
    {
        return Err("bundle model identity disagrees with the saved project metadata".to_owned());
    }
    let assumptions: Vec<_> = model
        .properties
        .iter()
        .filter(|item| item.kind == "assume")
        .map(|item| item.name.as_str())
        .collect();
    validate_assumption_names(saved_assumptions, &assumptions)?;
    let (source_tir_recompiled, waveform_model) = match recompile_source_snapshot(
        bundle,
        model_bytes.as_slice(),
        !assumptions.is_empty(),
        verify_vcd,
    ) {
        Ok(waveform_model) => (true, waveform_model),
        Err(error) if rust_build => return Err(error),
        Err(_) if cover_goal && !legacy_indexed => (false, None),
        Err(_) => return Ok(None),
    };

    let Some(property) = model
        .properties
        .iter()
        .find(|property| property.name == property_name)
    else {
        return Err(format!(
            "selected property is missing from saved T-IR: {property_name}"
        ));
    };
    let direct_property = is_supported_direct_property(property, &model, expected_kind);
    let expected_boundary = if rust_build || cover_goal && legacy_indexed {
        match property_boundary(&model, property, bound) {
            Ok(boundary) => boundary,
            Err(_) if legacy_indexed => return Ok(None),
            Err(error) => return Err(error),
        }
    } else if direct_property {
        "COMPLETE"
    } else {
        return Ok(None);
    };
    let replay_supported = if cover_goal {
        supports_bmc_cover_replay(&model, &property_name)
    } else {
        supports_bmc_counterexample_replay(&model, &property_name)
    };
    if !replay_supported {
        if cover_goal && rust_build {
            return Err("saved cover is outside the Rust bounded witness subset".to_owned());
        }
        return Ok(None);
    }
    let frame_bits = model
        .signals
        .iter()
        .try_fold(0_u64, |sum, signal| sum.checked_add(signal.width))
        .ok_or_else(|| "T-IR frame width overflows".to_owned())?;
    if frame_bits
        .checked_mul(bound + 1)
        .is_none_or(|bits| bits > MAX_FRAME_BITS)
    {
        return Ok(None);
    }

    let queries = manifest.at("queries")?.array()?;
    if queries.len() != 1 {
        return Ok(None);
    }
    let query = &queries[0];
    let query_id = string_field(query, "id")?;
    let query_kind = string_field(query, "kind")?;
    let query_status = string_field(query, "status")?;
    let query_path = string_field(query, "cnf_path")?;
    let query_hash = string_field(query, "cnf_sha256")?;
    if query_id != "property"
        || query_kind != if cover_goal { "cover" } else { "assertion" }
        || query_status != "SAT_REPLAY_VALIDATED"
    {
        return Ok(None);
    }
    if string_field(query, "property")? != property_name
        || query.at("bound")?.number()? != bound
        || string_field(query, "algorithm")? != algorithm
    {
        return Err("bundle query metadata disagrees with the selected BMC result".to_owned());
    }
    let query_record = bundle
        .artifacts()
        .get(query_path)
        .ok_or_else(|| format!("bundle query artifact is missing: {query_path}"))?;
    if query_record.role != "query_cnf" || query_record.sha256 != query_hash {
        return Err("bundle query CNF artifact identity mismatch".to_owned());
    }
    let query_cnf_regenerated = if cover_goal {
        if query_record.size_bytes > MAX_QUERY_BYTES {
            return Ok(None);
        }
        let saved_query = bundle.read_artifact(query_path, MAX_QUERY_BYTES)?;
        let regenerated = encode_bounded_cover_query(&model, &property_name, bound)
            .map_err(|error| format!("cannot regenerate BMC cover query: {error}"))?;
        if regenerated.to_dimacs().as_bytes() != saved_query.as_slice() {
            if legacy_indexed {
                return Ok(None);
            }
            return Err("regenerated BMC cover query CNF differs from the saved query".to_owned());
        }
        true
    } else if rust_build || legacy_indexed {
        if query_record.size_bytes > MAX_QUERY_BYTES {
            return if rust_build {
                Err("saved BMC assertion query exceeds the Rust verification limit".to_owned())
            } else {
                Ok(None)
            };
        }
        let saved_query = bundle.read_artifact(query_path, MAX_QUERY_BYTES)?;
        let regenerated = encode_direct_assertion_query(&model, &property_name, bound)
            .map_err(|error| format!("cannot regenerate BMC assertion query: {error}"))?;
        if regenerated.to_dimacs().as_bytes() != saved_query.as_slice() {
            // Legacy encoders can use a different clause layout. Require the
            // reference to validate those queries, including any mutated CNF.
            if legacy_indexed {
                return Ok(None);
            }
            return Err(
                "regenerated BMC assertion query CNF differs from the saved query".to_owned(),
            );
        }
        true
    } else {
        false
    };

    let property_path = format!("properties/{property_name}/property.json");
    let property_record = bundle
        .artifacts()
        .get(property_path.as_str())
        .ok_or_else(|| format!("bundle property report is missing: {property_path}"))?;
    if property_record.role != "property_result" {
        return Err("bundle property report has an unexpected artifact role".to_owned());
    }
    if property_record.size_bytes > MAX_RESULT_BYTES {
        return Ok(None);
    }
    let property_bytes = bundle.read_artifact(&property_path, MAX_RESULT_BYTES)?;
    let property_text = std::str::from_utf8(&property_bytes)
        .map_err(|_| "bundle property report is not UTF-8".to_owned())?;
    let property_report = parse(property_text).map_err(|error| error.to_string())?;
    validate_result_document(
        &property_report,
        "Q3A-PROPERTY-RESULT-2",
        &property_name,
        &result_status,
        algorithm,
        &assumptions,
    )?;
    if rust_build {
        validate_property_signals(&property_report, &model, property)?;
    }
    validate_property_query(
        &property_report,
        query_id,
        query_kind,
        query_status,
        query_path,
        query_hash,
    )?;

    let summary_path = "summary.json";
    let summary_record = bundle
        .artifacts()
        .get(summary_path)
        .ok_or_else(|| "bundle summary artifact is missing".to_owned())?;
    if summary_record.role != "run_summary" {
        return Err("bundle summary has an unexpected artifact role".to_owned());
    }
    if summary_record.size_bytes > MAX_RESULT_BYTES {
        return Ok(None);
    }
    let summary_bytes = bundle.read_artifact(summary_path, MAX_RESULT_BYTES)?;
    let summary_text = std::str::from_utf8(&summary_bytes)
        .map_err(|_| "bundle summary is not UTF-8".to_owned())?;
    let summary = parse(summary_text).map_err(|error| error.to_string())?;
    validate_result_document(
        &summary,
        "Q3A-RUN-SUMMARY-1",
        &property_name,
        &result_status,
        algorithm,
        &assumptions,
    )?;
    if string_field(&summary, "run_id")? != run_id
        || string_field(&summary, "model_sha256")? != model_hash
    {
        return Err("bundle summary identity disagrees with the manifest".to_owned());
    }
    validate_summary_query(&summary, query_id, query_kind, query_status, query_hash)?;

    let trace_path = format!("properties/{property_name}/trace.json");
    if legacy_indexed
        && bundle
            .artifacts()
            .values()
            .filter(|record| record.role == "replay_validated_trace")
            .count()
            > 1
    {
        return Err("BMC bundle contains multiple replay trace artifacts".to_owned());
    }
    let trace_record = bundle
        .artifacts()
        .get(trace_path.as_str())
        .ok_or_else(|| format!("replay-validated trace is missing: {trace_path}"))?;
    if trace_record.role != "replay_validated_trace" {
        return Err("BMC trace has an unexpected artifact role".to_owned());
    }
    if trace_record.size_bytes > MAX_TRACE_BYTES {
        return Ok(None);
    }
    let trace_bytes = bundle.read_artifact(&trace_path, MAX_TRACE_BYTES)?;
    let trace_text = std::str::from_utf8(&trace_bytes)
        .map_err(|_| "BMC witness trace is not UTF-8".to_owned())?;
    let trace_document = parse(trace_text).map_err(|error| error.to_string())?;
    let (trace, candidate_frame) = decode_trace(&trace_document, &model, &property_name, bound)?;
    if cover_goal {
        validate_bmc_cover_witness(&model, &property_name, &trace, candidate_frame)?;
    } else {
        validate_bmc_counterexample(&model, &property_name, &trace, candidate_frame)?;
    }
    let rust_temporal_cover = rust_build && cover_goal && !direct_property;
    let verify_indexed_attachments = legacy_indexed
        || (rust_build
            && (!cover_goal
                || !direct_property
                || indexed_bmc_attachment::is_present(bundle, &property_name)));
    let indexed_trace = if verify_indexed_attachments {
        indexed_bmc_attachment::verify(bundle, &model, property, &trace, candidate_frame)?
    } else {
        None
    };
    let indexed_attachments_verified = indexed_trace.is_some();
    if rust_temporal_cover && !indexed_attachments_verified {
        return Err("saved temporal cover is missing indexed witness attachments".to_owned());
    }
    if legacy_indexed {
        indexed_bmc_attachment::verify_compatibility_json(
            trace_text,
            &model,
            &property_name,
            &trace,
            candidate_frame,
        )?;
    }
    let vcd_verified = if let Some(waveform_model) = waveform_model {
        indexed_bmc_attachment::verify_saved_vcd(bundle, &waveform_model, property, &trace)?
    } else {
        false
    };

    let sampling = manifest.at("sampling_context")?;
    if string_field(sampling, "clock")? != property.clock
        || string_field(sampling, "edge")? != "posedge"
    {
        return Err("bundle sampling context disagrees with the saved property".to_owned());
    }
    let expected_vacuity = if cover_goal {
        "NOT_APPLICABLE"
    } else {
        "NONVACUOUS"
    };
    if string_field(result, "vacuity")? != expected_vacuity
        || string_field(result, "boundary_obligations")? != expected_boundary
        || (cover_goal
            && (rust_build || legacy_indexed)
            && (string_field(&summary, "vacuity")? != expected_vacuity
                || string_field(&summary, "boundary_obligations")? != expected_boundary))
    {
        return Err("BMC witness bundle has an unsupported vacuity or boundary claim".to_owned());
    }

    let debug_session = indexed_trace
        .map(|indexed| debug_session(bundle, &model, property, indexed))
        .transpose()?;
    Ok(Some(ReplayedBmcWitness {
        run_id,
        property: property_name,
        result_status,
        model_sha256: model_hash,
        bound,
        candidate_frame,
        frame_count: trace.len(),
        source_tir_recompiled,
        query_cnf_regenerated,
        indexed_attachments_verified,
        vcd_verified,
        debug_session,
    }))
}

pub(super) fn debug_session(
    bundle: &VerifiedBundle,
    model: &TIRModule,
    property: &TIRProperty,
    indexed_trace: ReplayedIndexedTrace,
) -> Result<ReplayedBmcDebugSession, String> {
    let mut default_groups = BTreeMap::new();
    if !model.clocks.is_empty() {
        default_groups.insert("Clocks and resets".to_owned(), model.clocks.clone());
    }
    let mut known_signals = BTreeSet::new();
    for signal in &model.signals {
        known_signals.insert(signal.name.clone());
        if matches!(
            signal.role.as_str(),
            "state" | "history_data" | "history_valid"
        ) {
            default_groups
                .entry("Model state".to_owned())
                .or_default()
                .push(signal.name.clone());
        }
        if !signal.name.contains('.') && matches!(signal.role.as_str(), "input" | "output") {
            default_groups
                .entry("Top-level ports".to_owned())
                .or_default()
                .push(signal.name.clone());
        }
    }
    if !indexed_trace.captured_signals.is_empty() {
        default_groups.insert(
            "Default capture".to_owned(),
            indexed_trace.captured_signals.clone(),
        );
    }

    // The C++ debugger reads source previews up to 8 MiB, prioritizing the assertion file.
    let project = bundle.manifest().at("project")?.object()?;
    let sources = project
        .get("sources")
        .ok_or("bundle project has no source roster")?
        .array()?;
    let headers = project
        .get("headers")
        .map(JsonValue::array)
        .transpose()?
        .unwrap_or_default();
    let mut remaining = 8 * 1024 * 1024;
    let mut known_sources = BTreeSet::new();
    let mut archived_sources = BTreeSet::new();
    for property_file in [true, false] {
        for entry in sources.iter().chain(headers) {
            let path = string_field(entry, "path")?;
            if (path == property.location.file) != property_file || known_sources.contains(path) {
                continue;
            }
            let snapshot_path = format!("source-snapshot/rtl/{path}");
            if string_field(entry, "snapshot_path").ok() == Some(snapshot_path.as_str())
                && bundle
                    .artifacts()
                    .get(&snapshot_path)
                    .is_some_and(|artifact| artifact.role == "rtl_source")
            {
                archived_sources.insert(path);
            }
            let size = entry.at("size_bytes")?.number()?;
            if size <= remaining {
                known_sources.insert(path.to_owned());
                remaining -= size;
            }
        }
    }
    let signal_sources = signal_source_locations(model, &archived_sources);

    Ok(ReplayedBmcDebugSession {
        bundle_sha256: bundle.manifest_sha256().to_owned(),
        indexed_trace,
        known_signals,
        default_groups,
        known_sources,
        signal_sources,
        default_source: property.location.clone(),
    })
}

fn signal_source_locations(
    model: &TIRModule,
    archived_sources: &BTreeSet<&str>,
) -> BTreeMap<String, SourceLocation> {
    model
        .signals
        .iter()
        .filter(|signal| {
            signal.location.line > 0
                && signal.location.column > 0
                && archived_sources.contains(signal.location.file.as_str())
        })
        .map(|signal| (signal.name.clone(), signal.location.clone()))
        .collect()
}

fn is_supported_direct_property(
    property: &TIRProperty,
    model: &TIRModule,
    expected_kind: &str,
) -> bool {
    property.kind == expected_kind
        && property.disable_iff.is_none()
        && !property.falling_edge
        && property.consequent.is_none()
        && matches!(property.implication.as_str(), "" | "sequence")
        && property.antecedent.terms.len() == 1
        && property.antecedent.terms[0].delay_from_previous == 0
        && property.antecedent.terms[0].repeat_min == 1
        && property.antecedent.terms[0].repeat_max == 1
        && property.antecedent.terms[0].predicate.width == 1
        && model.clocks.len() == 1
        && model.clocks[0] == property.clock
}

fn property_boundary(
    model: &TIRModule,
    property: &TIRProperty,
    bound: u64,
) -> Result<&'static str, String> {
    let horizon = if property.kind == "cover" {
        bounded_cover_horizon(model, property)
    } else {
        bounded_assertion_horizon(model, property)
    }
    .map_err(|error| format!("saved property is outside the Rust bounded subset: {error}"))?;
    let assumptions_open =
        bounded_assumptions_boundary_incomplete(model, bound).map_err(|error| {
            format!("saved assumptions are outside the Rust bounded subset: {error}")
        })?;
    Ok(if horizon != 0 || assumptions_open {
        "INCOMPLETE"
    } else {
        "COMPLETE"
    })
}

pub(super) fn validate_result_document(
    document: &JsonValue,
    schema: &str,
    property: &str,
    status: &str,
    algorithm: &str,
    expected_assumptions: &[&str],
) -> Result<(), String> {
    if string_field(document, "schema_version")? != schema
        || string_field(document, "property")? != property
        || string_field(document, "status")? != status
        || string_field(document, "algorithm")? != algorithm
    {
        return Err("bundle result document disagrees with the manifest result".to_owned());
    }
    if let Some(assumptions) = document.object()?.get("assumptions") {
        validate_assumption_names(assumptions.array()?, expected_assumptions)?;
    } else if schema == "Q3A-PROPERTY-RESULT-2" && !expected_assumptions.is_empty() {
        return Err("bundle property report is missing its assumptions".to_owned());
    }
    Ok(())
}

pub(super) fn validate_assumption_names(
    saved: &[JsonValue],
    expected: &[&str],
) -> Result<(), String> {
    if saved.len() != expected.len()
        || saved
            .iter()
            .zip(expected)
            .any(|(actual, expected)| actual.string().ok() != Some(*expected))
    {
        return Err("bundle assumption list does not match the saved transition model".to_owned());
    }
    Ok(())
}

pub(super) fn validate_property_signals(
    document: &JsonValue,
    model: &TIRModule,
    property: &TIRProperty,
) -> Result<(), String> {
    let (rtl, modeled) = PropertySignalIndex::new(model)
        .for_property(property)
        .ok_or_else(|| "saved property refers to an unknown transition signal".to_owned())?;
    let signals = document.at("signals")?;
    for (key, expected) in [("rtl", rtl), ("model", modeled)] {
        let saved = signals.at(key)?.array()?;
        if saved.len() != expected.len()
            || saved
                .iter()
                .zip(&expected)
                .any(|(item, expected)| item.string().ok() != Some(expected.as_str()))
        {
            return Err(format!(
                "bundle {key} property signals differ from the saved transition model"
            ));
        }
    }
    Ok(())
}

fn validate_property_query(
    document: &JsonValue,
    id: &str,
    kind: &str,
    status: &str,
    path: &str,
    digest: &str,
) -> Result<(), String> {
    let queries = document.at("queries")?.array()?;
    if queries.len() != 1 {
        return Err("property report has an unexpected query count".to_owned());
    }
    let query = &queries[0];
    if string_field(query, "id")? != id
        || string_field(query, "kind")? != kind
        || string_field(query, "status")? != status
        || string_field(query, "cnf_path")? != path
        || string_field(query, "cnf_sha256")? != digest
    {
        return Err("property query identity disagrees with the manifest".to_owned());
    }
    Ok(())
}

fn validate_summary_query(
    document: &JsonValue,
    id: &str,
    kind: &str,
    status: &str,
    digest: &str,
) -> Result<(), String> {
    let queries = document.at("queries")?.array()?;
    if queries.len() != 1 {
        return Err("run summary has an unexpected query count".to_owned());
    }
    let query = &queries[0];
    if string_field(query, "id")? != id
        || string_field(query, "kind")? != kind
        || string_field(query, "status")? != status
        || string_field(query, "cnf_sha256")? != digest
    {
        return Err("summary query identity disagrees with the manifest".to_owned());
    }
    Ok(())
}

fn decode_trace(
    document: &JsonValue,
    model: &TIRModule,
    property: &str,
    bound: u64,
) -> Result<(Vec<Vec<u64>>, u64), String> {
    if string_field(document, "schema_version")? != "Q3A-TRACE-JSON-1"
        || string_field(document, "property")? != property
        || !document.at("validated")?.boolean()?
    {
        return Err("BMC witness trace identity or validation marker is invalid".to_owned());
    }
    let candidate_frame = document.at("candidate_frame")?.number()?;
    if candidate_frame > bound {
        return Err("BMC witness candidate frame is outside the saved bound".to_owned());
    }
    let frames = document.at("frames")?.array()?;
    let expected_frames = usize::try_from(bound + 1)
        .map_err(|_| "BMC witness frame count exceeds platform limits".to_owned())?;
    if frames.len() != expected_frames {
        return Err("BMC witness trace length disagrees with the saved bound".to_owned());
    }
    let mut decoded = Vec::with_capacity(frames.len());
    for (expected_index, frame) in frames.iter().enumerate() {
        if frame.at("index")?.number()? != expected_index as u64 {
            return Err("BMC witness frame indices are not contiguous".to_owned());
        }
        let signals = frame.at("signals")?.object()?;
        if signals.len() != model.signals.len() {
            return Err(format!(
                "BMC witness frame {expected_index} has an incomplete signal map"
            ));
        }
        let mut values = Vec::with_capacity(model.signals.len());
        for signal in &model.signals {
            let value = signals
                .get(&signal.name)
                .ok_or_else(|| {
                    format!(
                        "BMC witness frame {expected_index} is missing signal '{}'",
                        signal.name
                    )
                })?
                .string()?;
            let digits = value
                .strip_prefix("0x")
                .ok_or_else(|| "BMC witness signal values must use a 0x prefix".to_owned())?;
            let decoded = u64::from_str_radix(digits, 16).map_err(|_| {
                format!(
                    "BMC witness signal '{}' is not a 64-bit hexadecimal value",
                    signal.name
                )
            })?;
            values.push(decoded);
        }
        decoded.push(values);
    }
    Ok((decoded, candidate_frame))
}

fn string_field<'a>(value: &'a JsonValue, key: &str) -> Result<&'a str, String> {
    value.at(key)?.string()
}

#[cfg(test)]
mod debug_source_tests {
    use super::*;
    use q3aformal_model::TIRSignal;

    #[test]
    fn signal_sources_require_archived_paths_and_one_based_coordinates() {
        let signal = |name: &str, file: &str, line, column| TIRSignal {
            name: name.to_owned(),
            location: SourceLocation {
                file: file.to_owned(),
                line,
                column,
                ..SourceLocation::default()
            },
            ..TIRSignal::default()
        };
        let model = TIRModule {
            signals: vec![
                signal("u.data", "rtl/tín_hiệu.svh", 2, 3),
                signal("u.external", "../outside.sv", 2, 3),
                signal("u.line", "rtl/tín_hiệu.svh", 0, 3),
                signal("u.column", "rtl/tín_hiệu.svh", 2, 0),
            ],
            ..TIRModule::default()
        };
        let archived = ["rtl/tín_hiệu.svh"].into();
        let locations = signal_source_locations(&model, &archived);
        assert_eq!(locations.len(), 1);
        assert_eq!(locations["u.data"], model.signals[0].location);
    }
}
