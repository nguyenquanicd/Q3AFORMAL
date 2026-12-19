use crate::bundle_create::{
    InductionBundle, InductionEvidence, InductionObligation, ReplayedBmcBundleRequest,
    write_induction_bundle, write_induction_contradiction_bundle,
};
use q3aformal_bundle::{
    INDUCTION_BUNDLE_LIMITS as PROVE_LIMITS, InductionWitnessText, induction_query_kind,
    serialize_induction_witness,
};
use q3aformal_model::{TIRModule, TypedExpression, serialize_tir};
use q3aformal_sat::{
    CHECKER_ID, DratLimits, SatStatus, artifact_metadata_for_inputs, sha256_hex, sha256_reader,
    verify_drat_artifact_for_inputs, write_drat_artifact,
};
use q3aformal_source_manager::ProjectSourceSnapshot;
use q3aformal_transition::{
    InductionConclusion, KInductionResult, bounded_assumptions_boundary_incomplete,
    check_bounded_assertion_activation, check_direct_k_induction, induction_assertion_horizon,
};
use std::borrow::Cow;
use std::collections::BTreeMap;
use std::ffi::OsString;
use std::fs::{self, File};
use std::path::{Path, PathBuf};
use std::process::ExitCode;
use std::time::Instant;

const MAX_DEPTH: u64 = 8;
const MAX_SIGNALS: usize = 32;
const MAX_TOTAL_SIGNAL_BITS: u64 = 128;
const MAX_EQUATIONS: usize = 64;
const MAX_EXPRESSION_NODES: usize = 2048;
const MAX_SOURCE_BYTES: usize = 1024 * 1024;
const MAX_SOURCES: usize = 32;
const MAX_DRAT_CHECKER_BYTES: u64 = 256 * 1024 * 1024;
const RESET_POLICY: &str = "Q3A-P0-R0.9.1: synchronous reset is modeled in each transition; RTL initial state is unconstrained; generated $past history-valid state is false in base/BMC frame zero and arbitrary in the induction step";

struct InductionInvocation<'a> {
    project: &'a Path,
    property: &'a str,
    output_prefix: &'a Path,
    bundle_directory: Option<&'a Path>,
    trace_all: bool,
    trace_signals: Vec<&'a str>,
    depth: u64,
    auto: bool,
}

fn parse_arguments(arguments: &[OsString]) -> Option<InductionInvocation<'_>> {
    let options = arguments.get(6..)?;
    if arguments[0] != "prove" || arguments[2] != "--engine" || arguments[4] != "--property" {
        return None;
    }
    let auto = match arguments[3].to_str()? {
        "induction" => false,
        "auto" => true,
        _ => return None,
    };
    let project = Path::new(arguments[1].to_str()?);
    let property = arguments[5].to_str()?;
    if property.is_empty()
        || !property
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || b"_.$-".contains(&byte))
    {
        return None;
    }
    // The reference only moves the induction options into order for an
    // explicitly selected automatic engine.
    let (depth, prefix, mut remaining) = match options {
        [k, depth, output, prefix, rest @ ..] if k == "--k" && output == "--output-prefix" => {
            (Some(depth), prefix, rest)
        }
        [output, prefix, k, depth, rest @ ..]
            if auto && output == "--output-prefix" && k == "--k" =>
        {
            (Some(depth), prefix, rest)
        }
        [key, prefix, rest @ ..] if key == "--output-prefix" => (None, prefix, rest),
        _ => return None,
    };
    let mut bundle_directory = None;
    let mut trace_all = false;
    let mut trace_signals = Vec::new();
    while !remaining.is_empty() {
        remaining = match remaining {
            [key, directory, rest @ ..] if key == "--bundle-dir" && bundle_directory.is_none() => {
                let directory = directory.to_str()?;
                if directory.is_empty() || directory.starts_with("--") {
                    return None;
                }
                bundle_directory = Some(Path::new(directory));
                rest
            }
            [key, rest @ ..] if key == "--trace-all" && !trace_all => {
                trace_all = true;
                rest
            }
            [key, name, rest @ ..] if key == "--trace-signal" => {
                trace_signals.push(name.to_str()?);
                rest
            }
            _ => return None,
        };
    }
    if bundle_directory.is_none() && (trace_all || !trace_signals.is_empty()) {
        return None;
    }
    let depth = if let Some(depth) = depth {
        let value = depth.to_str()?;
        if !value.bytes().all(|byte| byte.is_ascii_digit()) {
            return None;
        }
        value.parse::<u64>().ok()?
    } else {
        1
    };
    if depth == 0 || depth > MAX_DEPTH {
        return None;
    }
    let prefix = prefix.to_str()?;
    if prefix.is_empty() || prefix.starts_with("--") {
        return None;
    }
    Some(InductionInvocation {
        project,
        property,
        output_prefix: Path::new(prefix),
        bundle_directory,
        trace_all,
        trace_signals,
        depth,
        auto,
    })
}

/// Route eligible, evidence-complete product k-induction proofs through Rust.
pub fn try_run(arguments: &[OsString]) -> Option<ExitCode> {
    let InductionInvocation {
        project,
        property: property_name,
        output_prefix,
        bundle_directory,
        trace_all,
        trace_signals,
        depth,
        auto,
    } = parse_arguments(arguments)?;
    if !output_prefix_available(output_prefix) || bundle_directory.is_some_and(Path::exists) {
        return None;
    }

    let started = Instant::now();
    let snapshot = q3aformal_source_manager::capture_project_source_snapshot(project)?;
    let model = q3aformal_source_manager::lower_bmc_project_model(project)?;
    let serialized_model = serialize_tir(&model);
    if !eligible_model(&model, &snapshot, property_name) {
        return None;
    }

    let selected = model
        .properties
        .iter()
        .find(|item| item.name == property_name)?;
    if bundle_directory.is_some() {
        q3aformal_waveform::select_capture_signals(&model, selected, trace_all, &trace_signals)
            .ok()?;
    }
    let result = check_direct_k_induction(&model, property_name, depth, PROVE_LIMITS).ok()?;
    let feasibility_status = result.initial_feasibility.status;
    let feasibility_bound = result.initial_feasibility.transitions;
    let incomplete_boundary = induction_assertion_horizon(&model, selected).ok()? != 0
        || bounded_assumptions_boundary_incomplete(&model, feasibility_bound).ok()?;
    let activation = if feasibility_status == SatStatus::Satisfiable {
        check_bounded_assertion_activation(&model, property_name, feasibility_bound, PROVE_LIMITS)
            .ok()?
    } else {
        SatStatus::Unknown
    };
    if q3aformal_source_manager::capture_project_source_snapshot(project).as_ref()
        != Some(&snapshot)
    {
        return None;
    }
    let drafts = prepare_induction_artifacts(&serialized_model, &model, property_name, &result)?;
    let bundle_obligations = if bundle_directory.is_some()
        && result.conclusion != InductionConclusion::InconsistentModel
    {
        Some(induction_bundle_obligations(&drafts, &result)?)
    } else {
        None
    };
    let files = publish_induction_artifacts(output_prefix, &drafts)?;
    let elapsed_ms = started.elapsed().as_millis().min(u128::from(u64::MAX)) as u64;
    let run_configuration = render_run_configuration(&snapshot, &model, property_name, depth);
    if let Some(directory) = bundle_directory {
        let exported = if let Some(obligations) = bundle_obligations {
            write_induction_bundle(InductionBundle {
                output_directory: directory,
                snapshot: &snapshot,
                serialized_model: &serialized_model,
                model: &model,
                property: selected,
                run_configuration: &run_configuration,
                depth,
                duration_ms: elapsed_ms,
                incomplete_boundary,
                limits: PROVE_LIMITS,
                trace_all,
                trace_signals: &trace_signals,
                conclusion: result.conclusion,
                obligations,
            })
        } else {
            write_induction_contradiction_bundle(
                ReplayedBmcBundleRequest {
                    output_directory: directory,
                    snapshot: &snapshot,
                    serialized_model: &serialized_model,
                    model: &model,
                    property_name,
                    vacuity: "NOT_APPLICABLE",
                    duration_ms: elapsed_ms,
                    result: &result.initial_feasibility,
                },
                &run_configuration,
            )
            .map(|_| ())
        };
        if let Err(error) = exported {
            eprintln!("Q3A_INDUCTION_ERROR {error}");
            return Some(ExitCode::from(3));
        }
        eprintln!("Q3A_BUNDLE_CREATED {}", quoted_path(directory));
    }
    let status = product_status(result.conclusion, depth);
    let exit_code = product_exit_code(result.conclusion);
    let decisions = result.initial_feasibility.solve.decisions
        + result
            .base
            .as_ref()
            .map_or(0, |obligation| obligation.solve.decisions)
        + result
            .step
            .as_ref()
            .map_or(0, |obligation| obligation.solve.decisions);
    let propagations = result.initial_feasibility.solve.propagations
        + result
            .base
            .as_ref()
            .map_or(0, |obligation| obligation.solve.propagations)
        + result
            .step
            .as_ref()
            .map_or(0, |obligation| obligation.solve.propagations);
    let result_json = render_result_json(
        &run_configuration,
        bundle_directory,
        property_name,
        ResultSummary {
            status: &status,
            exit_code,
            feasibility_status,
            feasibility_bound,
            incomplete_boundary,
            activation,
            elapsed_ms,
            decisions,
            propagations,
            auto,
        },
    );
    println!("{result_json}");
    eprintln!("Q3A_PROVE_STAGE ELABORATION");
    print_obligation("initial-feasibility", &result.initial_feasibility);
    if let Some(base) = &result.base {
        print_obligation("base", base);
    }
    if let Some(step) = &result.step {
        print_obligation("step", step);
    }
    eprintln!("Q3A_INDUCTION_DEPTH {depth}");
    eprintln!("Q3A_INDUCTION_BASE_FRAMES 0..{}", depth - 1);
    eprintln!("Q3A_INDUCTION_STEP_FRAMES 0..{depth}");
    eprintln!("Q3A_INDUCTION_PROPERTY {}", quoted_property(property_name));
    eprintln!(
        "Q3A_INDUCTION_MODEL_SHA256 {}",
        sha256_hex(serialized_model.as_bytes()).ok()?
    );
    eprintln!("Q3A_INDUCTION_INPUT_SHA256 {}", model.input_hash);
    eprintln!("Q3A_INDUCTION_CHECKER_ID {CHECKER_ID}");
    eprintln!("Q3A_INDUCTION_MODEL_SCHEMA {}", model.schema_version);
    print_artifact_path(&files, "base.cnf", "Q3A_INDUCTION_CNF_BASE");
    print_artifact_path(&files, "step.cnf", "Q3A_INDUCTION_CNF_STEP");
    print_artifact_path(&files, "initial.cnf", "Q3A_INDUCTION_CNF_INITIAL");
    eprintln!("Q3A_INDUCTION_STATUS {status}");
    if result.conclusion == InductionConclusion::InconsistentModel {
        eprintln!("Q3A_INDUCTION_FEASIBILITY_BOUND {feasibility_bound}");
    }
    if result.conclusion == InductionConclusion::Proven {
        eprintln!("Q3A_INDUCTION_CERTIFICATE INDUCTIVE_PROOF_ACCEPTED");
    }
    if result.conclusion == InductionConclusion::Counterexample {
        eprintln!("Q3A_INDUCTION_CERTIFICATE COUNTEREXAMPLE_REPLAYED");
        if let Some(frame) = result
            .base
            .as_ref()
            .and_then(|base| base.counterexample_frame)
        {
            eprintln!("Q3A_INDUCTION_COUNTEREXAMPLE_FRAME {frame}");
        }
    }
    if result.conclusion == InductionConclusion::NotKInductive {
        eprintln!("Q3A_INDUCTION_STEP_SCOPE COUNTERMODEL_NOT_REACHABLE_FAILURE");
    }
    eprintln!("Q3A_INDUCTION_SCOPE GENERATED_TIR_MODEL");
    print_artifact_path(&files, "base.q3adrat", "Q3A_INDUCTION_PROOF_BASE");
    print_artifact_path(&files, "step.q3adrat", "Q3A_INDUCTION_PROOF_STEP");
    print_artifact_path(&files, "initial.q3adrat", "Q3A_INDUCTION_PROOF_INITIAL");
    print_artifact_path(&files, "base.witness.txt", "Q3A_INDUCTION_WITNESS_BASE");
    print_artifact_path(&files, "step.witness.txt", "Q3A_INDUCTION_WITNESS_STEP");
    Some(ExitCode::from(exit_code))
}

fn product_status(conclusion: InductionConclusion, depth: u64) -> String {
    match conclusion {
        InductionConclusion::Proven => "PROVEN".to_owned(),
        InductionConclusion::Counterexample => "FAIL".to_owned(),
        InductionConclusion::NotKInductive => format!("NOT_{depth}_INDUCTIVE"),
        InductionConclusion::InconsistentModel => "INCONSISTENT_MODEL_OR_ASSUMPTIONS".to_owned(),
        InductionConclusion::Unknown => "UNKNOWN".to_owned(),
    }
}

fn product_exit_code(conclusion: InductionConclusion) -> u8 {
    match conclusion {
        InductionConclusion::Proven | InductionConclusion::Counterexample => 0,
        InductionConclusion::NotKInductive | InductionConclusion::InconsistentModel => 1,
        InductionConclusion::Unknown => 3,
    }
}

fn print_obligation(name: &str, result: &q3aformal_transition::BmcResult) {
    let status = match result.status {
        SatStatus::Satisfiable => "SAT",
        SatStatus::Unsatisfiable => "UNSAT",
        SatStatus::Unknown => "UNKNOWN",
    };
    eprintln!("Q3A_INDUCTION_OBLIGATION {name} {status}");
    if result.status == SatStatus::Unsatisfiable && result.drat_checked {
        eprintln!("Q3A_INDUCTION_CACHE {name} DISABLED");
        eprintln!(
            "Q3A_INDUCTION_OBLIGATION {name} CHECKED records={}",
            result.drat_records
        );
    }
    if let Some(frame) = result
        .counterexample_frame
        .or(result.induction_step_countermodel_frame)
    {
        eprintln!("Q3A_INDUCTION_REPLAY {name} VALIDATED frame={frame}");
    }
}

fn print_artifact_path(files: &PublishedArtifacts, suffix: &str, label: &str) {
    if let Some(path) = files.paths.get(suffix) {
        eprintln!("{label} {}", quoted_path(path));
    }
}

fn eligible_model(module: &TIRModule, snapshot: &ProjectSourceSnapshot, property: &str) -> bool {
    let Some(selected) = module
        .properties
        .iter()
        .find(|candidate| candidate.name == property)
    else {
        return false;
    };
    snapshot.manifest_version == 2
        && (1..=MAX_SOURCES).contains(&snapshot.sources.len())
        && snapshot.headers.is_empty()
        && snapshot.filelists.is_empty()
        && snapshot.parameters.is_empty()
        && snapshot.macros.is_empty()
        && snapshot.include_dirs.is_empty()
        && snapshot.external_source_root_count == 0
        && snapshot.manifest.contents.len() <= MAX_SOURCE_BYTES
        && snapshot
            .sources
            .iter()
            .try_fold(0_usize, |total, source| {
                total.checked_add(source.contents.len())
            })
            .is_some_and(|total| total <= MAX_SOURCE_BYTES)
        && snapshot.source_set_sha256 == module.input_hash
        && snapshot.profile_id == module.semantic_profile
        && snapshot.top_module == module.name
        && module.clocks.len() == 1
        && module.signals.len() <= MAX_SIGNALS
        && module
            .signals
            .iter()
            .try_fold(0_u64, |total, signal| total.checked_add(signal.width))
            .is_some_and(|total| total <= MAX_TOTAL_SIGNAL_BITS)
        && module.combinational_equations.len() + module.next_state_equations.len() <= MAX_EQUATIONS
        && selected.kind == "assert"
        && module
            .properties
            .iter()
            .filter(|item| item.kind == "assume" || item.name == property)
            .map(expression_node_count_property)
            .sum::<usize>()
            <= MAX_EXPRESSION_NODES
        && module
            .combinational_equations
            .iter()
            .chain(&module.next_state_equations)
            .map(|equation| expression_node_count(&equation.expression))
            .sum::<usize>()
            <= MAX_EXPRESSION_NODES
}

fn expression_node_count_property(property: &q3aformal_model::TIRProperty) -> usize {
    property
        .antecedent
        .terms
        .iter()
        .map(|term| expression_node_count(&term.predicate))
        .sum::<usize>()
        + property
            .consequent
            .as_ref()
            .map(|sequence| {
                sequence
                    .terms
                    .iter()
                    .map(|term| expression_node_count(&term.predicate))
                    .sum::<usize>()
            })
            .unwrap_or(0)
}

fn expression_node_count(expression: &TypedExpression) -> usize {
    expression.operands.iter().fold(1_usize, |count, operand| {
        count.saturating_add(expression_node_count(operand))
    })
}

#[derive(Default)]
struct PublishedArtifacts {
    paths: BTreeMap<String, PathBuf>,
}

struct ArtifactDraft<'a> {
    suffix: String,
    contents: Cow<'a, [u8]>,
}

fn induction_bundle_obligations<'a>(
    drafts: &'a [ArtifactDraft<'_>],
    result: &'a KInductionResult,
) -> Option<[InductionObligation<'a>; 2]> {
    let bytes = |suffix: &str| {
        drafts
            .iter()
            .find(|draft| draft.suffix == suffix)
            .map(|draft| draft.contents.as_ref())
    };
    let obligation = |phase: &str, result: &'a q3aformal_transition::BmcResult| {
        let evidence = match result.status {
            SatStatus::Unsatisfiable => {
                InductionEvidence::CheckedProof(bytes(&format!("{phase}.q3adrat"))?)
            }
            SatStatus::Satisfiable => {
                let (frames, candidate) = if phase == "base" {
                    (&result.counterexample_trace, result.counterexample_frame?)
                } else {
                    (
                        &result.induction_step_countermodel_trace,
                        result.induction_step_countermodel_frame?,
                    )
                };
                InductionEvidence::ReplayedWitness {
                    text: bytes(&format!("{phase}.witness.txt"))?,
                    frames,
                    candidate,
                }
            }
            SatStatus::Unknown => return None,
        };
        Some(InductionObligation {
            query: bytes(&format!("{phase}.cnf"))?,
            evidence,
        })
    };
    Some([
        obligation("base", result.base.as_ref()?)?,
        obligation("step", result.step.as_ref()?)?,
    ])
}

fn prepare_induction_artifacts<'a>(
    serialized_model: &str,
    model: &TIRModule,
    property: &str,
    result: &'a KInductionResult,
) -> Option<Vec<ArtifactDraft<'a>>> {
    let model_hash = sha256_hex(serialized_model.as_bytes()).ok()?;
    let mut drafts = Vec::new();
    if result.initial_feasibility.status != SatStatus::Satisfiable {
        append_obligation_artifacts(
            &mut drafts,
            model,
            property,
            result.depth,
            "initial",
            serialized_model,
            &model_hash,
            &result.initial_feasibility,
        )?;
    }
    if let Some(base) = &result.base {
        append_obligation_artifacts(
            &mut drafts,
            model,
            property,
            result.depth,
            "base",
            serialized_model,
            &model_hash,
            base,
        )?;
    }
    if let Some(step) = &result.step {
        append_obligation_artifacts(
            &mut drafts,
            model,
            property,
            result.depth,
            "step",
            serialized_model,
            &model_hash,
            step,
        )?;
    }
    (!drafts.is_empty()).then_some(drafts)
}

fn publish_induction_artifacts(
    output_prefix: &Path,
    drafts: &[ArtifactDraft<'_>],
) -> Option<PublishedArtifacts> {
    let absolute_prefix = absolute_output_prefix(output_prefix)?;
    let mut paths = PublishedArtifacts::default();
    for draft in drafts {
        let path = append_suffix(&absolute_prefix, &format!(".{}", draft.suffix));
        if path.exists() {
            return None;
        }
        paths.paths.insert(draft.suffix.clone(), path);
    }

    let stage = append_suffix(
        &absolute_prefix,
        &format!(
            ".rust-stage-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .ok()?
                .as_nanos()
        ),
    );
    fs::create_dir(&stage).ok()?;
    let staged: Vec<_> = drafts
        .iter()
        .enumerate()
        .map(|(index, draft)| (stage.join(format!("artifact-{index}")), draft))
        .collect();
    for (path, draft) in &staged {
        if fs::write(path, draft.contents.as_ref()).is_err() {
            let _ = fs::remove_dir_all(&stage);
            return None;
        }
    }

    let mut published = Vec::new();
    for (source, draft) in &staged {
        let destination = paths.paths.get(&draft.suffix)?;
        if fs::rename(source, destination).is_err() {
            for path in published {
                let _ = fs::remove_file(path);
            }
            let _ = fs::remove_dir_all(&stage);
            return None;
        }
        published.push(destination.clone());
    }
    let _ = fs::remove_dir(&stage);
    Some(paths)
}

#[allow(clippy::too_many_arguments)]
fn append_obligation_artifacts<'a>(
    drafts: &mut Vec<ArtifactDraft<'a>>,
    model: &TIRModule,
    property: &str,
    depth: u64,
    obligation: &str,
    serialized_model: &str,
    model_hash: &str,
    result: &'a q3aformal_transition::BmcResult,
) -> Option<()> {
    let query = result.query_cnf.as_deref()?;
    drafts.push(ArtifactDraft {
        suffix: format!("{obligation}.cnf"),
        contents: Cow::Borrowed(query),
    });
    match result.status {
        SatStatus::Unsatisfiable => {
            if !result.drat_checked || result.drat_records == 0 {
                return None;
            }
            let proof_body = result.drat_proof.as_deref()?;
            let query_kind = if obligation == "initial" {
                "initial-feasibility".to_owned()
            } else {
                induction_query_kind(depth, obligation)
            };
            let artifact = frame_checked_proof(
                &query_kind,
                serialized_model,
                query,
                proof_body,
                result.drat_records,
            )?;
            drafts.push(ArtifactDraft {
                suffix: format!("{obligation}.q3adrat"),
                contents: Cow::Owned(artifact),
            });
        }
        SatStatus::Satisfiable if obligation == "base" || obligation == "step" => {
            let (frame, trace) = if obligation == "base" {
                (result.counterexample_frame?, &result.counterexample_trace)
            } else {
                (
                    result.induction_step_countermodel_frame?,
                    &result.induction_step_countermodel_trace,
                )
            };
            let query_hash = sha256_hex(query).ok()?;
            let witness = serialize_induction_witness(InductionWitnessText {
                model,
                property,
                step: obligation == "step",
                depth,
                frame_count: result.transitions.checked_add(1)?,
                failure_frame: frame,
                trace,
                model_hash,
                query_hash: &query_hash,
            })
            .ok()?
            .into_bytes();
            drafts.push(ArtifactDraft {
                suffix: format!("{obligation}.witness.txt"),
                contents: Cow::Owned(witness),
            });
        }
        SatStatus::Satisfiable => return None,
        SatStatus::Unknown => {}
    }
    Some(())
}

fn frame_checked_proof(
    query_kind: &str,
    serialized_model: &str,
    query_cnf: &[u8],
    proof_body: &[u8],
    proof_records: u64,
) -> Option<Vec<u8>> {
    let metadata =
        artifact_metadata_for_inputs(query_kind, serialized_model.as_bytes(), query_cnf).ok()?;
    let mut artifact = Vec::new();
    let framed = write_drat_artifact(proof_body, proof_records, &metadata, &mut artifact);
    if !framed.accepted {
        return None;
    }
    let checked = verify_drat_artifact_for_inputs(
        query_kind,
        serialized_model.as_bytes(),
        query_cnf,
        &artifact,
        DratLimits {
            maximum_memory_bytes: MAX_DRAT_CHECKER_BYTES,
            ..DratLimits::default()
        },
    )
    .ok()?;
    (checked.accepted && checked.proof_records == proof_records).then_some(artifact)
}

fn absolute_output_prefix(prefix: &Path) -> Option<PathBuf> {
    let parent = prefix
        .parent()
        .filter(|path| !path.as_os_str().is_empty())
        .unwrap_or_else(|| Path::new("."));
    Some(fs::canonicalize(parent).ok()?.join(prefix.file_name()?))
}

fn output_prefix_available(prefix: &Path) -> bool {
    let Some(absolute_prefix) = absolute_output_prefix(prefix) else {
        return false;
    };
    [
        "initial.cnf",
        "initial.q3adrat",
        "base.cnf",
        "base.q3adrat",
        "base.witness.txt",
        "step.cnf",
        "step.q3adrat",
        "step.witness.txt",
    ]
    .iter()
    .all(|suffix| !append_suffix(&absolute_prefix, &format!(".{suffix}")).exists())
}

fn append_suffix(path: &Path, suffix: &str) -> PathBuf {
    let mut output = path.as_os_str().to_os_string();
    output.push(suffix);
    PathBuf::from(output)
}

struct ResultSummary<'a> {
    status: &'a str,
    exit_code: u8,
    feasibility_status: SatStatus,
    feasibility_bound: u64,
    incomplete_boundary: bool,
    activation: SatStatus,
    elapsed_ms: u64,
    decisions: u64,
    propagations: u64,
    auto: bool,
}

fn render_run_configuration(
    snapshot: &ProjectSourceSnapshot,
    model: &TIRModule,
    property: &str,
    depth: u64,
) -> String {
    let build_id = std::env::current_exe()
        .ok()
        .and_then(|path| File::open(path).ok())
        .and_then(|file| sha256_reader(file).ok())
        .unwrap_or_default();
    let source_records = snapshot
        .sources
        .iter()
        .map(|source| {
            format!(
                "{{\"path\":{},\"sha256\":{}}}",
                json_string(&source.relative_path),
                json_string(&source.sha256)
            )
        })
        .collect::<Vec<_>>()
        .join(",");
    let clock = model.clocks.first().map(String::as_str).unwrap_or("");
    let mut output = String::from("{\"engine\":\"induction\",\"build_id\":");
    output.push_str(&json_string(&build_id));
    output.push_str(",\"source_set_sha256\":");
    output.push_str(&json_string(&snapshot.source_set_sha256));
    output.push_str(",\"project_manifest_sha256\":");
    output.push_str(&json_string(&snapshot.manifest.sha256));
    output.push_str(&format!(
        ",\"manifest_version\":{}",
        snapshot.manifest_version
    ));
    output.push_str(",\"top_module\":");
    output.push_str(&json_string(&snapshot.top_module));
    output.push_str(",\"semantic_profile\":");
    output.push_str(&json_string(&snapshot.profile_id));
    output.push_str(",\"property\":");
    output.push_str(&json_string(property));
    output.push_str(",\"property_kind\":\"assert\",\"goal\":\"safety\",\"clock\":");
    output.push_str(&json_string(clock));
    output.push_str(",\"reset_initial_policy\":");
    output.push_str(&json_string(RESET_POLICY));
    output.push_str(",\"workers\":1,\"induction_depth\":");
    output.push_str(&depth.to_string());
    output.push_str(
        ",\"timeout_ms\":0,\"parameters\":{},\"macros\":{},\"include_dirs\":[],\"sources\":[",
    );
    output.push_str(&source_records);
    let assumptions = model
        .properties
        .iter()
        .filter(|item| item.kind == "assume")
        .map(|item| json_string(&item.name))
        .collect::<Vec<_>>()
        .join(",");
    output.push_str("],\"headers\":[],\"assumptions\":[");
    output.push_str(&assumptions);
    output.push_str("],\"resource_policy\":");
    output.push_str(&json_string(&format!(
        "Rust k-induction envelope: depth <= {MAX_DEPTH}, signals <= {MAX_SIGNALS}, total signal width <= {MAX_TOTAL_SIGNAL_BITS}, decisions <= {}, propagations <= {}; host working-set telemetry not collected",
        PROVE_LIMITS.decisions, PROVE_LIMITS.propagations
    )));
    output.push_str(",\"resource_telemetry\":\"NOT_MEASURED\"}");
    output
}

fn render_result_json(
    run_configuration: &str,
    bundle_directory: Option<&Path>,
    property: &str,
    summary: ResultSummary<'_>,
) -> String {
    let ResultSummary {
        status,
        exit_code,
        feasibility_status,
        feasibility_bound,
        incomplete_boundary,
        activation,
        elapsed_ms,
        decisions,
        propagations,
        auto,
    } = summary;
    let mut output = String::from("{\"schema_version\":1,\"exit_code\":");
    output.push_str(&exit_code.to_string());
    output.push_str(",\"status\":");
    output.push_str(&json_string(status));
    if let Some(directory) = bundle_directory {
        output.push_str(",\"bundle_dir\":");
        output.push_str(&quoted_path(directory));
    }
    if auto {
        output.push_str(
            ",\"engine_selection\":{\"requested\":\"auto\",\"selected\":\"induction\",\"reason\":\"induction_requested\"}",
        );
    }
    output.push_str(",\"run_configuration\":");
    output.push_str(run_configuration);
    output.push_str(",\"elapsed_ms\":");
    output.push_str(&elapsed_ms.to_string());
    output.push_str(",\"solver_stats\":{\"decisions\":");
    output.push_str(&decisions.to_string());
    output.push_str(",\"propagations\":");
    output.push_str(&propagations.to_string());
    output.push_str("},\"properties\":[{\"name\":");
    output.push_str(&json_string(property));
    output.push_str(",\"status\":");
    output.push_str(&json_string(status));
    output.push_str(",\"environment_feasibility\":{\"status\":");
    let feasibility_label = match feasibility_status {
        SatStatus::Satisfiable => "SAT",
        SatStatus::Unsatisfiable => "UNSAT",
        SatStatus::Unknown => "UNKNOWN",
    };
    output.push_str(&json_string(feasibility_label));
    output.push_str(",\"scope\":\"FINITE_PREFIX\",\"bound\":");
    output.push_str(&feasibility_bound.to_string());
    output.push_str("},\"vacuity\":{\"status\":");
    output.push_str(&json_string(match feasibility_status {
        SatStatus::Satisfiable if activation == SatStatus::Satisfiable => {
            "NOT_DETECTED_WITHIN_SCOPE"
        }
        _ => "INCOMPLETE",
    }));
    output.push_str(",\"scope\":\"BOUNDED\",\"activation\":");
    output.push_str(&json_string(match feasibility_status {
        SatStatus::Satisfiable if activation == SatStatus::Satisfiable => "REACHED",
        SatStatus::Satisfiable if activation == SatStatus::Unsatisfiable => "NOT_REACHED",
        SatStatus::Satisfiable => "UNKNOWN",
        _ => "NOT_CHECKED",
    }));
    output.push_str(",\"feasibility\":");
    output.push_str(&json_string(feasibility_label));
    output.push_str(",\"bound\":");
    output.push_str(&feasibility_bound.to_string());
    output.push_str(",\"boundary_obligations\":");
    output.push_str(if incomplete_boundary {
        "\"INCOMPLETE\""
    } else {
        "\"COMPLETE\""
    });
    output.push_str("}}]}");
    output
}

fn json_string(value: &str) -> String {
    let mut output = String::from("\"");
    for character in value.chars() {
        match character {
            '"' => output.push_str("\\\""),
            '\\' => output.push_str("\\\\"),
            '\n' => output.push_str("\\n"),
            '\r' => output.push_str("\\r"),
            '\t' => output.push_str("\\t"),
            character if character.is_control() => {
                use std::fmt::Write as _;
                let _ = write!(output, "\\u{:04x}", character as u32);
            }
            character => output.push(character),
        }
    }
    output.push('"');
    output
}

fn quoted_property(property: &str) -> String {
    json_string(property)
}

fn quoted_path(path: &Path) -> String {
    let path = path.to_string_lossy();
    let portable = path
        .strip_prefix("\\\\?\\UNC\\")
        .map(|suffix| format!("\\\\{suffix}"))
        .or_else(|| path.strip_prefix("\\\\?\\").map(str::to_owned))
        .unwrap_or_else(|| path.into_owned());
    json_string(&portable)
}

#[cfg(test)]
mod tests {
    use super::{MAX_DEPTH, expression_node_count, json_string};
    use q3aformal_model::TypedExpression;

    #[test]
    fn json_strings_escape_quotes_controls_and_backslashes() {
        assert_eq!(json_string("a\\b\n\"c"), "\"a\\\\b\\n\\\"c\"");
    }

    #[test]
    fn supported_depth_is_intentionally_bounded() {
        assert_eq!(MAX_DEPTH, 8);
        let expression = TypedExpression {
            operands: vec![TypedExpression::default()],
            ..TypedExpression::default()
        };
        assert_eq!(expression_node_count(&expression), 2);
    }
}
