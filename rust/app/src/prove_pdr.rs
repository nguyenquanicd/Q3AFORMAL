//! Product PDR route for a deliberately narrow, exact-query-gated Rust slice.
//!
//! Candidate search is never a proof result. The route returns `PROVEN` or `UNREACHABLE` only
//! after the product initiation, consecution, and safety queries are each
//! solved UNSAT, framed as product DRAT artifacts, and independently checked.

use q3aformal_model::{TIRModule, TypedExpression, parse_tir_model_for_replay};
use q3aformal_sat::{
    CHECKER_ID, DratLimits, SatStatus, SolveLimits, artifact_metadata_for_inputs, sha256_hex,
    sha256_reader, solve_cnf, solve_cnf_with_drat_memory, verify_drat_artifact_stream_for_inputs,
    verify_drat_cnf, write_drat_artifact_stream,
};
use q3aformal_source_manager::{ProjectProofDefaults, ProjectSourceSnapshot, SnapshotFile};
use q3aformal_transition::{
    BmcResult, PdrConclusion, PdrInvariant, PdrSearchResult, ProductPdrObligationCnf,
    check_direct_assertion_with_query_cnf, check_direct_cover_with_query_cnf,
    product_initial_feasibility_cnf, regenerate_product_pdr_obligations,
    search_direct_pdr_candidate, search_direct_pdr_cover_candidate,
};
use std::collections::BTreeSet;
use std::ffi::OsString;
use std::fs::{self, File, OpenOptions};
use std::io::{BufWriter, Cursor, Write};
use std::path::{Path, PathBuf};
use std::process::ExitCode;
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{Instant, SystemTime, UNIX_EPOCH};

const MAX_NATIVE_SEARCH_DEPTH: usize = 16;
const DEFAULT_PRODUCT_DEPTH: usize = 32;
const MAX_PRODUCT_DEPTH: usize = 128;
const MAX_QUERIES: usize = 10_000;
const MAX_SIGNALS: usize = 32;
const MAX_TOTAL_SIGNAL_BITS: u64 = 128;
const MAX_EQUATIONS: usize = 64;
const MAX_SOURCE_BYTES: usize = 1024 * 1024;
const MAX_PROOF_RECORDS: u64 = 1_000_000;
const MAX_PROOF_BYTES: u64 = 64 * 1024 * 1024;
const MAX_CHECKER_MEMORY_BYTES: u64 = 256 * 1024 * 1024;
const SOLVE_LIMITS: SolveLimits = SolveLimits {
    decisions: 100_000,
    propagations: 2_000_000,
    restart_search: false,
};
const RESET_POLICY: &str = "Q3A-P0-R0.9.1: synchronous reset is modeled in each transition; RTL initial state is unconstrained; generated $past history-valid state is false in base/BMC frame zero and arbitrary in the induction step";
static NEXT_STAGING_ID: AtomicU64 = AtomicU64::new(0);

/// Run the exact-form native product route. `None` means the C++ reference
/// remains responsible for the command or that the Rust slice could not
/// re-establish the product proof obligations.
pub fn try_run(arguments: &[OsString]) -> Option<ExitCode> {
    let manifest_selected = arguments.get(2)? != "--engine";
    let snapshot = if manifest_selected {
        // PDR requires an evidence directory even when selected by the manifest.
        let (options, trailing) = arguments[2..].as_chunks::<2>();
        if !trailing.is_empty() || !options.iter().any(|pair| pair[0] == "--evidence-dir") {
            return None;
        }
        Some(q3aformal_source_manager::capture_project_source_snapshot(
            Path::new(&arguments[1]),
        )?)
    } else {
        None
    };
    let invocation = parse_arguments(
        arguments,
        snapshot.as_ref().map(|item| &item.proof_defaults),
    )?;
    let auto = invocation.auto;
    let mut result = run_native(invocation, snapshot.as_ref())?;
    if auto {
        // Every native outcome ends with the command's final JSON record.
        let end = result.output.len() - 2;
        debug_assert_eq!(&result.output[end..], "}\n");
        result.output.insert_str(
            end,
            ",\"engine_selection\":{\"requested\":\"auto\",\"selected\":\"pdr\",\"reason\":\"unbounded_reachability\"}",
        );
    }
    if let Some(progress) = result.progress {
        eprint!("{progress}");
    }
    print!("{}", result.output);
    Some(ExitCode::from(result.exit_code))
}

struct PdrInvocation<'a> {
    project: &'a Path,
    property: &'a str,
    evidence_dir: &'a Path,
    bundle_dir: Option<&'a Path>,
    maximum_depth: usize,
    maximum_queries: usize,
    auto: bool,
}

fn parse_arguments<'a>(
    arguments: &'a [OsString],
    defaults: Option<&'a ProjectProofDefaults>,
) -> Option<PdrInvocation<'a>> {
    if arguments.first()? != "prove" {
        return None;
    }
    let project = Path::new(arguments.get(1)?.to_str()?);
    let (engine, property, options, manifest_depth) = if arguments.get(2)? == "--engine" {
        if arguments.get(4)? != "--property" {
            return None;
        }
        (
            arguments[3].to_str()?,
            arguments.get(5)?.to_str()?,
            &arguments[6..],
            None,
        )
    } else {
        let defaults = defaults?;
        (
            defaults.engine.as_deref()?,
            defaults.property.as_deref()?,
            &arguments[2..],
            defaults.depth,
        )
    };
    let auto = match engine {
        "pdr" => false,
        "auto" => true,
        _ => return None,
    };
    if property.is_empty()
        || !property
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || b"_.$-".contains(&byte))
    {
        return None;
    }
    let mut seen = BTreeSet::new();
    let mut evidence_dir = None;
    let mut bundle_dir = None;
    let mut maximum_depth = None;
    let mut maximum_queries = MAX_QUERIES;
    let (options, trailing) = options.as_chunks::<2>();
    if !trailing.is_empty() {
        return None;
    }
    for pair in options {
        let key = pair[0].to_str()?;
        let value = pair[1].to_str()?;
        if value.is_empty() || value.starts_with("--") || !seen.insert(key) {
            return None;
        }
        match key {
            "--evidence-dir" => evidence_dir = Some(Path::new(value)),
            "--bundle-dir" => bundle_dir = Some(Path::new(value)),
            "--max-depth" if defaults.is_none() || auto => {
                maximum_depth = Some(parse_limit(value, 1..=MAX_PRODUCT_DEPTH)?);
            }
            "--max-queries" => maximum_queries = parse_limit(value, 1..=MAX_QUERIES)?,
            "--feasibility-frames" => {
                parse_limit(value, 0..=0)?;
            }
            _ => return None,
        }
    }
    let maximum_depth = match (maximum_depth, manifest_depth) {
        (Some(depth), _) => depth,
        (None, Some(depth)) => {
            let depth = usize::try_from(depth).ok()?;
            if !(1..=MAX_PRODUCT_DEPTH).contains(&depth) {
                return None;
            }
            depth
        }
        (None, None) => DEFAULT_PRODUCT_DEPTH,
    };
    let evidence_dir = evidence_dir?;
    if !output_directory_available(evidence_dir)
        || bundle_dir.is_some_and(|path| !output_directory_available(path))
    {
        return None;
    }
    Some(PdrInvocation {
        project,
        property,
        evidence_dir,
        bundle_dir,
        maximum_depth,
        maximum_queries,
        auto,
    })
}

fn parse_limit(value: &str, bounds: std::ops::RangeInclusive<usize>) -> Option<usize> {
    if !value.bytes().all(|byte| byte.is_ascii_digit()) {
        return None;
    }
    let number = value.parse().ok()?;
    bounds.contains(&number).then_some(number)
}

struct NativeResult {
    output: String,
    progress: Option<String>,
    exit_code: u8,
}

fn run_native(
    invocation: PdrInvocation<'_>,
    supplied_snapshot: Option<&ProjectSourceSnapshot>,
) -> Option<NativeResult> {
    let PdrInvocation {
        project,
        property,
        evidence_dir,
        bundle_dir,
        maximum_depth,
        maximum_queries,
        auto: _,
    } = invocation;
    let started = Instant::now();
    let memory = crate::memory_budget::MemoryBudget::new().ok()?;
    let captured_snapshot;
    let snapshot = if let Some(snapshot) = supplied_snapshot {
        snapshot
    } else {
        captured_snapshot = q3aformal_source_manager::capture_project_source_snapshot(project)?;
        &captured_snapshot
    };
    if !eligible_snapshot(snapshot) {
        return None;
    }
    let serialized_model = q3aformal_source_manager::lower_pdr_project_json(project)?;
    if serialized_model.len() > MAX_SOURCE_BYTES {
        return None;
    }
    let remaining_memory = memory.remaining().ok()?;
    if remaining_memory != 0 && serialized_model.len() as u64 > remaining_memory {
        return None;
    }
    let model = parse_tir_model_for_replay(&serialized_model).ok()?;
    if !eligible_model(&model, snapshot, property) {
        return None;
    }

    let feasibility = product_initial_feasibility_cnf(&model, property).ok()?;
    let feasibility_result = solve_cnf(&feasibility, SOLVE_LIMITS, &[]).ok()?;
    if feasibility_result.status == SatStatus::Unsatisfiable
        && bundle_dir.is_none()
        && model.properties.iter().any(|item| item.kind == "assume")
    {
        let mut proof = Vec::new();
        let checked = solve_cnf_with_drat_memory(
            &feasibility,
            SOLVE_LIMITS,
            &[],
            MAX_PROOF_RECORDS,
            &mut proof,
            |pending| memory.check(pending),
        )
        .ok()?;
        if checked.status != SatStatus::Unsatisfiable
            || checked.proof_record_count == 0
            || !verify_drat_cnf(&feasibility, &proof, DratLimits::default()).accepted
            || q3aformal_source_manager::capture_project_source_snapshot(project).as_ref()
                != Some(snapshot)
        {
            return None;
        }
        let build_id = current_binary_sha256()?;
        let run_configuration = render_run_configuration(
            snapshot,
            &model,
            property,
            maximum_depth,
            maximum_queries,
            &build_id,
            memory.reported_limit(),
        );
        let elapsed_ms = started.elapsed().as_millis();
        let is_assertion = model
            .properties
            .iter()
            .any(|item| item.name == property && item.kind == "assert");
        let vacuity = if is_assertion {
            ",\"vacuity\":{\"status\":\"INCOMPLETE\",\"scope\":\"BOUNDED\",\"activation\":\"NOT_CHECKED\",\"feasibility\":\"UNSAT\",\"bound\":0}"
        } else {
            ""
        };
        let property = json_string(property);
        let status = "INCONSISTENT_MODEL_OR_ASSUMPTIONS";
        return Some(NativeResult {
            exit_code: 1,
            progress: Some("Q3A_PROVE_STAGE ELABORATION\nQ3A_PDR_DEPTH 0\n".to_owned()),
            output: format!(
                "{{\"schema_version\":1,\"exit_code\":1,\"status\":\"{status}\",\"run_configuration\":{run_configuration},\"pdr_configuration\":{run_configuration},\"elapsed_ms\":{elapsed_ms},\"properties\":[{{\"name\":{property},\"status\":\"{status}\",\"environment_feasibility\":{{\"status\":\"UNSAT\",\"scope\":\"INITIAL_SAMPLE\",\"bound\":0}}{vacuity}}}]}}\n"
            ),
        });
    }
    if feasibility_result.status != SatStatus::Satisfiable
        || !feasibility.satisfies_assignment(&feasibility_result.assignment)
    {
        return None;
    }

    let is_cover = model
        .properties
        .iter()
        .find(|item| item.name == property)?
        .kind
        == "cover";
    let search_goal = if is_cover {
        search_direct_pdr_cover_candidate
    } else {
        search_direct_pdr_candidate
    };
    let search = search_goal(
        &model,
        property,
        maximum_depth.min(MAX_NATIVE_SEARCH_DEPTH),
        maximum_queries,
    )
    .ok();
    // A conclusive result inside our local work cap is valid for any larger
    // requested bound. Let the reference continue if the capped search stops
    // without a candidate rather than reporting a truncated product result.
    if maximum_depth > MAX_NATIVE_SEARCH_DEPTH
        && !search.as_ref().is_some_and(|result| {
            matches!(
                result.conclusion,
                PdrConclusion::InvariantCandidate | PdrConclusion::CounterexampleCandidate
            )
        })
    {
        return None;
    }
    if let Some(candidate) = search.as_ref()
        && candidate.conclusion == PdrConclusion::CounterexampleCandidate
    {
        if candidate.search_queries >= maximum_queries {
            return None;
        }
        let check_goal = if is_cover {
            check_direct_cover_with_query_cnf
        } else {
            check_direct_assertion_with_query_cnf
        };
        let result = check_goal(&model, property, candidate.depth as u64, SOLVE_LIMITS).ok()?;
        let (hit_frame, trace) = if is_cover {
            (result.cover_witness_frame?, &result.cover_witness_trace)
        } else {
            (result.counterexample_frame?, &result.counterexample_trace)
        };
        if result.status != SatStatus::Satisfiable
            || trace.len() as u64 != result.transitions + 1
            || hit_frame > result.transitions
        {
            return None;
        }
        memory.check(result.query_cnf.as_ref()?.len() as u64).ok()?;
        let build_id = current_binary_sha256()?;
        let run_configuration = render_run_configuration(
            snapshot,
            &model,
            property,
            maximum_depth,
            maximum_queries,
            &build_id,
            memory.reported_limit(),
        );
        if q3aformal_source_manager::capture_project_source_snapshot(project).as_ref()
            != Some(snapshot)
        {
            return None;
        }
        let directory = match bundle_dir {
            Some(path) => Some(path.to_path_buf()),
            None if is_cover => None,
            None => Some(default_witness_directory()?),
        };
        let duration_ms = started.elapsed().as_millis().min(u128::from(u64::MAX)) as u64;
        let bundle = directory
            .as_deref()
            .map(|directory| {
                crate::bundle_create::write_replayed_bmc_bundle(
                    crate::bundle_create::ReplayedBmcBundleRequest {
                        output_directory: directory,
                        snapshot,
                        serialized_model: &serialized_model,
                        model: &model,
                        property_name: property,
                        vacuity: if is_cover {
                            "NOT_APPLICABLE"
                        } else {
                            "NONVACUOUS"
                        },
                        duration_ms,
                        result: &result,
                    },
                )
            })
            .transpose()
            .ok()?;
        return Some(render_witness(
            &model,
            property,
            candidate,
            &result,
            bundle.as_deref(),
            &run_configuration,
            duration_ms,
        ));
    }
    if bundle_dir.is_some()
        || (is_cover
            && !search
                .as_ref()
                .is_some_and(|result| result.conclusion == PdrConclusion::InvariantCandidate))
    {
        return None;
    }
    let (invariant, proof_depth, search_queries, cnf_builds) = match search {
        Some(search) if search.conclusion == PdrConclusion::InvariantCandidate => (
            normalize_invariant(&search.invariant_candidate)?,
            search.depth,
            search.search_queries,
            search.cnf_builds,
        ),
        Some(search) => (
            PdrInvariant::new(),
            1,
            search.search_queries,
            search.cnf_builds,
        ),
        None => (PdrInvariant::new(), 1, 0, 0),
    };
    // An empty invariant is an initial candidate even when the experimental
    // search cannot encode this expression. The product route accepts it only
    // after all three exact aggregate obligations independently prove UNSAT.
    let obligations = regenerate_product_pdr_obligations(&model, property, &invariant).ok()?;
    if obligations.len() != 3 {
        return None;
    }

    let build_id = current_binary_sha256()?;
    let model_sha256 = sha256_hex(serialized_model.as_bytes()).ok()?;
    let run_configuration = render_run_configuration(
        snapshot,
        &model,
        property,
        maximum_depth,
        maximum_queries,
        &build_id,
        memory.reported_limit(),
    );
    let mut publisher = EvidencePublisher::new(evidence_dir, &serialized_model, &model_sha256)?;
    publisher.write_invariant(property, &invariant).ok()?;

    for obligation in &obligations {
        let query = obligation.cnf.to_dimacs().into_bytes();
        if query.len() as u64 > MAX_PROOF_BYTES {
            return None;
        }
        memory.check(query.len() as u64).ok()?;
        let mut proof_body = Vec::new();
        let solved = solve_cnf_with_drat_memory(
            &obligation.cnf,
            SOLVE_LIMITS,
            &[],
            MAX_PROOF_RECORDS,
            &mut proof_body,
            |pending| memory.check(pending),
        )
        .ok()?;
        if solved.status != SatStatus::Unsatisfiable
            || solved.proof_record_count == 0
            || proof_body.is_empty()
            || proof_body.len() as u64 > MAX_PROOF_BYTES
        {
            return None;
        }
        memory.check(proof_body.len() as u64).ok()?;
        publisher
            .write_obligation(
                obligation,
                &serialized_model,
                &query,
                &proof_body,
                solved.proof_record_count,
            )
            .ok()?;
    }

    if q3aformal_source_manager::capture_project_source_snapshot(project).as_ref() != Some(snapshot)
    {
        return None;
    }
    let published = publisher.publish(&run_configuration).ok()?;
    let elapsed_ms = started.elapsed().as_millis().min(u128::from(u64::MAX)) as u64;
    Some(NativeResult {
        exit_code: 0,
        progress: None,
        output: render_result(ProofSummary {
            property,
            build_id: &build_id,
            model_sha256: &model_sha256,
            evidence: &published,
            run_configuration: &run_configuration,
            records: &published.records,
            invariant: &invariant,
            depth: proof_depth,
            queries: search_queries,
            cnf_builds,
            elapsed_ms,
            is_cover,
        }),
    })
}

fn default_witness_directory() -> Option<PathBuf> {
    let nonce = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .ok()?
        .as_nanos();
    let sequence = NEXT_STAGING_ID.fetch_add(1, Ordering::Relaxed);
    Some(
        std::env::current_dir()
            .ok()?
            .join("q3aformal-results")
            .join(format!("witness-{}-{nonce}-{sequence}", std::process::id())),
    )
}

fn render_witness(
    model: &TIRModule,
    property: &str,
    search: &PdrSearchResult,
    result: &BmcResult,
    bundle: Option<&Path>,
    run_configuration: &str,
    elapsed_ms: u64,
) -> NativeResult {
    use std::fmt::Write as _;

    let bound = result.transitions;
    let (status, bounded_status, trace, frame, witness_label, detail, vacuity) = if let Some(
        frame,
    ) =
        result.cover_witness_frame
    {
        (
            "COVERED",
            "COVERED",
            &result.cover_witness_trace,
            frame,
            "COVER_WITNESS",
            "Q3A_BMC_COVER_SCOPE BOUNDED boundary_limited=no\nQ3A_BMC_COVER_RESULT WITNESS_FOUND\n",
            String::new(),
        )
    } else {
        (
            "FAIL",
            "BOUNDED_FAIL",
            &result.counterexample_trace,
            result
                .counterexample_frame
                .expect("replayed counterexample"),
            "COUNTEREXAMPLE_CANDIDATE",
            "Q3A_BMC_VACUITY NONVACUOUS\nQ3A_BMC_BOUNDARY_OBLIGATIONS COMPLETE\n",
            format!(
                ",\"vacuity\":{{\"status\":\"NOT_DETECTED_WITHIN_SCOPE\",\"scope\":\"BOUNDED\",\"activation\":\"REACHED\",\"feasibility\":\"SAT\",\"bound\":{bound},\"boundary_obligations\":\"COMPLETE\"}}"
            ),
        )
    };
    let scope = if bound == 0 {
        "INITIAL_SAMPLE"
    } else {
        "FINITE_PREFIX"
    };
    let property = json_string(property);
    let mut progress = format!(
        "Q3A_PROVE_STAGE ELABORATION\nQ3A_PDR_DEPTH {}\nQ3A_PDR_SEARCH_STATS queries={} cnf_builds={}\nQ3A_BMC_STATUS {bounded_status}\nQ3A_BMC_PROPERTY {property}\nQ3A_BMC_BOUND transitions={bound} frames={}\n{detail}Q3A_BMC_REPLAY VALIDATED\nQ3A_BMC_{witness_label} frame={frame}\n",
        search.depth,
        search.search_queries,
        search.cnf_builds,
        bound + 1,
    );
    for (index, values) in trace.iter().enumerate() {
        let _ = writeln!(progress, "Q3A_BMC_TRACE_FRAME frame={index}");
        for (signal, value) in model.signals.iter().zip(values) {
            let _ = writeln!(
                progress,
                "Q3A_BMC_TRACE_SIGNAL frame={index} name={} width={} value=0x{value:x}",
                signal.name, signal.width
            );
        }
    }
    let bundle_field = bundle.map_or_else(String::new, |path| {
        let directory = json_string(&path_text(path));
        let _ = writeln!(progress, "Q3A_BUNDLE_CREATED {directory}");
        format!(",\"bundle_dir\":{directory}")
    });
    let output = format!(
        "{{\"schema_version\":1,\"exit_code\":0,\"status\":\"{status}\"{bundle_field},\"run_configuration\":{run_configuration},\"pdr_configuration\":{run_configuration},\"elapsed_ms\":{elapsed_ms},\"properties\":[{{\"name\":{property},\"status\":\"{status}\",\"environment_feasibility\":{{\"status\":\"SAT\",\"scope\":\"{scope}\",\"bound\":{bound}}}{vacuity}}}]}}\n"
    );
    NativeResult {
        exit_code: 0,
        output,
        progress: Some(progress),
    }
}

pub(crate) fn eligible_snapshot(snapshot: &ProjectSourceSnapshot) -> bool {
    snapshot.manifest_version == 2
        && snapshot.profile_id == "Q3A-P0-R0.9.1"
        && !snapshot.sources.is_empty()
        && snapshot.filelists.is_empty()
        && snapshot.parameters.is_empty()
        && snapshot.macros.is_empty()
        && snapshot.external_source_root_count == 0
        && snapshot.manifest.contents.len() <= MAX_SOURCE_BYTES
        && snapshot
            .sources
            .iter()
            .chain(&snapshot.headers)
            .try_fold(MAX_SOURCE_BYTES, |left, file| {
                left.checked_sub(file.contents.len())
            })
            .is_some()
}

fn eligible_model(model: &TIRModule, snapshot: &ProjectSourceSnapshot, property: &str) -> bool {
    let Some(selected) = model
        .properties
        .iter()
        .find(|candidate| candidate.name == property)
    else {
        return false;
    };
    model.input_hash == snapshot.source_set_sha256
        && model.semantic_profile == snapshot.profile_id
        && model.name == snapshot.top_module
        && model.clocks.len() == 1
        && model.history_guards.is_empty()
        && model.signals.len() <= MAX_SIGNALS
        && model
            .signals
            .iter()
            .try_fold(0_u64, |total, signal| total.checked_add(signal.width))
            .is_some_and(|total| total <= MAX_TOTAL_SIGNAL_BITS)
        && model.combinational_equations.len() + model.next_state_equations.len() <= MAX_EQUATIONS
        && supported_initial_values(model)
        && !model
            .signals
            .iter()
            .any(|signal| signal.role == "initial_predicate")
        && matches!(selected.kind.as_str(), "assert" | "cover")
        && selected.consequent.is_none()
        && selected.disable_iff.is_none()
        && selected.history_guard_signal.is_empty()
        && selected.antecedent_history_guard_signal.is_empty()
        && selected.consequent_history_guard_signal.is_empty()
        && selected.antecedent.terms.len() == 1
        && selected.antecedent.terms[0].delay_from_previous == 0
        && selected.antecedent.terms[0].repeat_min == 1
        && selected.antecedent.terms[0].repeat_max == 1
        && selected.antecedent.automaton.state_count == 2
        && selected.antecedent.automaton.start_state == 0
        && selected.antecedent.automaton.accepting_state == 1
        && selected.antecedent.automaton.transitions.len() == 1
        && selected.antecedent.automaton.transitions[0].source_state == 0
        && selected.antecedent.automaton.transitions[0].target_state == 1
        && selected.antecedent.automaton.transitions[0].delay_cycles == 0
        && selected.antecedent.automaton.transitions[0].repeat_min == 1
        && selected.antecedent.automaton.transitions[0].repeat_max == 1
        && selected.antecedent.terms[0].predicate
            == selected.antecedent.automaton.transitions[0].predicate
        && supported_transition_shape(model)
        && supported_property_expression(model, &selected.antecedent.terms[0].predicate)
}

fn supported_initial_values(model: &TIRModule) -> bool {
    model.initial_values.iter().all(|initial| {
        initial.value.to_uint64().is_ok()
            && model.signals.iter().any(|signal| {
                signal.name == initial.signal
                    && signal.role == "state"
                    && signal.width == initial.value.width() as u64
            })
    })
}

fn supported_transition_shape(model: &TIRModule) -> bool {
    let states = &model.next_state_equations;
    if states.is_empty() {
        return model.combinational_equations.iter().all(|equation| {
            equation.expression.kind == "signal"
                && equation.expression.operands.is_empty()
                && equation.expression.width == equation.target_width
                && !equation.expression.is_signed
        });
    }
    if !(1..=2).contains(&states.len()) {
        return false;
    }
    if !states.iter().all(|state| {
        (1..=64).contains(&state.target_width)
            && (supported_state_expression(&state.expression, state.target_width, model)
                || supported_sampled_input(&state.expression, state.target_width, model)
                || supported_sampled_operation(&state.expression, state.target_width, model)
                || supported_mixed_arithmetic(&state.expression, state.target_width, model))
            && model.signals.iter().any(|signal| {
                signal.name == state.target
                    && signal.role == "state"
                    && signal.width == state.target_width
                    && !signal.is_signed
            })
    }) {
        return false;
    }
    match model.combinational_equations.as_slice() {
        [] => true,
        [equation] if states.len() == 1 && states[0].target_width == 1 => {
            equation.target_width == 1
                && equation.expression.width == 1
                && !equation.expression.is_signed
                && model.signals.iter().any(|signal| {
                    signal.name == equation.target
                        && signal.width == 1
                        && match signal.role.as_str() {
                            "output" => {
                                equation.expression.kind == "literal"
                                    && equation.expression.value == "1'b1"
                            }
                            "internal" => {
                                equation.expression.kind == "signal"
                                    && equation.expression.value == states[0].target
                            }
                            _ => false,
                        }
                })
        }
        _ => false,
    }
}

fn supported_sampled_input(expression: &TypedExpression, width: u64, model: &TIRModule) -> bool {
    expression.kind == "signal"
        && expression.operands.is_empty()
        && expression.width == width
        && !expression.is_signed
        && !model.clocks.contains(&expression.value)
        && model.signals.iter().any(|signal| {
            signal.name == expression.value
                && signal.role == "input"
                && signal.width == width
                && !signal.is_signed
        })
}

fn supported_sampled_operation(
    expression: &TypedExpression,
    width: u64,
    model: &TIRModule,
) -> bool {
    if expression.width != width || expression.is_signed {
        return false;
    }
    let is_input = |operand: &TypedExpression| supported_sampled_input(operand, width, model);
    let is_constant = |operand: &TypedExpression| {
        matches!(operand.kind.as_str(), "literal" | "constant")
            && operand.operands.is_empty()
            && operand.width == width
            && !operand.is_signed
    };
    match (
        expression.kind.as_str(),
        expression.value.as_str(),
        expression.operands.as_slice(),
    ) {
        ("unary", "~", [operand]) => is_input(operand),
        ("binary", "&" | "|" | "^" | "~^" | "^~" | "+" | "-", [left, right]) => {
            (is_input(left) && (is_input(right) || is_constant(right)))
                || (is_constant(left) && is_input(right))
        }
        _ => false,
    }
}

fn supported_mixed_arithmetic(expression: &TypedExpression, width: u64, model: &TIRModule) -> bool {
    let [left, right] = expression.operands.as_slice() else {
        return false;
    };
    let is_state = |operand: &TypedExpression| {
        operand.kind == "signal" && supported_state_expression(operand, width, model)
    };
    let is_input = |operand: &TypedExpression| supported_sampled_input(operand, width, model);
    expression.kind == "binary"
        && matches!(expression.value.as_str(), "+" | "-")
        && expression.width == width
        && !expression.is_signed
        && ((is_state(left) && is_input(right)) || (is_input(left) && is_state(right)))
}

fn supported_state_expression(expression: &TypedExpression, width: u64, model: &TIRModule) -> bool {
    if expression.width != width || expression.is_signed {
        return false;
    }
    match (expression.kind.as_str(), expression.operands.as_slice()) {
        ("signal", []) => model
            .next_state_equations
            .iter()
            .any(|state| state.target == expression.value && state.target_width == width),
        ("literal" | "constant", []) => true,
        ("unary", [operand]) if expression.value == "~" => {
            supported_state_expression(operand, width, model)
        }
        ("binary", [left, right])
            if matches!(
                expression.value.as_str(),
                "&" | "|" | "^" | "~^" | "^~" | "+" | "-"
            ) =>
        {
            supported_state_expression(left, width, model)
                && supported_state_expression(right, width, model)
        }
        ("conditional", [condition, when_true, when_false]) => {
            let supported = match expression.value.as_str() {
                "?:" => supported_state_condition(condition, model),
                "if" if model.semantic_profile == "Q3A-P0-R0.9.1" => {
                    supported_procedural_condition(condition, model)
                }
                "case"
                    if model.semantic_profile == "Q3A-P0-R0.9.1"
                        && model.next_state_equations.len() == 1 =>
                {
                    supported_procedural_condition(condition, model)
                }
                _ => false,
            };
            supported
                && [when_true, when_false].into_iter().all(|branch| {
                    supported_state_expression(branch, width, model)
                        || supported_mixed_arithmetic(branch, width, model)
                })
        }
        _ => false,
    }
}

fn supported_procedural_condition(expression: &TypedExpression, model: &TIRModule) -> bool {
    expression.width == 1
        && !expression.is_signed
        && match (expression.kind.as_str(), expression.operands.as_slice()) {
            ("casez_match", [selector, pattern, mask]) if expression.value == "masked-equality" => {
                selector.kind == "signal"
                    && supported_state_expression(selector, selector.width, model)
                    && [pattern, mask].iter().all(|operand| {
                        matches!(operand.kind.as_str(), "constant" | "literal")
                            && supported_state_expression(operand, selector.width, model)
                    })
            }
            ("signal", []) => true,
            ("unary", [operand]) if expression.value == "!" => {
                supported_procedural_condition(operand, model)
            }
            ("binary", [left, right]) if matches!(expression.value.as_str(), "&&" | "||") => {
                supported_procedural_condition(left, model)
                    && supported_procedural_condition(right, model)
            }
            ("binary", [left, right])
                if matches!(
                    expression.value.as_str(),
                    "==" | "!=" | "<" | "<=" | ">" | ">="
                ) =>
            {
                left.width == right.width
                    && (left.kind == "signal" || right.kind == "signal")
                    && [left, right].iter().all(|operand| {
                        matches!(operand.kind.as_str(), "signal" | "literal" | "constant")
                            && supported_state_expression(operand, left.width, model)
                    })
            }
            _ => false,
        }
}

fn supported_state_condition(expression: &TypedExpression, model: &TIRModule) -> bool {
    if expression.width != 1 || expression.is_signed {
        return false;
    }
    if supported_procedural_condition(expression, model) {
        return true;
    }
    match (expression.kind.as_str(), expression.operands.as_slice()) {
        ("unary", [operand]) if expression.value == "!" => {
            supported_state_condition(operand, model)
        }
        _ => supported_state_expression(expression, 1, model),
    }
}

fn supported_property_expression(model: &TIRModule, expression: &TypedExpression) -> bool {
    if model.next_state_equations.is_empty()
        && let [left, right] = expression.operands.as_slice()
    {
        return expression.kind == "binary"
            && expression.width == 1
            && matches!(expression.value.as_str(), "==" | "!=")
            && [left, right]
                .iter()
                .all(|operand| operand.kind == "signal" && !operand.is_signed)
            && left.width == right.width;
    }
    if let [first, second] = model.next_state_equations.as_slice() {
        let [left, right] = expression.operands.as_slice() else {
            return false;
        };
        return expression.kind == "binary"
            && expression.width == 1
            && matches!(expression.value.as_str(), "==" | "!=")
            && [left, right]
                .iter()
                .all(|operand| operand.kind == "signal" && !operand.is_signed)
            && left.width == right.width
            && ((left.value == first.target && right.value == second.target)
                || (left.value == second.target && right.value == first.target));
    }
    if let [state] = model.next_state_equations.as_slice()
        && state.target_width != 1
    {
        let [left, right] = expression.operands.as_slice() else {
            return false;
        };
        let is_state =
            |operand: &TypedExpression| operand.kind == "signal" && operand.value == state.target;
        return expression.kind == "binary"
            && expression.width == 1
            && is_state(left)
            && supported_procedural_condition(expression, model)
            && (matches!(right.kind.as_str(), "literal" | "constant")
                || (expression.value == "==" && is_state(right)));
    }
    if expression.kind == "literal" {
        return expression.value == "1'b1" && expression.width == 1;
    }
    if expression.kind == "unary"
        && expression.value == "!"
        && expression.operands.len() == 1
        && expression.width == 1
    {
        let operand = &expression.operands[0];
        return operand.kind == "signal"
            && operand.width == 1
            && model.next_state_equations.iter().any(|equation| {
                equation.target == operand.value
                    && equation.target_width == 1
                    && equation.expression.kind == "signal"
                    && equation.expression.value == operand.value
                    && equation.expression.width == 1
            });
    }
    if expression.kind == "signal" {
        return model.combinational_equations.iter().any(|equation| {
            equation.target == expression.value
                && equation.expression.kind == "literal"
                && equation.expression.value == "1'b1"
                && expression.width == 1
        });
    }
    if expression.kind != "binary" || expression.operands.len() != 2 || expression.width != 1 {
        return false;
    }
    let left = &expression.operands[0];
    let right = &expression.operands[1];
    if expression.value == "=="
        && left.kind == "signal"
        && right.kind == "signal"
        && left.width == 1
        && right.width == 1
        && !left.is_signed
        && !right.is_signed
    {
        return model.next_state_equations.iter().any(|state| {
            state.target == left.value
                && (left.value == right.value
                    || model.combinational_equations.iter().any(|alias| {
                        alias.target == right.value
                            && alias.expression.kind == "signal"
                            && alias.expression.value == state.target
                    }))
        });
    }
    if expression.value == "=="
        && left.kind == "concatenation"
        && left.operands.len() == 2
        && left.operands[0].kind == "literal"
        && left.operands[0].value == "1'b0"
        && left.operands[0].width == 1
        && left.operands[1].kind == "signal"
        && right.kind == "signal"
        && left.operands[1].value == right.value
        && left.operands[1].width == 2
        && right.width == 2
    {
        return true;
    }
    matches!(expression.value.as_str(), "!=" | "<" | "<=" | ">" | ">=")
        && left.kind == "signal"
        && right.kind == "literal"
        && left.width == 1
        && right.width <= 2
        && !right.is_signed
        && matches!(
            right.value.as_str(),
            "1'b0" | "1'b1" | "2'b00" | "2'b01" | "2'b10"
        )
        && model.combinational_equations.iter().any(|equation| {
            equation.target == left.value
                && equation.expression.kind == "literal"
                && equation.expression.value == "1'b1"
        })
}

fn normalize_invariant(invariant: &PdrInvariant) -> Option<PdrInvariant> {
    let mut normalized = BTreeSet::new();
    for clause in invariant {
        let mut literals = clause.clone();
        literals.sort_unstable_by_key(|literal| literal.unsigned_abs());
        if literals
            .windows(2)
            .any(|pair| pair[0].unsigned_abs() == pair[1].unsigned_abs())
            || !normalized.insert(literals)
        {
            return None;
        }
    }
    Some(normalized)
}

fn output_directory_available(path: &Path) -> bool {
    let parent = path
        .parent()
        .filter(|parent| !parent.as_os_str().is_empty())
        .unwrap_or_else(|| Path::new("."));
    !path.exists() && parent.is_dir()
}

fn current_binary_sha256() -> Option<String> {
    let executable = std::env::current_exe().ok()?;
    sha256_reader(File::open(executable).ok()?).ok()
}

#[derive(Clone)]
struct ObligationRecord {
    kind: String,
    query_sha256: String,
    proof_sha256: String,
}

struct EvidencePublisher<'a> {
    target: PathBuf,
    staging: PathBuf,
    serialized_model: &'a [u8],
    model_sha256: String,
    records: Vec<ObligationRecord>,
    published: bool,
}

impl<'a> EvidencePublisher<'a> {
    fn new(target: &Path, serialized_model: &'a str, model_sha256: &str) -> Option<Self> {
        let parent = target
            .parent()
            .filter(|parent| !parent.as_os_str().is_empty())
            .unwrap_or_else(|| Path::new("."));
        let target = fs::canonicalize(parent).ok()?.join(target.file_name()?);
        if target.exists() {
            return None;
        }
        let mut staging = None;
        for _ in 0..16 {
            let id = NEXT_STAGING_ID.fetch_add(1, Ordering::Relaxed);
            let name = format!(
                ".{}.q3a-rust-pdr-{}-{id}.tmp",
                target.file_name()?.to_string_lossy(),
                std::process::id()
            );
            let candidate = target.parent()?.join(name);
            match fs::create_dir(&candidate) {
                Ok(()) => {
                    staging = Some(candidate);
                    break;
                }
                Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => {}
                Err(_) => return None,
            }
        }
        Some(Self {
            target,
            staging: staging?,
            serialized_model: serialized_model.as_bytes(),
            model_sha256: model_sha256.to_owned(),
            records: Vec::with_capacity(3),
            published: false,
        })
    }

    fn write_invariant(&self, property: &str, invariant: &PdrInvariant) -> std::io::Result<()> {
        let mut text = format!(
            "Q3A_PDR_INVARIANT 3\n{}\n{property}\nproperty-cone-v1\n",
            self.model_sha256
        );
        for clause in invariant {
            for literal in clause {
                text.push_str(&format!("{literal} "));
            }
            text.push_str("0\n");
        }
        write_new_file(&self.staging.join("invariant.txt"), text.as_bytes())
    }

    fn write_obligation(
        &mut self,
        obligation: &ProductPdrObligationCnf,
        serialized_model: &str,
        query: &[u8],
        proof_body: &[u8],
        proof_records: u64,
    ) -> Result<(), String> {
        let kind = format!("pdr-{}", obligation.kind);
        let query_path = self.staging.join(format!("{}.cnf", obligation.kind));
        let proof_path = self.staging.join(format!("{}.q3adrat", obligation.kind));
        write_new_file(&query_path, query)
            .map_err(|error| format!("cannot write PDR query: {error}"))?;
        let metadata = artifact_metadata_for_inputs(
            kind.clone(),
            Cursor::new(self.serialized_model),
            Cursor::new(query),
        )
        .map_err(|error| format!("cannot form PDR artifact identity: {error}"))?;
        let proof_file = OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&proof_path)
            .map_err(|error| format!("cannot create PDR DRAT artifact: {error}"))?;
        let mut writer = BufWriter::new(proof_file);
        let framed = write_drat_artifact_stream(
            Cursor::new(proof_body),
            proof_records,
            &metadata,
            &mut writer,
        );
        if !framed.accepted || framed.proof_records != proof_records {
            return Err(format!(
                "cannot frame PDR DRAT artifact: {}",
                framed.message
            ));
        }
        writer
            .flush()
            .map_err(|error| format!("cannot flush PDR DRAT artifact: {error}"))?;
        drop(writer);
        let checked = verify_drat_artifact_stream_for_inputs(
            kind.clone(),
            Cursor::new(serialized_model.as_bytes()),
            query,
            File::open(&proof_path)
                .map_err(|error| format!("cannot reopen PDR DRAT artifact: {error}"))?,
            DratLimits {
                maximum_memory_bytes: MAX_CHECKER_MEMORY_BYTES,
                ..DratLimits::default()
            },
        )
        .map_err(|error| format!("cannot independently check PDR DRAT artifact: {error}"))?;
        if !checked.accepted || checked.proof_records != proof_records {
            return Err(format!(
                "independent PDR DRAT check failed: {}",
                checked.message
            ));
        }
        self.records.push(ObligationRecord {
            kind,
            query_sha256: sha256_hex(query)
                .map_err(|error| format!("cannot hash PDR query: {error}"))?,
            proof_sha256: sha256_reader(
                File::open(&proof_path)
                    .map_err(|error| format!("cannot reopen PDR proof for hashing: {error}"))?,
            )
            .map_err(|error| format!("cannot hash PDR proof: {error}"))?,
        });
        Ok(())
    }

    fn publish(mut self, run_configuration: &str) -> Result<PublishedEvidence, String> {
        if self.records.len() != 3 {
            return Err("PDR proof is missing one or more aggregate obligations".to_owned());
        }
        let obligations = render_obligation_records(&self.records);
        let envelope = format!(
            "{{\"schema_version\":1,\"model_sha256\":{},\"obligations\":[{}],\"run_configuration\":{run_configuration}}}\n",
            json_string(&self.model_sha256),
            obligations
        );
        write_new_file(
            &self.staging.join("run-configuration.json"),
            envelope.as_bytes(),
        )
        .map_err(|error| format!("cannot write PDR run configuration: {error}"))?;
        let config_sha256 = sha256_hex(envelope.as_bytes())
            .map_err(|error| format!("cannot hash PDR run configuration: {error}"))?;
        fs::rename(&self.staging, &self.target)
            .map_err(|error| format!("cannot publish PDR certificate directory: {error}"))?;
        self.published = true;
        Ok(PublishedEvidence {
            directory: self.target.clone(),
            run_configuration_sha256: config_sha256,
            records: self.records.clone(),
        })
    }
}

impl Drop for EvidencePublisher<'_> {
    fn drop(&mut self) {
        if !self.published {
            let _ = fs::remove_dir_all(&self.staging);
        }
    }
}

struct PublishedEvidence {
    directory: PathBuf,
    run_configuration_sha256: String,
    records: Vec<ObligationRecord>,
}

fn write_new_file(path: &Path, contents: &[u8]) -> std::io::Result<()> {
    let mut output = OpenOptions::new().write(true).create_new(true).open(path)?;
    output.write_all(contents)?;
    output.flush()
}

fn render_run_configuration(
    snapshot: &ProjectSourceSnapshot,
    model: &TIRModule,
    property: &str,
    maximum_depth: usize,
    maximum_queries: usize,
    build_id: &str,
    memory_limit: u64,
) -> String {
    let manifest_hash = &snapshot.manifest.sha256;
    let selected = model.properties.iter().find(|item| item.name == property);
    let property_kind = selected.map_or("assert", |item| item.kind.as_str());
    let goal = if property_kind == "cover" {
        "cover"
    } else {
        "safety"
    };
    let clock = selected.map_or("", |item| item.clock.as_str());
    let assumptions: Vec<_> = model
        .properties
        .iter()
        .filter(|item| item.kind == "assume")
        .map(|item| item.name.clone())
        .collect();
    format!(
        "{{\"engine\":\"pdr\",\"build_id\":{},\"source_set_sha256\":{},\"project_manifest_sha256\":{},\"manifest_version\":{},\"top_module\":{},\"semantic_profile\":{},\"property\":{},\"property_kind\":{},\"goal\":\"{goal}\",\"clock\":{},\"reset_initial_policy\":{},\"workers\":1,\"maximum_depth\":{maximum_depth},\"maximum_search_queries\":{maximum_queries},\"minimum_feasibility_bound\":0,\"search_private_limit_bytes\":{memory_limit},\"search_physical_reserve_bytes\":0,\"timeout_ms\":0,\"parameters\":{},\"macros\":{},\"include_dirs\":{},\"sources\":{},\"headers\":{},\"assumptions\":{}}}",
        json_string(build_id),
        json_string(&snapshot.source_set_sha256),
        json_string(manifest_hash),
        snapshot.manifest_version,
        json_string(&snapshot.top_module),
        json_string(&snapshot.profile_id),
        json_string(property),
        json_string(property_kind),
        json_string(clock),
        json_string(RESET_POLICY),
        render_settings(&snapshot.parameters),
        render_settings(&snapshot.macros),
        render_string_array(&snapshot.include_dirs),
        render_roster(&snapshot.sources),
        render_roster(&snapshot.headers),
        render_string_array(&assumptions),
    )
}

fn render_settings(settings: &std::collections::BTreeMap<String, String>) -> String {
    let entries = settings
        .iter()
        .map(|(key, value)| format!("{}:{}", json_string(key), json_string(value)))
        .collect::<Vec<_>>()
        .join(",");
    format!("{{{entries}}}")
}

fn render_string_array(values: &[String]) -> String {
    format!(
        "[{}]",
        values
            .iter()
            .map(|value| json_string(value))
            .collect::<Vec<_>>()
            .join(",")
    )
}

fn render_roster(files: &[SnapshotFile]) -> String {
    format!(
        "[{}]",
        files
            .iter()
            .map(|file| format!(
                "{{\"path\":{},\"sha256\":{}}}",
                json_string(&file.relative_path),
                json_string(&file.sha256)
            ))
            .collect::<Vec<_>>()
            .join(",")
    )
}

fn render_obligation_records(records: &[ObligationRecord]) -> String {
    records
        .iter()
        .map(|record| {
            format!(
                "{{\"kind\":{},\"query_sha256\":{},\"proof_sha256\":{}}}",
                json_string(&record.kind),
                json_string(&record.query_sha256),
                json_string(&record.proof_sha256)
            )
        })
        .collect::<Vec<_>>()
        .join(",")
}

struct ProofSummary<'a> {
    property: &'a str,
    build_id: &'a str,
    model_sha256: &'a str,
    evidence: &'a PublishedEvidence,
    run_configuration: &'a str,
    records: &'a [ObligationRecord],
    invariant: &'a PdrInvariant,
    depth: usize,
    queries: usize,
    cnf_builds: usize,
    elapsed_ms: u64,
    is_cover: bool,
}

fn render_result(summary: ProofSummary<'_>) -> String {
    let ProofSummary {
        property,
        build_id,
        model_sha256,
        evidence,
        run_configuration,
        records,
        invariant,
        depth,
        queries,
        cnf_builds,
        elapsed_ms,
        is_cover,
    } = summary;
    let obligations = render_obligation_records(records);
    let (status, vacuity) = if is_cover {
        ("UNREACHABLE", "")
    } else {
        (
            "PROVEN",
            ",\"vacuity\":{\"status\":\"INCOMPLETE\",\"scope\":\"UNAVAILABLE\",\"activation\":\"NOT_CHECKED\",\"feasibility\":\"NOT_CHECKED\"}",
        )
    };
    format!(
        "Q3A_PROVE_STAGE ELABORATION\nQ3A_PDR_DEPTH {depth}\nQ3A_PDR_SEARCH_STATS queries={queries} cnf_builds={cnf_builds}\nQ3A_PDR_CERTIFICATE VERIFIED clauses={}\n{{\"schema_version\":1,\"exit_code\":0,\"status\":\"{status}\",\"build_id\":{},\"run_configuration\":{},\"pdr_configuration\":{},\"certificate\":{{\"directory\":{},\"build_id\":{},\"checker_id\":{},\"model_sha256\":{},\"run_configuration_sha256\":{},\"obligations\":[{}]}},\"elapsed_ms\":{elapsed_ms},\"properties\":[{{\"name\":{},\"status\":\"{status}\",\"environment_feasibility\":{{\"status\":\"SAT\",\"scope\":\"INITIAL_SAMPLE\",\"bound\":0}}{vacuity}}}]}}\n",
        invariant.len(),
        json_string(build_id),
        run_configuration,
        run_configuration,
        json_string(&path_text(&evidence.directory)),
        json_string(build_id),
        json_string(CHECKER_ID),
        json_string(model_sha256),
        json_string(&evidence.run_configuration_sha256),
        obligations,
        json_string(property),
    )
}

fn path_text(path: &Path) -> String {
    let text = path.to_string_lossy();
    text.strip_prefix("\\\\?\\UNC\\")
        .map(|suffix| format!("\\\\{suffix}"))
        .or_else(|| text.strip_prefix("\\\\?\\").map(str::to_owned))
        .unwrap_or_else(|| text.into_owned())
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

#[cfg(test)]
mod tests {
    use super::{eligible_model, normalize_invariant, parse_arguments, supported_initial_values};
    use q3aformal_model::parse_tir_model_for_replay;
    use q3aformal_source_manager::ProjectProofDefaults;
    use q3aformal_transition::PdrInvariant;
    use std::ffi::OsString;

    #[test]
    fn native_pdr_cli_validates_supported_product_options() {
        let evidence_dir = std::env::temp_dir().join(format!(
            "q3a-pdr-parse-test-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap_or_default()
                .as_nanos()
        ));
        let accepted = [
            "prove",
            "project.q3a",
            "--engine",
            "pdr",
            "--property",
            "p_safe",
            "--evidence-dir",
            evidence_dir.to_str().unwrap(),
            "--max-depth",
            "8",
            "--max-queries",
            "1000",
        ]
        .into_iter()
        .map(OsString::from)
        .collect::<Vec<_>>();
        assert!(parse_arguments(&accepted, None).is_some());
        let defaulted = parse_arguments(&accepted[..8], None).unwrap();
        assert_eq!(defaulted.maximum_depth, 32);
        assert_eq!(defaulted.maximum_queries, 10_000);
        let mut automatic = accepted.clone();
        automatic[3] = "auto".into();
        assert!(parse_arguments(&automatic, None).unwrap().auto);
        for conflicting in [["--k", "2"], ["--frames", "2"], ["--output-prefix", "out"]] {
            let mut mixed = automatic.clone();
            mixed.extend(conflicting.into_iter().map(OsString::from));
            assert!(parse_arguments(&mixed, None).is_none());
        }
        for invalid in [
            ["--max-depth", "12"],
            ["--feasibility-frames", "1"],
            ["--trace-signal", "q"],
        ] {
            let mut duplicate = accepted.clone();
            duplicate.extend(invalid.into_iter().map(OsString::from));
            assert!(parse_arguments(&duplicate, None).is_none());
        }

        let invalid_depth = [
            "prove",
            "project.q3a",
            "--engine",
            "pdr",
            "--property",
            "p_safe",
            "--evidence-dir",
            evidence_dir.to_str().unwrap(),
            "--max-depth",
            "129",
            "--max-queries",
            "1000",
        ]
        .into_iter()
        .map(OsString::from)
        .collect::<Vec<_>>();
        assert!(parse_arguments(&invalid_depth, None).is_none());

        let mut manifest = vec![accepted[0].clone(), accepted[1].clone()];
        manifest.extend_from_slice(&accepted[6..8]);
        let mut defaults = ProjectProofDefaults {
            engine: Some("pdr".to_owned()),
            property: Some("p_safe".to_owned()),
            depth: Some(4),
        };
        assert_eq!(
            parse_arguments(&manifest, Some(&defaults))
                .unwrap()
                .maximum_depth,
            4
        );
        manifest.extend(["--max-depth", "8"].into_iter().map(OsString::from));
        assert!(parse_arguments(&manifest, Some(&defaults)).is_none());
        defaults.engine = Some("auto".to_owned());
        assert_eq!(
            parse_arguments(&manifest, Some(&defaults))
                .unwrap()
                .maximum_depth,
            8
        );
        manifest.extend(["--frames", "8"].into_iter().map(OsString::from));
        assert!(parse_arguments(&manifest, Some(&defaults)).is_none());
    }

    #[test]
    fn normalize_invariant_sorts_literals_and_rejects_tautological_clauses() {
        let mut invariant = PdrInvariant::new();
        invariant.insert(vec![2, 1]);
        assert_eq!(
            normalize_invariant(&invariant).unwrap().into_iter().next(),
            Some(vec![1, 2])
        );

        let mut tautology = PdrInvariant::new();
        tautology.insert(vec![1, -1]);
        assert!(normalize_invariant(&tautology).is_none());
    }

    #[test]
    fn unary_not_on_the_supported_self_hold_state_is_eligible() {
        let manifest = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("tests/fixtures/pdr-state-invariant/project.q3a");
        let snapshot = q3aformal_source_manager::capture_project_source_snapshot(&manifest)
            .expect("capture initialized-state fixture");
        let serialized = q3aformal_source_manager::lower_scalar_assignments_json(&manifest)
            .expect("lower initialized-state fixture");
        let model = parse_tir_model_for_replay(&serialized).expect("parse initialized-state T-IR");
        assert_eq!(model.initial_values.len(), 1);
        assert!(supported_initial_values(&model));
        assert!(eligible_model(&model, &snapshot, "p_safe"));
    }

    #[test]
    fn one_bit_initialized_state_with_qualified_property_is_eligible() {
        let manifest = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("tests/fixtures/pdr-initialized-self-equality/project.q3a");
        let snapshot = q3aformal_source_manager::capture_project_source_snapshot(&manifest)
            .expect("capture initialized-state equality fixture");
        let serialized = q3aformal_source_manager::lower_scalar_assignments_json(&manifest)
            .expect("lower initialized-state equality fixture");
        let model =
            parse_tir_model_for_replay(&serialized).expect("parse initialized-state equality T-IR");
        assert!(supported_initial_values(&model));
        assert!(eligible_model(&model, &snapshot, "p_safe"));
    }

    #[test]
    fn distinct_signal_comparison_requires_a_direct_state_alias() {
        let manifest = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("tests/fixtures/pdr-variable-equality/project.q3a");
        let snapshot = q3aformal_source_manager::capture_project_source_snapshot(&manifest)
            .expect("capture state-alias fixture");
        let serialized = q3aformal_source_manager::lower_scalar_assignments_json(&manifest)
            .expect("lower state-alias fixture");
        let mut model = parse_tir_model_for_replay(&serialized).expect("parse state-alias T-IR");
        assert!(eligible_model(&model, &snapshot, "p_safe"));

        // The second operand now follows an input instead of the self-hold state.
        model.combinational_equations[0].expression.value = "clk".into();
        assert!(!eligible_model(&model, &snapshot, "p_safe"));
    }

    #[test]
    fn packed_state_sampling_requires_a_matching_unsigned_input() {
        let manifest = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("tests/fixtures/pdr-packed-swap-inequality/project.q3a");
        let snapshot = q3aformal_source_manager::capture_project_source_snapshot(&manifest)
            .expect("capture packed swap fixture");
        let serialized = q3aformal_source_manager::lower_scalar_assignments_json(&manifest)
            .expect("lower packed swap fixture");
        let mut model = parse_tir_model_for_replay(&serialized).expect("parse packed swap model");
        assert!(eligible_model(&model, &snapshot, "p_safe"));

        let mut input = model
            .signals
            .iter()
            .find(|signal| signal.name == "q")
            .unwrap()
            .clone();
        input.name = "data_in".into();
        input.role = "input".into();
        model.signals.push(input);
        model.next_state_equations[0].expression.value = "data_in".into();
        assert!(eligible_model(&model, &snapshot, "p_safe"));
        model.signals.last_mut().unwrap().width += 1;
        assert!(!eligible_model(&model, &snapshot, "p_safe"));
    }

    #[test]
    fn packed_state_expression_rejects_multiplication_inside_bitwise_expression() {
        let manifest = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("tests/fixtures/pdr-packed-bitwise-equality/project.q3a");
        let snapshot = q3aformal_source_manager::capture_project_source_snapshot(&manifest)
            .expect("capture packed bitwise fixture");
        let serialized = q3aformal_source_manager::lower_scalar_assignments_json(&manifest)
            .expect("lower packed bitwise fixture");
        let mut model =
            parse_tir_model_for_replay(&serialized).expect("parse packed bitwise model");
        assert!(eligible_model(&model, &snapshot, "p_safe"));

        model.next_state_equations[0].expression.operands[0].value = "*".into();
        assert!(!eligible_model(&model, &snapshot, "p_safe"));
    }

    #[test]
    fn enabled_counter_gate_rejects_static_procedural_guard() {
        let manifest = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("tests/fixtures/pdr-procedural-counter-equality/project.q3a");
        let snapshot = q3aformal_source_manager::capture_project_source_snapshot(&manifest)
            .expect("capture enabled counter fixture");
        let serialized = q3aformal_source_manager::lower_scalar_assignments_json(&manifest)
            .expect("lower enabled counter fixture");
        let mut model =
            parse_tir_model_for_replay(&serialized).expect("parse enabled counter model");
        assert_eq!(model.next_state_equations[0].expression.value, "if");
        assert!(eligible_model(&model, &snapshot, "p_safe"));
        let guard = &mut model.next_state_equations[0].expression.operands[0];
        guard.kind = "literal".into();
        guard.value = "1'b1".into();
        guard.operands.clear();
        assert!(!eligible_model(&model, &snapshot, "p_safe"));
    }

    #[test]
    fn procedural_comparison_requires_matching_unsigned_operand_widths() {
        let manifest = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("tests/fixtures/pdr-modulo-counter-equality/project.q3a");
        let snapshot = q3aformal_source_manager::capture_project_source_snapshot(&manifest)
            .expect("capture modulo counter fixture");
        let serialized = q3aformal_source_manager::lower_scalar_assignments_json(&manifest)
            .expect("lower modulo counter fixture");
        let mut model =
            parse_tir_model_for_replay(&serialized).expect("parse modulo counter model");
        assert!(eligible_model(&model, &snapshot, "p_safe"));

        let guard = &mut model.next_state_equations[0].expression.operands[0];
        let comparison = &mut guard.operands[1].operands[1];
        assert_eq!(comparison.value, ">=");
        comparison.operands[1].width += 1;
        assert!(!eligible_model(&model, &snapshot, "p_safe"));
    }
}
