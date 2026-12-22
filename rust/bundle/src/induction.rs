//! Verify Rust k-induction proofs and witnesses against regenerated queries.

use crate::bmc_witness::{
    ReplayedBmcDebugSession, ReplayedIndexedTrace, debug_session, recompile_source_snapshot, validate_assumption_names, validate_property_signals,
    validate_result_document,
};
use crate::{BUNDLE_SCHEMA, VerifiedBundle, verify_integrity};
use q3aformal_json::{JsonValue, parse};
use q3aformal_model::{TIRModule, TIRProperty};
use q3aformal_sat::{
    ARTIFACT_SCHEMA, CHECKER_ID, SatStatus, SolveLimits, artifact_checker_limits, sha256_hex,
    verify_drat_artifact_for_inputs,
};
use q3aformal_transition::{
    InductionConclusion, bounded_assumptions_boundary_incomplete, check_direct_k_induction,
    induction_assertion_horizon, validate_induction_witness,
};
use q3aformal_waveform::{IndexedTrace, select_capture_signals};
use std::fmt::Write as _;
use std::fs::File;
use std::io::{Cursor, Read};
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
    pub obligation_drat_records: [u64; 2],
    pub result_status: String,
    pub base_witness_frame: Option<u64>,
    pub step_witness_frame: Option<u64>,
}

/// An indexed trace bound to a formally replayed induction obligation.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct ReplayedInductionDebugWitness {
    pub run_id: String,
    pub property: String,
    pub result_status: String,
    pub model_sha256: String,
    pub depth: u64,
    pub obligation: String,
    pub candidate_frame: u64,
    pub frame_count: u64,
    pub debug_session: ReplayedBmcDebugSession,
}

enum DebugObligation<'a> {
    Default,
    Explicit(&'a str),
}

/// Resolve a replayed indexed witness for the requested induction obligation.
/// A missing obligation on an owned bundle is an error, not a partial replay.
pub fn verify_induction_indexed_debug_witness(
    bundle: &VerifiedBundle,
    obligation: Option<&str>,
) -> Option<Result<ReplayedInductionDebugWitness, String>> {
    if !recognizes_manifest(bundle.manifest(), false) {
        return None;
    }
    let selection = match obligation {
        None => DebugObligation::Default,
        Some(id @ ("base" | "step")) => DebugObligation::Explicit(id),
        Some(_) => return Some(Err("debug obligation requires base or step".to_owned())),
    };
    Some(verify(bundle, false, Some(selection)).and_then(|(_, witness)| {
        witness.ok_or_else(|| "debug requires a replayed indexed witness for the selected obligation".to_owned())
    }))
}

/// Verify a proof-only bundle, preserving the original entry point.
pub fn verify_induction_proven_bundle(
    directory: &Path,
) -> Option<Result<VerifiedInductionProof, String>> {
    verify_induction(directory, true)
}

/// Verify a qualified Rust induction bundle. Older Rust encoder builds can be
/// revalidated when regenerated queries still match the archived bytes.
pub fn verify_induction_bundle(directory: &Path) -> Option<Result<VerifiedInductionProof, String>> {
    verify_induction(directory, false)
}

fn verify_induction(
    directory: &Path,
    proof_only: bool,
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
    if !recognizes_manifest(&manifest, proof_only) {
        return None;
    }
    Some(verify_integrity(directory).and_then(|bundle| verify(&bundle, proof_only, None).map(|(proof, _)| proof)))
}

fn recognizes_manifest(manifest: &JsonValue, proof_only: bool) -> bool {
    let identified = || -> Result<bool, String> {
        let result = manifest.at("result")?;
        Ok(string(manifest, "schema_version")? == BUNDLE_SCHEMA
            && string(manifest, "command")? == ALGORITHM
            && string(manifest.at("build")?, "id")?.starts_with("q3aformal-rust-")
            && matches_induction_status(string(result, "status")?, result.at("bound")?.number()?, proof_only))
    };
    identified().unwrap_or(false)
}

fn matches_induction_status(status: &str, depth: u64, proof_only: bool) -> bool {
    status == STATUS
        || (!proof_only && (status == "FAIL" || status == format!("NOT_{depth}_INDUCTIVE")))
}

fn verify(
    bundle: &VerifiedBundle,
    proof_only: bool,
    debug: Option<DebugObligation<'_>>,
) -> Result<(VerifiedInductionProof, Option<ReplayedInductionDebugWitness>), String> {
    let manifest = bundle.manifest();
    if !string(manifest.at("build")?, "id")?.starts_with("q3aformal-rust-") {
        return Err("bundle does not identify a Rust induction producer".to_owned());
    }
    let result = manifest.at("result")?;
    require_string(manifest, "command", ALGORITHM)?;
    let status = string(result, "status")?;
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
    if !(1..=8).contains(&depth) || !matches_induction_status(status, depth, proof_only) {
        return Err("bundle induction depth or status is unsupported".to_owned());
    }
    let archived_encoder = component(manifest, "sat_bit_blaster")?;
    if archived_encoder.len() != 64
        || !archived_encoder
            .bytes()
            .all(|byte| byte.is_ascii_hexdigit())
    {
        return Err("bundle induction SAT encoder fingerprint is malformed".to_owned());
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
        status,
        ALGORITHM,
        &assumptions,
    )?;
    validate_result_document(
        &summary,
        "Q3A-RUN-SUMMARY-1",
        property_name,
        status,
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
        return Err("induction bundle requires exactly base and step queries".to_owned());
    }
    let generated = check_direct_k_induction(&model, property_name, depth, INDUCTION_BUNDLE_LIMITS)
        .map_err(|error| error.to_string())?;
    let reproduced = match generated.conclusion {
        InductionConclusion::Proven => STATUS.to_owned(),
        InductionConclusion::Counterexample => "FAIL".to_owned(),
        InductionConclusion::NotKInductive => format!("NOT_{depth}_INDUCTIVE"),
        _ => {
            return Err(
                "induction query re-execution did not certify feasibility, base and step"
                    .to_owned(),
            );
        }
    };
    if reproduced != status {
        return Err("regenerated induction result disagrees with the saved status".to_owned());
    }
    let feasibility_bound = generated.initial_feasibility.transitions;
    let horizon = induction_assertion_horizon(&model, property).map_err(|error| error.to_string())?;
    let incomplete = horizon != 0
        || bounded_assumptions_boundary_incomplete(&model, feasibility_bound)
            .map_err(|error| error.to_string())?;
    require_string(
        result,
        "boundary_obligations",
        if incomplete { "INCOMPLETE" } else { "COMPLETE" },
    )?;
    let mut obligation_drat_records = [0; 2];
    let mut proof_count = 0;
    let mut witness_frames = [None, None];
    for (index, (id, regenerated)) in [("base", generated.base), ("step", generated.step)]
        .into_iter()
        .enumerate()
    {
        let query = &queries[index];
        let kind = induction_query_kind(depth, id);
        let path = format!("queries/{property_name}.{id}.cnf");
        let regenerated =
            regenerated.ok_or_else(|| format!("regenerated obligation {id} is missing"))?;
        let query_status = match regenerated.status {
            SatStatus::Satisfiable => "SAT_REPLAY_VALIDATED",
            SatStatus::Unsatisfiable => "UNSAT_CHECKED",
            SatStatus::Unknown => {
                return Err(format!("regenerated obligation {id} was inconclusive"));
            }
        };
        let digest = string(query, "cnf_sha256")?;
        for document in [query, &property_queries[index], &summary_queries[index]] {
            for (key, expected) in [
                ("id", id),
                ("kind", kind.as_str()),
                ("status", query_status),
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
            || regenerated.query_cnf.as_deref() != Some(saved_query.as_slice())
        {
            return Err(format!(
                "regenerated induction query CNF differs from the saved {id} obligation"
            ));
        }
        if regenerated.status == SatStatus::Satisfiable {
            witness_frames[index] = Some(verify_saved_witness(
                bundle,
                &model,
                property,
                WitnessIdentity {
                    id,
                    depth,
                    model_hash,
                    query_hash: digest,
                },
            )?);
        } else {
            let proof_path = format!("properties/{property_name}/{id}.q3adrat");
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
            proof_count += 1;
            obligation_drat_records[index] = checked.proof_records;
        }
    }
    let witness_count = witness_frames.iter().flatten().count();
    let capture = (witness_count != 0).then(|| verify_capture(bundle, &model, property)).transpose()?;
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
        "replay_validated_witness",
        "indexed_induction_witness",
        "waveform_capture",
    ];
    if bundle
        .artifacts()
        .values()
        .any(|record| !ordinary.contains(&record.role.as_str()))
        || [
            ("checked_drat_proof", proof_count),
            ("query_cnf", 2),
            ("replay_validated_witness", witness_count),
            ("indexed_induction_witness", witness_count),
            ("waveform_capture", usize::from(witness_count != 0)),
        ]
        .iter()
        .any(|(role, count)| {
            bundle
                .artifacts()
                .values()
                .filter(|record| record.role == *role)
                .count()
                != *count
        })
    {
        return Err("induction bundle contains unexpected evidence".to_owned());
    }
    let debug_witness = if let Some(selection) = debug {
        let id = match selection {
            DebugObligation::Default if status == "FAIL" => "base",
            DebugObligation::Default => "step",
            DebugObligation::Explicit(id) => id,
        };
        let step = id == "step";
        let candidate_frame = witness_frames[usize::from(step)]
            .ok_or_else(|| "debug requires a replayed indexed witness for the selected obligation".to_owned())?;
        let (captured_signals, default_signals) = capture
            .ok_or_else(|| "replayed induction witness is missing a validated waveform capture".to_owned())?;
        let path = format!("properties/{property_name}/{id}.trace.q3atrace");
        let sha256 = bundle.artifacts().get(&path)
            .ok_or_else(|| "replayed induction witness is missing its indexed trace".to_owned())?.sha256.clone();
        let debug_session = debug_session(bundle, &model, property, ReplayedIndexedTrace {
            path, sha256, captured_signals, default_signals,
        })?;
        Some(ReplayedInductionDebugWitness {
            run_id: run_id.to_owned(),
            property: property_name.to_owned(),
            result_status: status.to_owned(),
            model_sha256: model_hash.to_owned(),
            depth,
            obligation: id.to_owned(),
            candidate_frame,
            frame_count: depth + horizon + u64::from(step),
            debug_session,
        })
    } else {
        None
    };
    let proof = VerifiedInductionProof {
        run_id: run_id.to_owned(),
        property: property_name.to_owned(),
        model_sha256: model_hash.to_owned(),
        depth,
        feasibility_bound,
        drat_records: obligation_drat_records.iter().sum(),
        obligation_drat_records,
        result_status: status.to_owned(),
        base_witness_frame: witness_frames[0],
        step_witness_frame: witness_frames[1],
    };
    Ok((proof, debug_witness))
}

struct WitnessIdentity<'a> {
    id: &'a str,
    depth: u64,
    model_hash: &'a str,
    query_hash: &'a str,
}

fn verify_saved_witness(
    bundle: &VerifiedBundle,
    model: &TIRModule,
    property: &TIRProperty,
    identity: WitnessIdentity<'_>,
) -> Result<u64, String> {
    let WitnessIdentity {
        id,
        depth,
        model_hash,
        query_hash,
    } = identity;
    let path = format!("properties/{}/{id}.trace.q3atrace", property.name);
    let index = artifact(bundle, &path, "indexed_induction_witness", MAX_EVIDENCE)?;
    let mut indexed = IndexedTrace::new(Cursor::new(index)).map_err(|error| error.to_string())?;
    let horizon =
        induction_assertion_horizon(model, property).map_err(|error| error.to_string())?;
    let frames = depth + horizon + u64::from(id == "step");
    if indexed.frame_count() != frames
        || indexed.property() != property.name
        || model.signals.len() > 32
        || indexed.signals().len() != model.signals.len()
    {
        return Err(format!(
            "saved {id} indexed induction trace dimensions or identity disagree"
        ));
    }
    let mut values = vec![vec![0; model.signals.len()]; frames as usize];
    let mut signal_order: Vec<_> = model.signals.iter().enumerate().collect();
    signal_order.sort_unstable_by_key(|(_, signal)| &signal.name);
    for (id, &(column, expected)) in signal_order.iter().enumerate() {
        let signal = &indexed.signals()[id];
        if signal.name != expected.name || signal.width as u64 != expected.width {
            return Err(format!(
                "indexed induction witness signal identity differs for '{}'",
                expected.name
            ));
        }
        let mut previous = 0;
        let mut start = 0;
        indexed
            .visit_signal_changes(id, |frame, value| {
                let frame = frame as usize;
                for sample in &mut values[start..frame] {
                    sample[column] = previous;
                }
                start = frame;
                previous = value.to_uint64().map_err(std::io::Error::other)?;
                Ok(())
            })
            .map_err(|error| error.to_string())?;
        for sample in &mut values[start..] {
            sample[column] = previous;
        }
    }
    let failure_frame =
        validate_induction_witness(model, &property.name, &values, depth, id == "step")?;
    if indexed.candidate_frame() != failure_frame {
        return Err(format!(
            "saved {id} indexed induction candidate differs from replay"
        ));
    }
    let text_path = format!("properties/{}/{id}.witness.txt", property.name);
    let text = artifact(bundle, &text_path, "replay_validated_witness", MAX_EVIDENCE)?;
    let expected = serialize_induction_witness(InductionWitnessText {
        model,
        property: &property.name,
        step: id == "step",
        depth,
        frame_count: frames,
        failure_frame,
        trace: &values,
        model_hash,
        query_hash,
    })?;
    if text != expected.as_bytes() {
        return Err(format!(
            "saved {id} induction witness text differs from the validated indexed trace"
        ));
    }
    Ok(failure_frame)
}

pub struct InductionWitnessText<'a> {
    pub model: &'a TIRModule,
    pub property: &'a str,
    pub step: bool,
    pub depth: u64,
    pub frame_count: u64,
    pub failure_frame: u64,
    pub trace: &'a [Vec<u64>],
    pub model_hash: &'a str,
    pub query_hash: &'a str,
}

/// Record the canonical text companion of a replayed induction witness.
pub fn serialize_induction_witness(witness: InductionWitnessText<'_>) -> Result<String, String> {
    let InductionWitnessText {
        model,
        property,
        step,
        depth,
        frame_count,
        failure_frame,
        trace,
        model_hash,
        query_hash,
    } = witness;
    let valid_attempt = if step {
        failure_frame == depth
    } else {
        failure_frame < depth
    };
    if trace.len() as u64 != frame_count
        || failure_frame >= frame_count
        || !valid_attempt
        || trace.iter().any(|frame| frame.len() != model.signals.len())
    {
        return Err("induction witness dimensions or failure frame disagree".to_owned());
    }
    let id = if step { "step" } else { "base" };
    let mut expected = format!(
        "Q3A_INDUCTION_WITNESS 1\nobligation {id}\ndepth {depth}\nmodel_sha256 {model_hash}\nquery_sha256 {query_hash}\n"
    );
    if step {
        for frame in 0..depth {
            writeln!(expected, "property {property} frame={frame} value=TRUE").unwrap();
        }
    }
    writeln!(
        expected,
        "property {property} frame={failure_frame} value=FALSE"
    )
    .unwrap();
    let mut signal_order: Vec<_> = model.signals.iter().enumerate().collect();
    signal_order.sort_unstable_by_key(|(_, signal)| &signal.name);
    for (frame, sample) in trace.iter().enumerate() {
        writeln!(expected, "frame {frame}").unwrap();
        for &(column, signal) in &signal_order {
            writeln!(
                expected,
                "signal {} width={} value=0x{:x}",
                signal.name, signal.width, sample[column]
            )
            .unwrap();
        }
    }
    writeln!(expected, "replay VALIDATED frame={failure_frame}").unwrap();
    Ok(expected)
}

fn verify_capture(
    bundle: &VerifiedBundle,
    model: &TIRModule,
    property: &TIRProperty,
) -> Result<(Vec<String>, Vec<String>), String> {
    let capture = json_artifact(bundle, "trace/capture.json", "waveform_capture")?;
    require_string(&capture, "schema", "Q3A-WAVEFORM-CAPTURE-1")?;
    require_string(&capture, "property", &property.name)?;
    let requested = capture
        .at("requested")?
        .array()?
        .iter()
        .map(JsonValue::string)
        .collect::<Result<Vec<_>, _>>()?;
    let selected =
        select_capture_signals(model, property, capture.at("all")?.boolean()?, &requested)
            .map_err(|error| error.to_string())?;
    let signals = capture.at("signals")?.array()?;
    if signals.len() != selected.len() {
        return Err("saved induction waveform capture signal count differs".to_owned());
    }
    for (saved, &index) in signals.iter().zip(&selected) {
        let expected = &model.signals[index];
        require_string(saved, "name", &expected.name)?;
        require_string(saved, "role", &expected.role)?;
        if saved.at("width")?.number()? != expected.width {
            return Err("saved induction waveform capture signal width differs".to_owned());
        }
    }
    let captured_signals = selected
        .into_iter()
        .map(|index| model.signals[index].name.clone())
        .collect::<Vec<_>>();
    let mut default_signals = Vec::new();
    for name in requested.into_iter().chain(captured_signals.iter().map(String::as_str)) {
        if !default_signals.iter().any(|selected| selected == name) {
            default_signals.push(name.to_owned());
            if default_signals.len() == 8 {
                break;
            }
        }
    }
    Ok((captured_signals, default_signals))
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
    validate_run_configuration(bundle, &config, property, clock, depth, assumptions)
}

pub(super) fn validate_run_configuration(
    bundle: &VerifiedBundle,
    config: &JsonValue,
    property: &str,
    clock: &str,
    depth: u64,
    assumptions: &[&str],
) -> Result<(), String> {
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
        require_string(config, key, expected)?;
    }
    let build_id = string(config, "build_id")?;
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
