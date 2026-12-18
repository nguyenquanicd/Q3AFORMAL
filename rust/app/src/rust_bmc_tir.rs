use q3aformal_model::{
    TIRModule, TIRSequence, TypedExpression, parse_tir_model_for_replay, serialize_tir,
};
use q3aformal_sat::{SatStatus, SolveLimits};
use q3aformal_transition::{
    InductionConclusion, bounded_assertion_horizon, bounded_assumptions_boundary_incomplete,
    bounded_cover_horizon, check_bounded_environment, check_bounded_environment_with_query_cnf,
    check_direct_assertion, check_direct_assertion_with_query_cnf, check_direct_cover,
    check_direct_cover_with_query_cnf, check_direct_k_induction,
};
use std::ffi::OsString;
use std::fs;
use std::io::Write;
use std::path::Path;
use std::process::ExitCode;

const PRODUCT_BMC_MAX_TRANSITIONS: u64 = 64;
const PRODUCT_BMC_MAX_FRAME_BITS: u64 = 131_072;
const PRODUCT_BMC_LIMITS: SolveLimits = SolveLimits {
    decisions: 10_000,
    propagations: 1_000_000,
    restart_search: false,
};

/// Experimental Rust-only BMC diagnostic. This is not the product `prove` path.
pub fn run(arguments: &[OsString]) -> ExitCode {
    let Some(query) = parse_query_arguments(arguments) else {
        return error(
            "Q3A_RUST_BMC_ERROR usage: --rust-bmc-tir <model.tir.json> --property <name> --transitions <count> [--query-cnf-out <file>]\n",
            2,
        );
    };
    let source = match fs::read_to_string(Path::new(&arguments[0])) {
        Ok(source) => source,
        Err(_) => return error("Q3A_RUST_BMC_ERROR cannot read T-IR input\n", 1),
    };
    let model = match parse_tir_model_for_replay(&source) {
        Ok(model) => model,
        Err(message) => {
            return error(&format!("Q3A_RUST_BMC_INPUT_ERROR {message}\n"), 1);
        }
    };
    run_model(
        &model,
        query.property,
        query.transitions,
        query.query_cnf_out.as_deref(),
    )
}

/// Runs a project-to-T-IR-to-BMC slice without writing an intermediate T-IR file.
/// This remains a developer diagnostic, not the product `--bmc` path.
pub fn run_project(arguments: &[OsString]) -> ExitCode {
    let Some(query) = parse_query_arguments(arguments) else {
        return error(
            "Q3A_RUST_BMC_ERROR usage: --rust-bmc-project <project.q3a> --property <name> --transitions <count> [--query-cnf-out <file>]\n",
            2,
        );
    };
    let Some(project) = arguments[0].to_str() else {
        return error("Q3A_RUST_BMC_ERROR project path is not valid UTF-8\n", 2);
    };
    let Some(source) = q3aformal_source_manager::lower_scalar_assignments_json(Path::new(project))
    else {
        return error(
            "Q3A_RUST_BMC_UNSUPPORTED project is outside the Rust RTL-to-T-IR subset\n",
            1,
        );
    };
    let model = match parse_tir_model_for_replay(&source) {
        Ok(model) => model,
        Err(message) => {
            return error(&format!("Q3A_RUST_BMC_INPUT_ERROR {message}\n"), 1);
        }
    };
    run_model(
        &model,
        query.property,
        query.transitions,
        query.query_cnf_out.as_deref(),
    )
}

/// Runs the direct-assertion k-induction subset from project RTL as an
/// experimental Rust diagnostic. The shipped `prove` command remains on the
/// reference implementation until result and evidence parity is established.
pub fn run_induction_project(arguments: &[OsString]) -> ExitCode {
    if !matches!(arguments.len(), 5 | 7)
        || arguments[1] != "--property"
        || arguments[3] != "--k"
        || (arguments.len() == 7 && arguments[5] != "--query-prefix")
    {
        return error(
            "Q3A_RUST_INDUCTION_ERROR usage: --rust-induction-project <project.q3a> --property <name> --k <positive-depth> [--query-prefix <path-prefix>]\n",
            2,
        );
    }
    let Some(project) = arguments[0].to_str() else {
        return error(
            "Q3A_RUST_INDUCTION_ERROR project path is not valid UTF-8\n",
            2,
        );
    };
    let Some(depth) = parse_transition_count(&arguments[4]).filter(|depth| *depth > 0) else {
        return error(
            "Q3A_RUST_INDUCTION_ERROR depth must be a positive integer\n",
            2,
        );
    };
    let query_prefix = if arguments.len() == 7 {
        match arguments[6].to_str() {
            Some(prefix) if !prefix.is_empty() => Some(Path::new(prefix)),
            _ => return error("Q3A_RUST_INDUCTION_ERROR query prefix is invalid\n", 2),
        }
    } else {
        None
    };
    let property = match arguments[2].to_str() {
        Some(property) if !property.is_empty() => property,
        _ => return error("Q3A_RUST_INDUCTION_ERROR property name is invalid\n", 2),
    };
    let Some(tir) = q3aformal_source_manager::lower_scalar_assignments_json(Path::new(project))
    else {
        return error(
            "Q3A_RUST_INDUCTION_UNSUPPORTED project is outside the Rust RTL-to-T-IR subset\n",
            1,
        );
    };
    let model = match parse_tir_model_for_replay(&tir) {
        Ok(model) => model,
        Err(message) => {
            return error(&format!("Q3A_RUST_INDUCTION_INPUT_ERROR {message}\n"), 1);
        }
    };
    let Some(selected) = model.properties.iter().find(|item| item.name == property) else {
        return error("Q3A_RUST_INDUCTION_UNSUPPORTED unknown property\n", 1);
    };
    if selected.kind != "assert" {
        return error(
            "Q3A_RUST_INDUCTION_UNSUPPORTED k-induction accepts assertions only\n",
            1,
        );
    }
    let started = std::time::Instant::now();
    let result = match check_direct_k_induction(&model, property, depth, SolveLimits::default()) {
        Ok(result) => result,
        Err(message) => {
            return error(&format!("Q3A_RUST_INDUCTION_UNSUPPORTED {message}\n"), 1);
        }
    };
    if let Some(prefix) = query_prefix
        && let Err(message) = write_induction_query_cnf(prefix, &result)
    {
        return error(
            &format!("Q3A_RUST_INDUCTION_ERROR cannot save query CNF: {message}\n"),
            1,
        );
    }
    let mut output = format!(
        "Q3A_RUST_INDUCTION_DEPTH {depth}\nQ3A_RUST_INDUCTION_INITIAL {} drat_checked={} records={}\n",
        status_name(result.initial_feasibility.status),
        result.initial_feasibility.drat_checked,
        result.initial_feasibility.drat_records,
    );
    if let Some(base) = &result.base {
        output.push_str(&format!(
            "Q3A_RUST_INDUCTION_OBLIGATION base {} drat_checked={} records={}\n",
            status_name(base.status),
            base.drat_checked,
            base.drat_records,
        ));
        if let Some(frame) = base.counterexample_frame {
            output.push_str(&format!(
                "Q3A_RUST_INDUCTION_REPLAY base VALIDATED frame={frame}\n"
            ));
        }
    }
    if let Some(step) = &result.step {
        output.push_str(&format!(
            "Q3A_RUST_INDUCTION_OBLIGATION step {} drat_checked={} records={}\n",
            status_name(step.status),
            step.drat_checked,
            step.drat_records,
        ));
        if step.status == SatStatus::Satisfiable {
            if let Some(frame) = step.induction_step_countermodel_frame {
                output.push_str(&format!(
                    "Q3A_RUST_INDUCTION_REPLAY step VALIDATED frame={frame}\n"
                ));
            }
            output.push_str(
                "Q3A_RUST_INDUCTION_STEP_SCOPE SAT countermodel; not a reachable failure\n",
            );
        }
    }
    let conclusion = match result.conclusion {
        InductionConclusion::Proven => "PROVEN",
        InductionConclusion::Counterexample => "FAIL",
        InductionConclusion::NotKInductive => "NOT_K_INDUCTIVE",
        InductionConclusion::InconsistentModel => "INCONSISTENT_MODEL",
        InductionConclusion::Unknown => "UNKNOWN",
    };
    output.push_str(&format!(
        "Q3A_RUST_INDUCTION_STATUS {conclusion}\nQ3A_RUST_INDUCTION_TIME_MS {}\nQ3A_RUST_INDUCTION_NOTE experimental diagnostic; direct assertion subset only; no product bundle or RTL-to-query parity claim\n",
        started.elapsed().as_millis().min(u128::from(u64::MAX))
    ));
    write_stdout(&output);
    match result.conclusion {
        InductionConclusion::Unknown => ExitCode::from(3),
        InductionConclusion::NotKInductive | InductionConclusion::InconsistentModel => {
            ExitCode::from(1)
        }
        InductionConclusion::Proven | InductionConclusion::Counterexample => ExitCode::SUCCESS,
    }
}

fn write_induction_query_cnf(
    prefix: &Path,
    result: &q3aformal_transition::KInductionResult,
) -> Result<(), String> {
    let mut outputs = Vec::new();
    if let Some(base) = &result.base
        && let Some(query) = &base.query_cnf
    {
        outputs.push((".base.cnf", query.as_slice()));
    }
    if let Some(step) = &result.step
        && let Some(query) = &step.query_cnf
    {
        outputs.push((".step.cnf", query.as_slice()));
    }
    if outputs.is_empty() {
        return Ok(());
    }

    let prefix = prefix.as_os_str();
    let mut paths = Vec::with_capacity(outputs.len());
    for (suffix, _) in &outputs {
        let mut path = prefix.to_os_string();
        path.push(suffix);
        if Path::new(&path).exists() {
            return Err(format!(
                "output already exists: {}",
                Path::new(&path).display()
            ));
        }
        paths.push(Path::new(&path).to_path_buf());
    }

    let mut written = Vec::new();
    for ((_, contents), path) in outputs.into_iter().zip(paths) {
        match fs::OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&path)
        {
            Ok(mut output) => {
                written.push(path.clone());
                if let Err(error) = output.write_all(contents) {
                    for created in written {
                        let _ = fs::remove_file(created);
                    }
                    return Err(error.to_string());
                }
            }
            Err(error) => {
                for created in written {
                    let _ = fs::remove_file(created);
                }
                return Err(error.to_string());
            }
        }
    }
    Ok(())
}

fn status_name(status: SatStatus) -> &'static str {
    match status {
        SatStatus::Satisfiable => "SAT",
        SatStatus::Unsatisfiable => "UNSAT",
        SatStatus::Unknown => "UNKNOWN",
    }
}

/// Native product `--bmc` path for bounded direct assertions and covers. SAT
/// witnesses are routed only after independent transition replay. A direct
/// cover bundles are published for replay-validated hits and DRAT-checked
/// bounded misses.
pub fn try_run_legacy_bmc(arguments: &[OsString]) -> Option<ExitCode> {
    if arguments.len() < 5 || arguments[1] != "--property" || arguments[3] != "--frames" {
        return None;
    }
    let (bundle_directory, vcd, capture_all) = match &arguments[5..] {
        [] => (None, None, false),
        [flag, path] if flag == "--bundle-dir" => (Some(Path::new(path)), None, false),
        [flag, path] if flag == "--vcd" => (None, Some(Path::new(path)), false),
        [flag, path, capture] if flag == "--vcd" && capture == "--trace-all" => {
            (None, Some(Path::new(path)), true)
        }
        [capture, flag, path] if flag == "--vcd" && capture == "--trace-all" => {
            (None, Some(Path::new(path)), true)
        }
        _ => return None,
    };
    // Existing destinations need the reference path's overwrite/alias checks.
    let vcd_label = if let Some(path) = vcd {
        let label = path.to_str()?.to_owned();
        if label.is_empty() || label.chars().any(char::is_control) {
            return None;
        }
        match fs::symlink_metadata(path) {
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => {}
            _ => return None,
        }
        Some(format!(
            "\"{}\"",
            label.replace('\\', "\\\\").replace('"', "\\\"")
        ))
    } else {
        None
    };
    let project = Path::new(&arguments[0]);
    let property = arguments[2].to_str()?;
    if property.is_empty()
        || !property
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || b"_.$-".contains(&byte))
    {
        return None;
    }
    let transitions = parse_transition_count(&arguments[4])?;
    let source_model = q3aformal_source_manager::lower_bmc_project_model(project)?;
    let tir = serialize_tir(&source_model);
    let waveform_model = vcd.map(|_| source_model);
    let model = parse_tir_model_for_replay(&tir).ok()?;
    if !within_product_bmc_envelope(&model, transitions) {
        return None;
    }
    if (bundle_directory.is_some() || vcd.is_some())
        && model
            .signals
            .iter()
            .any(|signal| signal.role == "initial_predicate")
    {
        return None;
    }
    let selected = model
        .properties
        .iter()
        .find(|candidate| candidate.name == property)?;
    let is_implication = matches!(
        selected.implication.as_str(),
        "overlapped" | "nonoverlapped"
    );
    let is_fixed_sequence = selected.antecedent.terms.len() > 1
        || selected.antecedent.terms.first().is_some_and(|term| {
            term.delay_from_previous != 0 || term.repeat_min != 1 || term.repeat_max != 1
        });
    let is_cover = match selected.kind.as_str() {
        "assert" => false,
        "cover" => true,
        _ => return None,
    };
    // Assertion bundles with temporal or history obligations still use the
    // reference evidence format.
    if bundle_directory.is_some()
        && (!model.history_guards.is_empty()
            || (!is_cover && (is_implication || is_fixed_sequence)))
    {
        return None;
    }
    let horizon = if is_cover {
        bounded_cover_horizon(&model, selected).ok()?
    } else {
        bounded_assertion_horizon(&model, selected).ok()?
    };
    let boundary_limited =
        horizon != 0 || bounded_assumptions_boundary_incomplete(&model, transitions).ok()?;
    let bundle_snapshot = if bundle_directory.is_some() {
        let snapshot = q3aformal_source_manager::capture_project_source_snapshot(project)?;
        if snapshot.source_set_sha256 != model.input_hash
            || snapshot.profile_id != model.semantic_profile
            || snapshot.top_module != model.name
        {
            return None;
        }
        Some(snapshot)
    } else {
        None
    };
    let started = std::time::Instant::now();
    let check_environment = if bundle_directory.is_some() {
        check_bounded_environment_with_query_cnf
    } else {
        check_bounded_environment
    };
    let environment = check_environment(&model, transitions, PRODUCT_BMC_LIMITS).ok()?;
    match environment.status {
        SatStatus::Satisfiable => {}
        SatStatus::Unsatisfiable if environment.drat_checked => {
            let mut output = inconsistent_progress(property, transitions, boundary_limited);
            if let Some(output_directory) = bundle_directory {
                let path = crate::bundle_create::write_bmc_contradiction_bundle(
                    crate::bundle_create::ReplayedBmcBundleRequest {
                        output_directory,
                        snapshot: bundle_snapshot.as_ref()?,
                        serialized_model: &tir,
                        model: &model,
                        property_name: property,
                        vacuity: "NOT_APPLICABLE",
                        duration_ms: u64::try_from(started.elapsed().as_millis()).ok()?,
                        result: &environment,
                    },
                )
                .ok()?;
                output.push_str(&format!("Q3A_BUNDLE_CREATED {path:?}\n"));
            }
            write_stdout(&output);
            return Some(ExitCode::SUCCESS);
        }
        _ => return None,
    }
    drop(environment);
    let guarded = selected.history_guard_delay != 0;
    let vacuity = if is_cover || !(guarded || is_implication || is_fixed_sequence) {
        SatStatus::Satisfiable
    } else {
        let mut activation_model = model.clone();
        let activation_property = activation_model
            .properties
            .iter_mut()
            .find(|candidate| candidate.name == property)?;
        let obligated_sequence = if is_implication {
            activation_property.consequent.as_mut()?
        } else {
            &mut activation_property.antecedent
        };
        replace_first_predicate(obligated_sequence, constant_predicate(false))?;
        let activation =
            check_direct_assertion(&activation_model, property, transitions, PRODUCT_BMC_LIMITS)
                .ok()?;
        match activation.status {
            SatStatus::Satisfiable => SatStatus::Satisfiable,
            SatStatus::Unsatisfiable if activation.drat_checked => SatStatus::Unsatisfiable,
            _ => return None,
        }
    };
    let vacuity_label = if is_cover {
        "NOT_APPLICABLE"
    } else {
        match vacuity {
            SatStatus::Satisfiable => "NONVACUOUS",
            SatStatus::Unsatisfiable => "VACUOUS",
            SatStatus::Unknown => return None,
        }
    };

    let result = if is_cover {
        match bundle_directory {
            Some(_) => {
                check_direct_cover_with_query_cnf(&model, property, transitions, PRODUCT_BMC_LIMITS)
            }
            None => check_direct_cover(&model, property, transitions, PRODUCT_BMC_LIMITS),
        }
    } else {
        match bundle_directory {
            Some(_) => check_direct_assertion_with_query_cnf(
                &model,
                property,
                transitions,
                PRODUCT_BMC_LIMITS,
            ),
            None => check_direct_assertion(&model, property, transitions, PRODUCT_BMC_LIMITS),
        }
    }
    .ok()?;
    let status = if is_cover {
        match result.status {
            SatStatus::Satisfiable
                if result.cover_witness_frame.is_some()
                    && result.cover_witness_trace.len() == (transitions + 1) as usize =>
            {
                "COVERED"
            }
            SatStatus::Unsatisfiable if result.drat_checked => "UNKNOWN",
            _ => return None,
        }
    } else {
        match result.status {
            SatStatus::Unsatisfiable if result.drat_checked => "BOUNDED_PASS",
            SatStatus::Satisfiable
                if result.counterexample_frame.is_some()
                    && result.counterexample_trace.len() == (transitions + 1) as usize =>
            {
                "BOUNDED_FAIL"
            }
            _ => return None,
        }
    };
    let bundle_path = if let Some(directory) = bundle_directory {
        let duration_ms = started.elapsed().as_millis().min(u128::from(u64::MAX)) as u64;
        let snapshot = bundle_snapshot.as_ref()?;
        let write_bundle = if is_cover {
            crate::bundle_create::write_bmc_cover_bundle
        } else {
            crate::bundle_create::write_replayed_bmc_bundle
        };
        match write_bundle(crate::bundle_create::ReplayedBmcBundleRequest {
            output_directory: directory,
            snapshot,
            serialized_model: &tir,
            model: &model,
            property_name: property,
            vacuity: vacuity_label,
            duration_ms,
            result: &result,
        }) {
            Ok(path) => Some(path),
            Err(message) => {
                return Some(error(
                    &format!("Q3A_BMC_ERROR Rust bundle creation failed: {message}\n"),
                    1,
                ));
            }
        }
    } else {
        None
    };

    let mut output = format!(
        "Q3A_BMC_STATUS {status}\nQ3A_BMC_PROPERTY \"{property}\"\nQ3A_BMC_BOUND transitions={} frames={}\nQ3A_BMC_STATS variables={} clauses={} decisions={} propagations={} conflicts={} learned={} backjumps=0 nonchrono_backjumps=0\n",
        result.transitions,
        result.transitions + 1,
        result.variables,
        result.clauses,
        result.solve.decisions,
        result.solve.propagations,
        result.solve.conflicts,
        result.solve.learned_clauses,
    );
    if is_cover {
        let boundary_limited = if boundary_limited { "yes" } else { "no" };
        output.push_str(&format!(
            "Q3A_BMC_COVER_SCOPE BOUNDED boundary_limited={boundary_limited}\n"
        ));
        output.push_str(if status == "COVERED" {
            "Q3A_BMC_COVER_RESULT WITNESS_FOUND\n"
        } else {
            "Q3A_BMC_COVER_RESULT NOT_FOUND_WITHIN_BOUND\n"
        });
    } else {
        let boundary = if boundary_limited {
            "INCOMPLETE"
        } else {
            "COMPLETE"
        };
        output.push_str(&format!(
            "Q3A_BMC_VACUITY {vacuity_label}\nQ3A_BMC_BOUNDARY_OBLIGATIONS {boundary}\n"
        ));
    }
    if let Some(path) = bundle_path {
        output.push_str(&format!("Q3A_BUNDLE_CREATED {}\n", path.display()));
    }
    if let (Some(path), Some(label), Some(waveform_model)) =
        (vcd, vcd_label, waveform_model.as_ref())
    {
        let trace = if is_cover {
            &result.cover_witness_trace
        } else {
            &result.counterexample_trace
        };
        if trace.is_empty() {
            output.push_str("Q3A_BMC_WAVEFORM NOT_WRITTEN reason=no_validated_witness\n");
        } else {
            let waveform_property = waveform_model
                .properties
                .iter()
                .find(|item| item.name == property)?;
            let capture = q3aformal_waveform::select_capture_signals(
                waveform_model,
                waveform_property,
                capture_all,
                &[],
            )
            .ok()?;
            let mut encoded = Vec::new();
            q3aformal_waveform::write_bounded_vcd(
                &mut encoded,
                waveform_model,
                trace,
                &capture,
                None,
            )
            .ok()?;
            if let Err(message) = create_vcd(path, &encoded) {
                return Some(error(&format!("Q3A_BMC_ERROR {message}\n"), 1));
            }
            output.push_str(&format!(
                "Q3A_BMC_WAVEFORM WRITTEN\nQ3A_BMC_WAVEFORM_PATH {label}\n"
            ));
        }
    }
    if status == "COVERED" {
        let frame = result.cover_witness_frame?;
        output.push_str("Q3A_BMC_REPLAY VALIDATED\n");
        output.push_str(&format!("Q3A_BMC_COVER_WITNESS frame={frame}\n"));
        for (frame_index, values) in result.cover_witness_trace.iter().enumerate() {
            if values.len() != model.signals.len() {
                return None;
            }
            output.push_str(&format!("Q3A_BMC_TRACE_FRAME frame={frame_index}\n"));
            for (signal, value) in model.signals.iter().zip(values) {
                output.push_str(&format!(
                    "Q3A_BMC_TRACE_SIGNAL frame={frame_index} name={} width={} value=0x{value:x}\n",
                    signal.name, signal.width
                ));
            }
        }
    } else if status == "BOUNDED_FAIL" {
        let frame = result.counterexample_frame?;
        output.push_str("Q3A_BMC_REPLAY VALIDATED\n");
        output.push_str(&format!("Q3A_BMC_COUNTEREXAMPLE_CANDIDATE frame={frame}\n"));
        for (frame_index, values) in result.counterexample_trace.iter().enumerate() {
            if values.len() != model.signals.len() {
                return None;
            }
            output.push_str(&format!("Q3A_BMC_TRACE_FRAME frame={frame_index}\n"));
            for (signal, value) in model.signals.iter().zip(values) {
                output.push_str(&format!(
                    "Q3A_BMC_TRACE_SIGNAL frame={frame_index} name={} width={} value=0x{value:x}\n",
                    signal.name, signal.width
                ));
            }
        }
    }
    write_stdout(&output);
    Some(ExitCode::SUCCESS)
}

fn create_vcd(path: &Path, bytes: &[u8]) -> std::io::Result<()> {
    let mut file = fs::OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(path)?;
    if let Err(error) = file.write_all(bytes).and_then(|()| file.flush()) {
        drop(file);
        let _ = fs::remove_file(path);
        return Err(error);
    }
    Ok(())
}

pub(super) fn inconsistent_progress(
    property_name: &str,
    transitions: u64,
    boundary_limited: bool,
) -> String {
    let boundary = if boundary_limited {
        "INCOMPLETE"
    } else {
        "COMPLETE"
    };
    format!(
        "Q3A_BMC_STATUS INCONSISTENT_MODEL_OR_ASSUMPTIONS\nQ3A_BMC_PROPERTY \"{property_name}\"\nQ3A_BMC_BOUND transitions={transitions} frames={}\nQ3A_BMC_BOUNDARY_OBLIGATIONS {boundary}\n",
        transitions + 1,
    )
}

fn replace_first_predicate(sequence: &mut TIRSequence, predicate: TypedExpression) -> Option<()> {
    let term = sequence.terms.first_mut()?;
    term.predicate = predicate.clone();
    if let Some(transition) = sequence.automaton.transitions.first_mut() {
        transition.predicate = predicate;
    }
    Some(())
}

fn constant_predicate(value: bool) -> TypedExpression {
    TypedExpression {
        kind: "literal".to_owned(),
        value: if value { "1'b1" } else { "1'b0" }.to_owned(),
        width: 1,
        ..TypedExpression::default()
    }
}

fn within_product_bmc_envelope(model: &TIRModule, transitions: u64) -> bool {
    if transitions > PRODUCT_BMC_MAX_TRANSITIONS {
        return false;
    }
    let Some(total_signal_bits) = model
        .signals
        .iter()
        .try_fold(0_u64, |total, signal| total.checked_add(signal.width))
    else {
        return false;
    };
    transitions
        .checked_add(1)
        .and_then(|frames| frames.checked_mul(total_signal_bits))
        .is_some_and(|frame_bits| frame_bits <= PRODUCT_BMC_MAX_FRAME_BITS)
}

struct QueryArguments<'a> {
    property: &'a str,
    transitions: u64,
    query_cnf_out: Option<std::path::PathBuf>,
}

fn parse_query_arguments(arguments: &[OsString]) -> Option<QueryArguments<'_>> {
    if !matches!(arguments.len(), 5 | 7)
        || arguments[1] != "--property"
        || arguments[3] != "--transitions"
    {
        return None;
    }
    let property = arguments[2].to_str()?;
    let transitions = parse_transition_count(&arguments[4])?;
    let query_cnf_out = if arguments.len() == 7 && arguments[5] == "--query-cnf-out" {
        Some(std::path::PathBuf::from(&arguments[6]))
    } else if arguments.len() == 7 {
        return None;
    } else {
        None
    };
    Some(QueryArguments {
        property,
        transitions,
        query_cnf_out,
    })
}

fn parse_transition_count(argument: &OsString) -> Option<u64> {
    let transition_text = argument.to_str()?;
    if transition_text.is_empty()
        || !transition_text
            .bytes()
            .all(|character| character.is_ascii_digit())
    {
        return None;
    }
    transition_text.parse::<u64>().ok()
}

fn run_model(
    model: &TIRModule,
    property: &str,
    transitions: u64,
    query_cnf_out: Option<&Path>,
) -> ExitCode {
    let Some(selected) = model.properties.iter().find(|item| item.name == property) else {
        return error("Q3A_RUST_BMC_UNSUPPORTED unknown property\n", 1);
    };
    let is_cover = match selected.kind.as_str() {
        "assert" => false,
        "cover" => true,
        _ => return error("Q3A_RUST_BMC_UNSUPPORTED unsupported property kind\n", 1),
    };
    let check = match query_cnf_out {
        Some(_) if is_cover => check_direct_cover_with_query_cnf(
            model,
            property,
            transitions,
            q3aformal_sat::SolveLimits::default(),
        ),
        Some(_) => check_direct_assertion_with_query_cnf(
            model,
            property,
            transitions,
            q3aformal_sat::SolveLimits::default(),
        ),
        None if is_cover => check_direct_cover(
            model,
            property,
            transitions,
            q3aformal_sat::SolveLimits::default(),
        ),
        None => check_direct_assertion(
            model,
            property,
            transitions,
            q3aformal_sat::SolveLimits::default(),
        ),
    };
    let result = match check {
        Ok(result) => result,
        Err(message) => {
            return error(&format!("Q3A_RUST_BMC_UNSUPPORTED {message}\n"), 1);
        }
    };

    if let Some(path) = query_cnf_out {
        let Some(query_cnf) = result.query_cnf.as_deref() else {
            return error("Q3A_RUST_BMC_ERROR query capture was not produced\n", 1);
        };
        if fs::write(path, query_cnf).is_err() {
            return error("Q3A_RUST_BMC_ERROR cannot write query CNF\n", 1);
        }
    }

    let status = match (is_cover, result.status) {
        (false, SatStatus::Satisfiable) => "BOUNDED_FAIL_CNF_WITNESS_VALIDATED",
        (false, SatStatus::Unsatisfiable) if result.drat_checked => "BOUNDED_PASS_DRAT_CHECKED",
        (true, SatStatus::Satisfiable) => "COVERED_WITNESS_VALIDATED",
        (true, SatStatus::Unsatisfiable) if result.drat_checked => {
            "NOT_FOUND_WITHIN_BOUND_DRAT_CHECKED"
        }
        (_, SatStatus::Unsatisfiable) => "INTERNAL_ERROR_UNCHECKED_UNSAT",
        (_, SatStatus::Unknown) => "UNKNOWN",
    };
    let mut output = format!(
        "Q3A_RUST_BMC_STATUS {status}\nQ3A_RUST_BMC_SCOPE property={} transitions={} frames={}\nQ3A_RUST_BMC_STATS variables={} clauses={} decisions={} propagations={} conflicts={} learned={} drat_checked={} drat_records={}\nQ3A_RUST_BMC_NOTE experimental diagnostic only; DRAT checks the generated CNF, not RTL-to-CNF parity with the C++ product path\n",
        property,
        result.transitions,
        result.transitions + 1,
        result.variables,
        result.clauses,
        result.solve.decisions,
        result.solve.propagations,
        result.solve.conflicts,
        result.solve.learned_clauses,
        result.drat_checked,
        result.drat_records,
    );
    if is_cover {
        output.push_str(&format!(
            "Q3A_RUST_BMC_COVER_SCOPE bounded_transitions={}\nQ3A_RUST_BMC_COVER_RESULT {}\n",
            result.transitions,
            if result.cover_witness_frame.is_some() {
                "WITNESS_FOUND"
            } else if result.status == SatStatus::Unsatisfiable && result.drat_checked {
                "NOT_FOUND_WITHIN_BOUND"
            } else {
                "INCONCLUSIVE"
            }
        ));
    }
    if let Some(frame) = result.cover_witness_frame {
        output.push_str(&format!("Q3A_RUST_BMC_COVER_WITNESS frame={frame}\n"));
        for (frame_index, values) in result.cover_witness_trace.iter().enumerate() {
            output.push_str(&format!("Q3A_RUST_BMC_TRACE_FRAME frame={frame_index}"));
            for (signal, value) in model.signals.iter().zip(values) {
                output.push_str(&format!(" {}=0x{:x}", signal.name, value));
            }
            output.push('\n');
        }
    } else if let Some(frame) = result.counterexample_frame {
        output.push_str(&format!("Q3A_RUST_BMC_CEX frame={frame}"));
        for (signal, value) in &result.counterexample_signal_values {
            output.push_str(&format!(" {signal}={value}"));
        }
        output.push('\n');
        for (frame_index, values) in result.counterexample_trace.iter().enumerate() {
            output.push_str(&format!("Q3A_RUST_BMC_TRACE_FRAME frame={frame_index}"));
            for (signal, value) in model.signals.iter().zip(values) {
                output.push_str(&format!(" {}=0x{:x}", signal.name, value));
            }
            output.push('\n');
        }
    }
    write_stdout(&output);
    if result.status == SatStatus::Unknown {
        ExitCode::from(3)
    } else {
        ExitCode::SUCCESS
    }
}

fn error(message: &str, code: u8) -> ExitCode {
    #[cfg(windows)]
    let output = message.replace('\n', "\r\n");
    #[cfg(not(windows))]
    let output = message.to_owned();
    let _ = std::io::stderr().lock().write_all(output.as_bytes());
    ExitCode::from(code)
}

fn write_stdout(message: &str) {
    #[cfg(windows)]
    let output = message.replace('\n', "\r\n");
    #[cfg(not(windows))]
    let output = message.to_owned();
    let _ = std::io::stdout().lock().write_all(output.as_bytes());
}

#[cfg(test)]
mod tests {
    use super::{PRODUCT_BMC_LIMITS, try_run_legacy_bmc, within_product_bmc_envelope};
    use q3aformal_model::parse_tir_model_for_replay;
    use q3aformal_sat::SatStatus;
    use q3aformal_transition::check_bounded_environment;
    use std::ffi::OsString;
    use std::path::PathBuf;
    use std::process::ExitCode;

    #[test]
    fn flat_packed_member_reads_use_native_product_bmc() {
        let project = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../source-manager/fixtures/lower-flat-packed-struct/project.q3a");
        for property in ["p_payload", "p_flag"] {
            let arguments = [
                project.clone().into_os_string(),
                OsString::from("--property"),
                OsString::from(property),
                OsString::from("--frames"),
                OsString::from("3"),
            ];
            assert_eq!(try_run_legacy_bmc(&arguments), Some(ExitCode::SUCCESS));
        }
    }

    #[test]
    fn expanded_profile_multiply_uses_native_product_bmc_path() {
        let project = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../source-manager/fixtures/lower-vector-multiply/project.q3a");
        let arguments = [
            project.into_os_string(),
            OsString::from("--property"),
            OsString::from("p_matches_product"),
            OsString::from("--frames"),
            OsString::from("0"),
        ];
        let tir = q3aformal_source_manager::lower_scalar_assignments_json(
            PathBuf::from(env!("CARGO_MANIFEST_DIR"))
                .join("../source-manager/fixtures/lower-vector-multiply/project.q3a")
                .as_path(),
        )
        .expect("fixture should lower");
        let model = parse_tir_model_for_replay(&tir).expect("fixture T-IR should parse");
        assert!(within_product_bmc_envelope(&model, 0));
        assert_eq!(
            check_bounded_environment(&model, 0, PRODUCT_BMC_LIMITS)
                .unwrap()
                .status,
            SatStatus::Satisfiable,
            "expanded-profile environment must be feasible"
        );
        assert!(try_run_legacy_bmc(&arguments).is_some());
    }

    #[test]
    fn expanded_profile_fail_uses_native_path_only_with_replayed_witness() {
        let project = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../source-manager/fixtures/lower-vector-multiply/project.q3a");
        let arguments = [
            project.into_os_string(),
            OsString::from("--property"),
            OsString::from("p_is_zero"),
            OsString::from("--frames"),
            OsString::from("0"),
        ];
        assert!(try_run_legacy_bmc(&arguments).is_some());
    }

    #[test]
    fn direct_cover_hit_and_bounded_miss_use_the_native_product_path() {
        let project = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../source-manager/fixtures/direct-cover/project.q3a");
        for property in ["p_req", "p_never"] {
            let arguments = [
                project.clone().into_os_string(),
                OsString::from("--property"),
                OsString::from(property),
                OsString::from("--frames"),
                OsString::from("2"),
            ];
            assert!(
                try_run_legacy_bmc(&arguments).is_some(),
                "cover property {property} should be handled by the native bounded path"
            );
        }
    }

    #[test]
    fn direct_cover_witness_creates_and_revalidates_a_native_bundle() {
        let project = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../source-manager/fixtures/direct-cover/project.q3a");
        let run_id = format!(
            "cover-test-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .expect("test clock should be after Unix epoch")
                .as_nanos()
        );
        let bundle = std::env::temp_dir().join(run_id);
        let arguments = [
            project.clone().into_os_string(),
            OsString::from("--property"),
            OsString::from("p_req"),
            OsString::from("--frames"),
            OsString::from("2"),
            OsString::from("--bundle-dir"),
            bundle.clone().into_os_string(),
        ];
        assert!(try_run_legacy_bmc(&arguments).is_some());
        assert!(bundle.is_dir(), "native cover bundle should be published");
        let verified = q3aformal_bundle::verify_bmc_cover_bundle(&bundle)
            .expect("cover bundle should be in the Rust verification subset")
            .expect("native cover bundle should verify");
        assert_eq!(verified.result_status, "COVERED");
        assert!(verified.source_tir_recompiled);
        assert!(verified.query_cnf_regenerated);
        std::fs::remove_dir_all(&bundle).expect("temporary cover bundle should be removed");
    }

    #[test]
    fn direct_cover_miss_creates_and_revalidates_native_bundle() {
        let project = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../source-manager/fixtures/direct-cover/project.q3a");
        let bundle = std::env::temp_dir().join(format!(
            "cover-miss-test-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .expect("test clock should be after Unix epoch")
                .as_nanos()
        ));
        let arguments = [
            project.into_os_string(),
            OsString::from("--property"),
            OsString::from("p_never"),
            OsString::from("--frames"),
            OsString::from("2"),
            OsString::from("--bundle-dir"),
            bundle.clone().into_os_string(),
        ];
        assert_eq!(try_run_legacy_bmc(&arguments), Some(ExitCode::SUCCESS));
        assert!(bundle.join("manifest.json").is_file());
        let verified = q3aformal_bundle::verify_bmc_cover_miss_bundle(&bundle)
            .expect("native cover-miss bundle should be recognized")
            .expect("native cover-miss bundle should revalidate");
        assert_eq!(verified.result_status, "UNKNOWN");
        assert_eq!(verified.property, "p_never");
        assert!(verified.query_cnf_regenerated);
        assert!(verified.drat_records > 0);
        std::fs::remove_dir_all(&bundle).expect("temporary cover-miss bundle should be removed");
    }
}
