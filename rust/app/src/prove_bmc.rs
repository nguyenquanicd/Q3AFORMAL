use crate::bundle_create::{
    ReplayedBmcBundleRequest, write_bmc_contradiction_bundle, write_bmc_cover_bundle,
    write_indexed_bmc_witness_bundle, write_replayed_bmc_bundle,
};
use crate::memory_budget::{MemoryBudget, MemoryTelemetry};
use q3aformal_model::{
    TIRModule, TIRProperty, antecedent_history_guard, parse_tir_model_for_replay, serialize_tir,
};
use q3aformal_sat::{SatStatus, SolveLimits, sha256_reader};
use q3aformal_source_manager::{ProjectSourceSnapshot, SnapshotFile};
use q3aformal_transition::{
    BmcResult, bounded_assertion_horizon, bounded_assumptions_boundary_incomplete,
    bounded_cover_horizon, check_bounded_assertion_activation, check_bounded_environment,
    check_bounded_environment_with_query_cnf, check_direct_assertion,
    check_direct_assertion_with_query_cnf, check_direct_cover, check_direct_cover_with_query_cnf,
    encode_direct_assertion_query, supports_bmc_counterexample_replay, supports_bmc_cover_replay,
};
use std::ffi::OsString;
use std::fmt::Write as _;
use std::fs::File;
use std::path::Path;
use std::process::ExitCode;
use std::time::{Instant, SystemTime, UNIX_EPOCH};

const MAX_TRANSITIONS: u64 = 16;
const MAX_SOURCE_BYTES: usize = 256 * 1024;
const MAX_EXPRESSION_NODES: usize = 2048;
const ALLOCATION_HEADROOM: u64 = 32 * 1024 * 1024;
const LIMITS: SolveLimits = SolveLimits {
    decisions: 10_000,
    propagations: 1_000_000,
    restart_search: false,
};
const RESET_POLICY: &str = "Q3A-P0-R0.9.1: synchronous reset is modeled in each transition; RTL initial state is unconstrained; generated $past history-valid state is false in base/BMC frame zero and arbitrary in the induction step";

pub(super) fn try_run(arguments: &[OsString]) -> Option<ExitCode> {
    if arguments.len() < 8
        || arguments[0] != "prove"
        || arguments[2] != "--engine"
        || arguments[3] != "bmc"
        || arguments[4] != "--property"
        || arguments[6] != "--frames"
        || std::env::var_os("Q3A_MEMORY_LIMIT_MIB").is_some()
        || std::env::var_os("Q3A_MEMORY_RESERVE_MIB").is_some()
    {
        return None;
    }
    let requested_bundle = match &arguments[8..] {
        [] => None,
        [flag, path] if flag == "--bundle-dir" => {
            let path = Path::new(path.to_str()?);
            if path.file_name().is_none()
                || !matches!(path.symlink_metadata(), Err(error) if error.kind() == std::io::ErrorKind::NotFound)
            {
                return None;
            }
            Some(std::path::absolute(path).ok()?)
        }
        _ => return None,
    };
    let project = Path::new(arguments[1].to_str()?);
    let property_name = arguments[5].to_str()?;
    let count = arguments[7].to_str()?;
    if property_name.is_empty()
        || !property_name
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || b"_.$-".contains(&byte))
        || !count.bytes().all(|byte| byte.is_ascii_digit())
    {
        return None;
    }
    let transitions = count
        .parse::<u64>()
        .ok()
        .filter(|count| *count <= MAX_TRANSITIONS)?;
    let started = Instant::now();
    let budget = MemoryBudget::new().ok()?;
    budget.check(ALLOCATION_HEADROOM).ok()?;
    let snapshot = q3aformal_source_manager::capture_project_source_snapshot(project)?;
    if snapshot.manifest_version != 2
        || snapshot.sources.is_empty()
        || snapshot.manifest.contents.len() > MAX_SOURCE_BYTES
        || snapshot
            .sources
            .iter()
            .try_fold(MAX_SOURCE_BYTES, |remaining, file| {
                remaining.checked_sub(file.contents.len())
            })
            .is_none()
        || !snapshot.headers.is_empty()
        || !snapshot.filelists.is_empty()
        || !snapshot.parameters.is_empty()
        || !snapshot.macros.is_empty()
        || !snapshot.include_dirs.is_empty()
        || snapshot.external_source_root_count != 0
    {
        return None;
    }
    let tir = serialize_tir(&q3aformal_source_manager::lower_bmc_project_model(project)?);
    let model = parse_tir_model_for_replay(&tir).ok()?;
    let selected = eligible_property(&model, &snapshot, property_name)?;
    let cover = selected.kind == "cover";
    let horizon = if cover {
        bounded_cover_horizon(&model, selected)
    } else {
        bounded_assertion_horizon(&model, selected)
    }
    .ok()?;
    let boundary_limited =
        bounded_assumptions_boundary_incomplete(&model, transitions).ok()? || horizon != 0;
    let check_environment = if requested_bundle.is_some() {
        check_bounded_environment_with_query_cnf
    } else {
        check_bounded_environment
    };
    let feasibility = check_environment(&model, transitions, LIMITS).ok()?;
    let inconsistent = match feasibility.status {
        SatStatus::Satisfiable => false,
        SatStatus::Unsatisfiable if feasibility.drat_checked => true,
        _ => return None,
    };
    budget.check(ALLOCATION_HEADROOM).ok()?;
    let mut result = if inconsistent {
        feasibility
    } else {
        drop(feasibility);
        let solve = match (cover, requested_bundle.is_some()) {
            (true, true) => check_direct_cover_with_query_cnf,
            (true, false) => check_direct_cover,
            (false, true) => check_direct_assertion_with_query_cnf,
            (false, false) => check_direct_assertion,
        };
        solve(&model, property_name, transitions, LIMITS).ok()?
    };
    budget.check(0).ok()?;
    let status = match result.status {
        SatStatus::Unsatisfiable if inconsistent => Status::Inconsistent,
        SatStatus::Satisfiable
            if cover
                && result.cover_witness_frame.is_some()
                && result.cover_witness_trace.len() == transitions as usize + 1 =>
        {
            Status::Covered
        }
        SatStatus::Unsatisfiable if result.drat_checked && cover => Status::CoverMiss,
        SatStatus::Unsatisfiable if result.drat_checked => Status::AssertionPass,
        SatStatus::Satisfiable
            if !cover
                && result.counterexample_frame.is_some()
                && result.counterexample_trace.len() == transitions as usize + 1 =>
        {
            Status::AssertionFail
        }
        _ => return None,
    };
    let activation = if cover || inconsistent {
        "NOT_APPLICABLE"
    } else if selected.consequent.is_some()
        || horizon != 0
        || !antecedent_history_guard(selected).is_empty()
    {
        match check_bounded_assertion_activation(&model, property_name, transitions, LIMITS).ok()? {
            SatStatus::Satisfiable => "NONVACUOUS",
            SatStatus::Unsatisfiable => "VACUOUS",
            SatStatus::Unknown => return None,
        }
    } else {
        "NONVACUOUS"
    };
    if q3aformal_source_manager::capture_project_source_snapshot(project).as_ref()
        != Some(&snapshot)
    {
        return None;
    }
    let build_id = sha256_reader(File::open(std::env::current_exe().ok()?).ok()?).ok()?;
    let configuration = run_configuration(
        &snapshot,
        &model,
        selected,
        transitions,
        &budget.telemetry(),
        &build_id,
    );
    let bundle = if let Some(output_directory) = requested_bundle.as_deref() {
        let writer = match status {
            Status::Covered | Status::CoverMiss => write_bmc_cover_bundle,
            Status::AssertionPass => write_replayed_bmc_bundle,
            Status::AssertionFail => write_indexed_bmc_witness_bundle,
            Status::Inconsistent => write_bmc_contradiction_bundle,
        };
        Some(
            writer(ReplayedBmcBundleRequest {
                output_directory,
                snapshot: &snapshot,
                serialized_model: &tir,
                model: &model,
                property_name,
                vacuity: activation,
                duration_ms: u64::try_from(started.elapsed().as_millis()).ok()?,
                result: &result,
            })
            .ok()?,
        )
    } else if matches!(status, Status::AssertionFail) {
        result.query_cnf = Some(
            encode_direct_assertion_query(&model, property_name, transitions)
                .ok()?
                .to_dimacs()
                .into_bytes(),
        );
        let nonce = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .ok()?
            .as_nanos();
        let output_directory = std::env::current_dir()
            .ok()?
            .join("q3aformal-results")
            .join(format!("witness-{}-{nonce}-0", std::process::id()));
        output_directory.to_str()?;
        let elapsed_ms = u64::try_from(started.elapsed().as_millis()).ok()?;
        Some(
            write_indexed_bmc_witness_bundle(ReplayedBmcBundleRequest {
                output_directory: &output_directory,
                snapshot: &snapshot,
                serialized_model: &tir,
                model: &model,
                property_name,
                vacuity: "NONVACUOUS",
                duration_ms: elapsed_ms,
                result: &result,
            })
            .ok()?,
        )
    } else {
        None
    };
    let scope = if transitions == 0 {
        "INITIAL_SAMPLE"
    } else {
        "FINITE_PREFIX"
    };
    let boundary = if boundary_limited {
        "INCOMPLETE"
    } else {
        "COMPLETE"
    };
    let vacuity = if cover {
        String::new()
    } else if inconsistent {
        format!(
            ",\"vacuity\":{{\"status\":\"INCOMPLETE\",\"scope\":\"BOUNDED\",\"activation\":\"NOT_CHECKED\",\"feasibility\":\"UNSAT\",\"bound\":{transitions},\"boundary_obligations\":\"{boundary}\"}}"
        )
    } else if activation == "VACUOUS" {
        format!(
            ",\"vacuity\":{{\"status\":\"INCOMPLETE\",\"scope\":\"BOUNDED\",\"activation\":\"NOT_REACHED\",\"feasibility\":\"SAT\",\"bound\":{transitions},\"boundary_obligations\":\"{boundary}\"}}"
        )
    } else {
        format!(
            ",\"vacuity\":{{\"status\":\"NOT_DETECTED_WITHIN_SCOPE\",\"scope\":\"BOUNDED\",\"activation\":\"REACHED\",\"feasibility\":\"SAT\",\"bound\":{transitions},\"boundary_obligations\":\"{boundary}\"}}"
        )
    };
    let status_name = status.name();
    let exit = if matches!(status, Status::Covered | Status::AssertionFail) {
        0
    } else {
        1
    };
    let bundle_json = if let Some(path) = &bundle {
        format!(",\"bundle_dir\":{}", json_string(&path.to_string_lossy()))
    } else {
        String::new()
    };
    let elapsed = started.elapsed().as_millis();
    let environment = if inconsistent { "UNSAT" } else { "SAT" };
    let summary = format!(
        "{{\"schema_version\":1,\"exit_code\":{exit},\"status\":\"{status_name}\"{bundle_json},\"run_configuration\":{configuration},\"elapsed_ms\":{elapsed},\"properties\":[{{\"name\":\"{property_name}\",\"status\":\"{status_name}\",\"environment_feasibility\":{{\"status\":\"{environment}\",\"scope\":\"{scope}\",\"bound\":{transitions}}}{vacuity}}}]}}\n"
    );
    let progress = render_progress(
        &model,
        property_name,
        status,
        &result,
        bundle.as_deref(),
        boundary_limited,
        activation,
    );
    if write_cli(&mut std::io::stderr().lock(), &progress).is_err()
        || write_cli(&mut std::io::stdout().lock(), &summary).is_err()
    {
        return Some(ExitCode::from(3));
    }
    Some(ExitCode::from(exit))
}

fn eligible_property<'a>(
    model: &'a TIRModule,
    snapshot: &ProjectSourceSnapshot,
    name: &str,
) -> Option<&'a TIRProperty> {
    if model.semantic_profile != "Q3A-P0-R0.9.1"
        || model.semantic_profile != snapshot.profile_id
        || model.name != snapshot.top_module
        || model.input_hash != snapshot.source_set_sha256
        || model.signals.len() > 32
        || model
            .signals
            .iter()
            .try_fold(0_u64, |total, signal| total.checked_add(signal.width))?
            > 128
        || model.next_state_equations.len() + model.combinational_equations.len() > 64
        || model
            .signals
            .iter()
            .any(|signal| signal.role == "initial_predicate")
    {
        return None;
    }
    let selected = model
        .properties
        .iter()
        .find(|property| property.name == name)?;
    if selected.disable_iff.is_some() || selected.falling_edge {
        return None;
    }
    let replay_supported = match selected.kind.as_str() {
        "assert" => supports_bmc_counterexample_replay(model, name),
        "cover" => supports_bmc_cover_replay(model, name),
        _ => false,
    };
    let expressions = model
        .next_state_equations
        .iter()
        .chain(&model.combinational_equations)
        .map(|equation| &equation.expression)
        .chain(
            model
                .properties
                .iter()
                .filter(|item| item.name == name || item.kind == "assume")
                .flat_map(|item| {
                    item.antecedent
                        .terms
                        .iter()
                        .chain(item.consequent.iter().flat_map(|sequence| &sequence.terms))
                })
                .map(|term| &term.predicate),
        );
    let mut nodes: Vec<_> = expressions.collect();
    let mut count = 0;
    while let Some(node) = nodes.pop() {
        count += 1;
        if count > MAX_EXPRESSION_NODES {
            return None;
        }
        nodes.extend(&node.operands);
    }
    replay_supported.then_some(selected)
}

#[derive(Clone, Copy)]
enum Status {
    Covered,
    CoverMiss,
    AssertionPass,
    AssertionFail,
    Inconsistent,
}

impl Status {
    fn name(self) -> &'static str {
        match self {
            Self::Covered => "COVERED",
            Self::CoverMiss => "BOUNDED_COVER_MISS",
            Self::AssertionPass => "BOUNDED_PASS",
            Self::AssertionFail => "BOUNDED_FAIL",
            Self::Inconsistent => "INCONSISTENT_MODEL_OR_ASSUMPTIONS",
        }
    }
}

fn render_progress(
    model: &TIRModule,
    name: &str,
    status: Status,
    result: &BmcResult,
    bundle: Option<&Path>,
    boundary_limited: bool,
    activation: &str,
) -> String {
    if matches!(status, Status::Inconsistent) {
        let mut progress = format!(
            "Q3A_PROVE_STAGE ELABORATION\n{}",
            crate::rust_bmc_tir::inconsistent_progress(name, result.transitions, boundary_limited,)
        );
        if let Some(path) = bundle {
            writeln!(
                progress,
                "Q3A_BUNDLE_CREATED {}",
                json_string(&path.to_string_lossy())
            )
            .unwrap();
        }
        return progress;
    }
    let label = if matches!(status, Status::CoverMiss) {
        "UNKNOWN"
    } else {
        status.name()
    };
    let solve = &result.solve;
    let mut progress = format!(
        "Q3A_PROVE_STAGE ELABORATION\nQ3A_BMC_STATUS {label}\nQ3A_BMC_PROPERTY \"{name}\"\nQ3A_BMC_BOUND transitions={} frames={}\nQ3A_BMC_STATS variables={} clauses={} decisions={} propagations={} conflicts={} learned={} backjumps={} nonchrono_backjumps={}\n",
        result.transitions,
        result.transitions + 1,
        result.variables,
        result.clauses,
        solve.decisions,
        solve.propagations,
        solve.conflicts,
        solve.learned_clauses,
        solve.backjumps,
        solve.nonchronological_backjumps
    );
    let witness = match status {
        Status::AssertionPass | Status::AssertionFail => {
            let boundary = if boundary_limited {
                "INCOMPLETE"
            } else {
                "COMPLETE"
            };
            writeln!(
                progress,
                "Q3A_BMC_VACUITY {activation}\nQ3A_BMC_BOUNDARY_OBLIGATIONS {boundary}"
            )
            .unwrap();
            result.counterexample_frame.map(|frame| {
                (
                    "Q3A_BMC_COUNTEREXAMPLE_CANDIDATE",
                    frame,
                    &result.counterexample_trace,
                )
            })
        }
        Status::Covered | Status::CoverMiss => {
            let boundary_limited = if boundary_limited { "yes" } else { "no" };
            writeln!(
                progress,
                "Q3A_BMC_COVER_SCOPE BOUNDED boundary_limited={boundary_limited}"
            )
            .unwrap();
            if matches!(status, Status::Covered) {
                progress.push_str("Q3A_BMC_COVER_RESULT WITNESS_FOUND\n");
            } else {
                progress.push_str("Q3A_BMC_COVER_RESULT NOT_FOUND_WITHIN_BOUND\n");
            }
            result
                .cover_witness_frame
                .map(|frame| ("Q3A_BMC_COVER_WITNESS", frame, &result.cover_witness_trace))
        }
        Status::Inconsistent => None,
    };
    if let Some((marker, frame, trace)) = witness {
        writeln!(progress, "Q3A_BMC_REPLAY VALIDATED\n{marker} frame={frame}").unwrap();
        for (sample, values) in trace.iter().enumerate() {
            writeln!(progress, "Q3A_BMC_TRACE_FRAME frame={sample}").unwrap();
            for (signal, value) in model.signals.iter().zip(values) {
                writeln!(
                    progress,
                    "Q3A_BMC_TRACE_SIGNAL frame={sample} name={} width={} value=0x{value:x}",
                    signal.name, signal.width
                )
                .unwrap();
            }
        }
    }
    if let Some(bundle) = bundle {
        writeln!(
            progress,
            "Q3A_BUNDLE_CREATED {}",
            json_string(&bundle.to_string_lossy())
        )
        .unwrap();
    }
    progress
}

fn run_configuration(
    snapshot: &ProjectSourceSnapshot,
    model: &TIRModule,
    selected: &TIRProperty,
    transitions: u64,
    memory: &MemoryTelemetry,
    build_id: &str,
) -> String {
    let files = |files: &[SnapshotFile]| {
        files
            .iter()
            .map(|file| {
                format!(
                    "{{\"path\":{},\"sha256\":\"{}\"}}",
                    json_string(&file.relative_path),
                    file.sha256
                )
            })
            .collect::<Vec<_>>()
            .join(",")
    };
    let goal = if selected.kind == "cover" {
        "cover"
    } else {
        "safety"
    };
    let assumptions = model
        .properties
        .iter()
        .filter(|item| item.kind == "assume")
        .map(|item| json_string(&item.name))
        .collect::<Vec<_>>()
        .join(",");
    format!(
        concat!(
            "{{\"engine\":\"bmc\",\"build_id\":\"{}\",\"source_set_sha256\":\"{}\",",
            "\"project_manifest_sha256\":\"{}\",\"manifest_version\":{},\"top_module\":{},",
            "\"semantic_profile\":{},\"property\":{},\"property_kind\":{},\"goal\":\"{}\",",
            "\"clock\":{},\"reset_initial_policy\":{},\"workers\":1,\"transition_count\":{},",
            "\"search_private_limit_bytes\":{},\"search_configured_private_limit_bytes\":{},",
            "\"search_host_private_limit_bytes\":{},\"search_private_baseline_bytes\":{},",
            "\"search_available_at_start_bytes\":{},\"search_available_memory_source\":{},",
            "\"search_physical_reserve_bytes\":{},\"process_peak_resident_memory_bytes\":{},",
            "\"process_peak_resident_memory_measured\":{},",
            "\"search_private_limit_policy\":\"min(configured, baseline + available_at_start / 2)\",",
            "\"search_physical_reserve_policy\":\"min(512 MiB, available_at_start / 4)\",",
            "\"timeout_ms\":0,\"parameters\":{{}},\"macros\":{{}},\"include_dirs\":[],",
            "\"sources\":[{}],\"headers\":[],\"assumptions\":[{}]}}"
        ),
        build_id,
        snapshot.source_set_sha256,
        snapshot.manifest.sha256,
        snapshot.manifest_version,
        json_string(&snapshot.top_module),
        json_string(&snapshot.profile_id),
        json_string(&selected.name),
        json_string(&selected.kind),
        goal,
        json_string(&selected.clock),
        json_string(RESET_POLICY),
        transitions,
        memory.private_limit,
        memory.configured_limit,
        memory.host_limit,
        memory.baseline,
        memory.available_at_start,
        json_string(memory.available_source),
        memory.reserve,
        memory.peak_resident.unwrap_or(0),
        memory.peak_resident.is_some(),
        files(&snapshot.sources),
        assumptions,
    )
}

pub(super) fn json_string(value: &str) -> String {
    let mut output = String::from("\"");
    for character in value.chars() {
        match character {
            '"' => output.push_str("\\\""),
            '\\' => output.push_str("\\\\"),
            '\n' => output.push_str("\\n"),
            '\r' => output.push_str("\\r"),
            '\t' => output.push_str("\\t"),
            character if character <= '\u{1f}' => {
                write!(output, "\\u{:04x}", character as u32).unwrap()
            }
            character => output.push(character),
        }
    }
    output.push('"');
    output
}

fn write_cli(output: &mut impl std::io::Write, message: &str) -> std::io::Result<()> {
    #[cfg(windows)]
    let message = message.replace('\n', "\r\n");
    output.write_all(message.as_bytes())
}
