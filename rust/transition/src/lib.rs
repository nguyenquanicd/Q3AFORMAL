#![forbid(unsafe_code)]

//! First Rust-native bounded model-checking slice.
//!
//! This crate accepts a bounded unsigned packed T-IR slice with one clock and
//! direct single-cycle assertions. Unsupported models fail closed.

use q3aformal_four_state::PackedValue;
use q3aformal_model::{
    TIRModule, TIRProperty, TIRSequence, TypedExpression, bounded_induction_property_horizon,
    bounded_scalar_sequence_horizon, sequence_paths,
};
use q3aformal_sat::{
    Cnf, CnfBuildError, CnfBuilder, DratLimits, Literal, SatStatus, SolveLimits, SolveResult,
    solve_cnf_with_drat, verify_drat_cnf,
};
use std::collections::{BTreeMap, HashMap, HashSet};
use std::error::Error;
use std::fmt;
use std::io::{self, Write};

mod pdr;
mod replay;
mod transition_export;

pub use transition_export::export_transition_cnf;

pub use pdr::{
    PdrCertificateEvidence, PdrCertificationConclusion, PdrCertificationResult, PdrConclusion,
    PdrInvariant, PdrSearchResult, ProductPdrObligationCnf, certify_direct_pdr_invariant,
    certify_direct_pdr_invariant_with_evidence, product_initial_feasibility_cnf,
    regenerate_product_pdr_obligations, search_direct_pdr_candidate,
    search_direct_pdr_cover_candidate,
};

/// Revalidate a decoded bounded counterexample independently of the CNF
/// encoder. This is also used by the bundle reader for saved BMC witnesses.
pub fn validate_bmc_counterexample(
    module: &TIRModule,
    property_name: &str,
    trace: &[Vec<u64>],
    candidate_frame: u64,
) -> Result<(), String> {
    replay::validate_counterexample(module, property_name, trace, candidate_frame)
}

/// Whether the independent replay evaluator can check the selected property
/// and all state equations without relying on a SAT result.
pub fn supports_bmc_counterexample_replay(module: &TIRModule, property_name: &str) -> bool {
    replay::supports_counterexample_replay(module, property_name)
}

/// Revalidate a decoded bounded cover witness independently of the CNF
/// encoder, including its first matching sample and transition equations.
pub fn validate_bmc_cover_witness(
    module: &TIRModule,
    property_name: &str,
    trace: &[Vec<u64>],
    candidate_frame: u64,
) -> Result<(), String> {
    replay::validate_cover_witness(module, property_name, trace, candidate_frame)
}

/// Whether the independent replay evaluator can validate a bounded cover
/// witness for the selected property and all state equations.
pub fn supports_bmc_cover_replay(module: &TIRModule, property_name: &str) -> bool {
    replay::supports_cover_witness_replay(module, property_name)
}

/// Replay one saved induction obligation and return its failed assertion start.
/// A step witness uses arbitrary initial states, while a base witness starts
/// from the initialized model.
pub fn validate_induction_witness(
    module: &TIRModule,
    property_name: &str,
    trace: &[Vec<u64>],
    depth: u64,
    step: bool,
) -> Result<u64, String> {
    if step {
        replay::validate_induction_step(module, property_name, trace, depth)?;
        Ok(depth)
    } else {
        replay::validate_induction_base(module, property_name, trace, depth)
    }
}

const MAX_TRANSITIONS: u64 = 10_000;
const MAX_FRAME_BITS: u64 = 4_000_000;
const MAX_SEQUENCE_PREDICATE_EVALUATIONS: u64 = 1_000_000;
const MAX_SEQUENCE_ENDPOINTS: usize = 4096;
const MAX_PROOF_BYTES: usize = 64 * 1024 * 1024;
const SUPPORTED_SEMANTIC_PROFILES: [&str; 2] = ["Q3A-P0-R0.9.1", "Q3A-P0-R0.10"];

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct BmcError(String);

impl BmcError {
    fn new(message: impl Into<String>) -> Self {
        Self(message.into())
    }
}

impl fmt::Display for BmcError {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(&self.0)
    }
}

impl Error for BmcError {}

impl From<CnfBuildError> for BmcError {
    fn from(error: CnfBuildError) -> Self {
        Self::new(error.to_string())
    }
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct BmcResult {
    pub status: SatStatus,
    pub transitions: u64,
    pub variables: u32,
    pub clauses: usize,
    pub solve: SolveResult,
    pub drat_records: u64,
    pub drat_checked: bool,
    /// Complete DRAT body, retained only for an evidence-producing query.
    pub drat_proof: Option<Vec<u8>>,
    pub counterexample_frame: Option<u64>,
    pub counterexample_signals: Vec<(String, bool)>,
    pub counterexample_signal_values: Vec<(String, u64)>,
    /// Full decoded trace, in T-IR signal order, accepted after independent replay.
    pub counterexample_trace: Vec<Vec<u64>>,
    /// Final sample and trace of an independently replayed unconstrained k-step
    /// countermodel. This is not a reachable BMC counterexample.
    pub induction_step_countermodel_frame: Option<u64>,
    pub induction_step_countermodel_trace: Vec<Vec<u64>>,
    /// First frame satisfying a bounded cover goal, accepted after independent replay.
    pub cover_witness_frame: Option<u64>,
    /// Full decoded trace for a bounded cover witness, in T-IR signal order.
    pub cover_witness_trace: Vec<Vec<u64>>,
    /// Exact DIMACS bytes for the pre-solve query, captured only when requested.
    pub query_cnf: Option<Vec<u8>>,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum InductionConclusion {
    Proven,
    Counterexample,
    NotKInductive,
    InconsistentModel,
    Unknown,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct KInductionResult {
    pub depth: u64,
    pub conclusion: InductionConclusion,
    pub initial_feasibility: BmcResult,
    pub base: Option<BmcResult>,
    pub step: Option<BmcResult>,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
enum BoolValue {
    Constant(bool),
    Literal(Literal),
}

#[derive(Clone, Debug, Default)]
struct ProductConstantCache {
    true_literal: Option<Literal>,
    false_literal: Option<Literal>,
}

impl ProductConstantCache {
    fn literal(&mut self, builder: &mut CnfBuilder, value: bool) -> Result<Literal, BmcError> {
        let cached = if value {
            &mut self.true_literal
        } else {
            &mut self.false_literal
        };
        if let Some(literal) = *cached {
            return Ok(literal);
        }
        let literal = builder.new_variable()?;
        add_unit(builder, BoolValue::Literal(literal), value)?;
        *cached = Some(literal);
        Ok(literal)
    }
}

impl BoolValue {
    fn invert(self) -> Self {
        match self {
            Self::Constant(value) => Self::Constant(!value),
            Self::Literal(literal) => Self::Literal(-literal),
        }
    }
}

#[derive(Clone, Copy, Debug)]
struct SignalLayout {
    offset: usize,
    width: usize,
}

#[derive(Clone, Copy)]
enum QueryMode {
    Bounded { cover_goal: bool },
    BoundedEnvironment,
    InductionBase { depth: u64 },
    InductionStep { depth: u64 },
    InitialFeasibility,
}

impl QueryMode {
    fn is_induction_step(self) -> bool {
        matches!(self, Self::InductionStep { .. })
    }

    fn cover_goal(self) -> bool {
        matches!(self, Self::Bounded { cover_goal: true })
    }

    fn allows_startup_predicates(self) -> bool {
        matches!(self, Self::Bounded { .. } | Self::BoundedEnvironment)
    }

    fn requires_complete_assumption_attempts(self) -> bool {
        matches!(
            self,
            Self::InductionBase { .. } | Self::InductionStep { .. }
        )
    }
}

/// Check initial values, transitions, and input assumptions over the entire
/// bounded prefix without enabling a selected property's goal clause.
pub fn check_bounded_environment(
    module: &TIRModule,
    transitions: u64,
    limits: SolveLimits,
) -> Result<BmcResult, BmcError> {
    check_bounded_environment_internal(module, transitions, limits, false)
}

/// Retain the exact bounded environment query and its checked contradiction proof.
pub fn check_bounded_environment_with_query_cnf(
    module: &TIRModule,
    transitions: u64,
    limits: SolveLimits,
) -> Result<BmcResult, BmcError> {
    check_bounded_environment_internal(module, transitions, limits, true)
}

fn check_bounded_environment_internal(
    module: &TIRModule,
    transitions: u64,
    limits: SolveLimits,
    retain_query: bool,
) -> Result<BmcResult, BmcError> {
    let EncodedQuery {
        cnf,
        frames,
        signal_layouts,
        ..
    } = encode_direct_goal(module, None, transitions, QueryMode::BoundedEnvironment)?;
    let query_cnf = retain_query.then(|| cnf.to_dimacs().into_bytes());
    let mut result = solve_query(cnf, transitions, limits, retain_query)?;
    if result.status == SatStatus::Satisfiable {
        let trace = decode_trace(module, &frames, &signal_layouts, &result.solve.assignment);
        replay::validate_bounded_environment(module, &trace).map_err(BmcError::new)?;
    }
    result.query_cnf = query_cnf;
    Ok(result)
}

/// Checks a direct one-term assertion on every sampled frame from frame zero
/// through `transitions`. SAT means a bounded counterexample exists.
pub fn check_direct_assertion(
    module: &TIRModule,
    property_name: &str,
    transitions: u64,
    limits: SolveLimits,
) -> Result<BmcResult, BmcError> {
    check_direct_goal_internal(
        module,
        property_name,
        transitions,
        limits,
        QueryMode::Bounded { cover_goal: false },
        false,
    )
}

/// Determine whether a bounded assertion has any active obligation.
pub fn check_bounded_assertion_activation(
    module: &TIRModule,
    property_name: &str,
    transitions: u64,
    limits: SolveLimits,
) -> Result<SatStatus, BmcError> {
    let mut activation = module.clone();
    let property = activation
        .properties
        .iter_mut()
        .find(|property| property.name == property_name && property.kind == "assert")
        .ok_or_else(|| BmcError::new("bounded activation requires a named assertion"))?;
    let sequence = property
        .consequent
        .as_mut()
        .unwrap_or(&mut property.antecedent);
    let term = sequence
        .terms
        .first_mut()
        .ok_or_else(|| BmcError::new("bounded activation requires a predicate"))?;
    let false_predicate = TypedExpression {
        kind: "literal".to_owned(),
        value: "1'b0".to_owned(),
        width: 1,
        ..TypedExpression::default()
    };
    // Keep sampled references visible to the guard validator when forcing failure.
    let predicate = if property.history_guard_delay == 0 {
        false_predicate
    } else {
        TypedExpression {
            kind: "binary".to_owned(),
            value: "&&".to_owned(),
            width: 1,
            operands: vec![std::mem::take(&mut term.predicate), false_predicate],
            ..TypedExpression::default()
        }
    };
    term.predicate = predicate.clone();
    if let Some(transition) = sequence.automaton.transitions.first_mut() {
        transition.predicate = predicate;
    }
    let result = check_direct_assertion(&activation, property_name, transitions, limits)?;
    if result.status == SatStatus::Unsatisfiable && !result.drat_checked {
        return Err(BmcError::new(
            "bounded activation UNSAT was not independently checked",
        ));
    }
    Ok(result.status)
}

/// Checks a direct assertion and retains its exact pre-solve DIMACS query.
/// For a checked UNSAT result, it also retains the already-validated DRAT body
/// for evidence publication. The normal path avoids both retained copies.
pub fn check_direct_assertion_with_query_cnf(
    module: &TIRModule,
    property_name: &str,
    transitions: u64,
    limits: SolveLimits,
) -> Result<BmcResult, BmcError> {
    check_direct_goal_internal(
        module,
        property_name,
        transitions,
        limits,
        QueryMode::Bounded { cover_goal: false },
        true,
    )
}

/// Searches for a scalar, linear sequence, or linear implication cover witness.
/// A match must end by `transitions`. UNSAT means no match within this bound.
pub fn check_direct_cover(
    module: &TIRModule,
    property_name: &str,
    transitions: u64,
    limits: SolveLimits,
) -> Result<BmcResult, BmcError> {
    check_direct_goal_internal(
        module,
        property_name,
        transitions,
        limits,
        QueryMode::Bounded { cover_goal: true },
        false,
    )
}

/// Cover query variant that retains its exact pre-solve DIMACS query.
pub fn check_direct_cover_with_query_cnf(
    module: &TIRModule,
    property_name: &str,
    transitions: u64,
    limits: SolveLimits,
) -> Result<BmcResult, BmcError> {
    check_direct_goal_internal(
        module,
        property_name,
        transitions,
        limits,
        QueryMode::Bounded { cover_goal: true },
        true,
    )
}

/// Performs a bounded base check and a k-induction step for the finite
/// linear assertion subset. `Proven` is returned only when both UNSAT
/// obligations carry independently accepted DRAT proofs. A SAT induction
/// step is reported as `NotKInductive`; it is not a reachable counterexample.
pub fn check_direct_k_induction(
    module: &TIRModule,
    property_name: &str,
    depth: u64,
    limits: SolveLimits,
) -> Result<KInductionResult, BmcError> {
    let property = module
        .properties
        .iter()
        .find(|property| property.name == property_name)
        .ok_or_else(|| BmcError::new("induction target is missing"))?;
    let bound = induction_step_bound(module, property, depth)?;
    let feasibility_bound = complete_assumptions_bound(module, bound)?;
    let initial_feasibility = check_direct_goal_internal(
        module,
        property_name,
        feasibility_bound,
        limits,
        QueryMode::InitialFeasibility,
        true,
    )?;
    match initial_feasibility.status {
        SatStatus::Satisfiable => {}
        SatStatus::Unknown => {
            return Ok(KInductionResult {
                depth,
                conclusion: InductionConclusion::Unknown,
                initial_feasibility,
                base: None,
                step: None,
            });
        }
        SatStatus::Unsatisfiable if initial_feasibility.drat_checked => {
            return Ok(KInductionResult {
                depth,
                conclusion: InductionConclusion::InconsistentModel,
                initial_feasibility,
                base: None,
                step: None,
            });
        }
        SatStatus::Unsatisfiable => {
            return Err(BmcError::new(
                "initial feasibility is UNSAT without an accepted DRAT proof",
            ));
        }
    }

    let base = check_direct_goal_internal(
        module,
        property_name,
        bound - 1,
        limits,
        QueryMode::InductionBase { depth },
        true,
    )?;
    let step = check_direct_goal_internal(
        module,
        property_name,
        bound,
        limits,
        QueryMode::InductionStep { depth },
        true,
    )?;
    for (label, obligation) in [("base", &base), ("step", &step)] {
        if obligation.status == SatStatus::Unsatisfiable && !obligation.drat_checked {
            return Err(BmcError::new(format!(
                "induction {label} is UNSAT without an accepted DRAT proof"
            )));
        }
    }
    let conclusion = match (base.status, step.status) {
        (SatStatus::Satisfiable, _) => InductionConclusion::Counterexample,
        (SatStatus::Unsatisfiable, SatStatus::Unsatisfiable) => InductionConclusion::Proven,
        (SatStatus::Unsatisfiable, SatStatus::Satisfiable) => InductionConclusion::NotKInductive,
        _ => InductionConclusion::Unknown,
    };

    Ok(KInductionResult {
        depth,
        conclusion,
        initial_feasibility,
        base: Some(base),
        step: Some(step),
    })
}

/// Determine the initialized induction feasibility bound for the selected
/// assertion. It includes at least one complete attempt of every assumption.
pub fn induction_feasibility_bound(
    module: &TIRModule,
    property: &TIRProperty,
    depth: u64,
) -> Result<u64, BmcError> {
    complete_assumptions_bound(module, induction_step_bound(module, property, depth)?)
}

fn induction_step_bound(
    module: &TIRModule,
    property: &TIRProperty,
    depth: u64,
) -> Result<u64, BmcError> {
    if depth == 0 || depth > MAX_TRANSITIONS {
        return Err(BmcError::new(format!(
            "induction depth must be between 1 and {MAX_TRANSITIONS}"
        )));
    }
    let horizon = induction_assertion_horizon(module, property)?;
    depth
        .checked_add(horizon)
        .filter(|&value| value <= MAX_TRANSITIONS)
        .ok_or_else(|| BmcError::new("induction depth and assertion horizon exceed the Rust limit"))
}

fn complete_assumptions_bound(module: &TIRModule, bound: u64) -> Result<u64, BmcError> {
    module
        .properties
        .iter()
        .filter(|item| item.kind == "assume")
        .try_fold(bound, |maximum, property| {
            let window = bounded_assumption_window(module, property)?;
            Ok(maximum.max(window.horizon as u64))
        })
}

struct EncodedQuery<'a> {
    cnf: Cnf,
    frames: Vec<Vec<BoolValue>>,
    signal_layouts: HashMap<&'a str, SignalLayout>,
    property: Option<&'a TIRProperty>,
    sequence_goal: Option<BoundedSequenceGoal>,
}

/// Return the exact Rust bounded assertion query without solving it.
pub fn encode_direct_assertion_query(
    module: &TIRModule,
    property_name: &str,
    transitions: u64,
) -> Result<Cnf, BmcError> {
    Ok(encode_direct_goal(
        module,
        Some(property_name),
        transitions,
        QueryMode::Bounded { cover_goal: false },
    )?
    .cnf)
}

/// Return the exact Rust bounded cover query without solving it.
pub fn encode_bounded_cover_query(
    module: &TIRModule,
    property_name: &str,
    transitions: u64,
) -> Result<Cnf, BmcError> {
    Ok(encode_direct_goal(
        module,
        Some(property_name),
        transitions,
        QueryMode::Bounded { cover_goal: true },
    )?
    .cnf)
}

fn encode_direct_goal<'a>(
    module: &'a TIRModule,
    property_name: Option<&str>,
    transitions: u64,
    mode: QueryMode,
) -> Result<EncodedQuery<'a>, BmcError> {
    validate_model(module, transitions, true, mode.allows_startup_predicates())?;
    let property = property_name
        .map(|name| {
            module
                .properties
                .iter()
                .find(|property| property.name == name)
                .ok_or_else(|| BmcError::new(format!("unknown property '{name}'")))
        })
        .transpose()?;
    let (history_guard, sequence_goal) = if let Some(property) = property {
        if !mode.cover_goal() {
            let guard = bounded_history_guard(module, property)?;
            let sequence_window = bounded_sequence_window(module, property)?;
            if sequence_window.is_none() {
                validate_direct_property_kind(module, property, "assert")?;
            }
            (guard, sequence_window.map(BoundedSequenceGoal::Assertion))
        } else {
            (
                bounded_history_guard(module, property)?,
                bounded_cover_sequence(module, property)?,
            )
        }
    } else {
        (None, None)
    };

    let frame_count = usize::try_from(
        transitions
            .checked_add(1)
            .ok_or_else(|| BmcError::new("frame count overflows"))?,
    )
    .map_err(|_| BmcError::new("frame count exceeds platform limits"))?;
    let total_bits = module
        .signals
        .iter()
        .try_fold(0_usize, |bits, signal| {
            bits.checked_add(signal.width as usize)
        })
        .ok_or_else(|| BmcError::new("signal bit count exceeds platform limits"))?;
    let mut signal_layouts = HashMap::with_capacity(module.signals.len());
    let mut bit_offset = 0_usize;
    for signal in &module.signals {
        let width = signal.width as usize;
        signal_layouts.insert(
            signal.name.as_str(),
            SignalLayout {
                offset: bit_offset,
                width,
            },
        );
        bit_offset += width;
    }

    let mut builder = CnfBuilder::new();
    let mut frames = Vec::with_capacity(frame_count);
    for _ in 0..frame_count {
        let mut frame = Vec::with_capacity(total_bits);
        for _ in 0..total_bits {
            frame.push(BoolValue::Literal(builder.new_variable()?));
        }
        frames.push(frame);
    }

    if !mode.is_induction_step() {
        for guard in &module.history_guards {
            for state in &guard.state_chain {
                add_unit(
                    &mut builder,
                    frames[0][signal_layouts[state.as_str()].offset],
                    false,
                )?;
            }
        }
        for initial in &module.initial_values {
            let layout = *signal_layouts
                .get(initial.signal.as_str())
                .ok_or_else(|| BmcError::new("initial value references an unknown signal"))?;
            let value = initial.value.to_uint64().map_err(|_| {
                BmcError::new("initial value is outside the unsigned 64-bit BMC subset")
            })?;
            for bit in 0..layout.width {
                add_unit(
                    &mut builder,
                    frames[0][layout.offset + bit],
                    ((value >> bit) & 1) != 0,
                )?;
            }
        }
    }

    for frame_index in 0..frame_count {
        for equation in &module.combinational_equations {
            let target = *signal_layouts
                .get(equation.target.as_str())
                .ok_or_else(|| BmcError::new("combinational target is missing"))?;
            let value =
                if let Some((value, width)) = signed_parameter_assignment(&equation.expression) {
                    (0..width)
                        .map(|bit| BoolValue::Constant((value >> bit) & 1 != 0))
                        .collect()
                } else {
                    encode_expression(
                        &equation.expression,
                        &frames[frame_index],
                        &signal_layouts,
                        &mut builder,
                    )?
                };
            let target_bits = &frames[frame_index][target.offset..target.offset + target.width];
            equate_vector(&mut builder, target_bits, &value)?;
        }
        if frame_index + 1 < frame_count {
            for equation in &module.next_state_equations {
                let target = *signal_layouts
                    .get(equation.target.as_str())
                    .ok_or_else(|| BmcError::new("next-state target is missing"))?;
                let value = encode_expression(
                    &equation.expression,
                    &frames[frame_index],
                    &signal_layouts,
                    &mut builder,
                )?;
                let target_bits =
                    &frames[frame_index + 1][target.offset..target.offset + target.width];
                equate_vector(&mut builder, target_bits, &value)?;
            }
        }
    }

    for assumption in module
        .properties
        .iter()
        .filter(|item| item.kind == "assume")
    {
        let window = bounded_assumption_window(module, assumption)?;
        SequenceEncoder {
            frames: &frames,
            signals: &signal_layouts,
            builder: &mut builder,
            remaining: MAX_SEQUENCE_PREDICATE_EVALUATIONS,
        }
        .constrain_assumption(
            assumption,
            window,
            mode.requires_complete_assumption_attempts(),
        )?;
    }

    match mode {
        QueryMode::Bounded { cover_goal } => {
            let property = property.ok_or_else(|| BmcError::new("bounded property is missing"))?;
            let mut goal_literals = Vec::with_capacity(frame_count);
            if let Some(goal) = sequence_goal {
                let mut encoder = SequenceEncoder {
                    frames: &frames,
                    signals: &signal_layouts,
                    builder: &mut builder,
                    remaining: MAX_SEQUENCE_PREDICATE_EVALUATIONS,
                };
                goal_literals = match goal {
                    BoundedSequenceGoal::Assertion(window) => {
                        encoder.assertion_violations(property, window)?
                    }
                    BoundedSequenceGoal::Cover => encoder.cover_matches(property)?,
                };
            } else {
                for frame in &frames {
                    let predicate = encode_expression(
                        &property.antecedent.terms[0].predicate,
                        frame,
                        &signal_layouts,
                        &mut builder,
                    )?;
                    let [predicate] = predicate.as_slice() else {
                        return Err(BmcError::new("property predicate did not lower to one bit"));
                    };
                    let goal = if cover_goal {
                        *predicate
                    } else {
                        predicate.invert()
                    };
                    let goal = if let Some(guard) = history_guard {
                        make_and(&mut builder, frame[signal_layouts[guard].offset], goal)?
                    } else {
                        goal
                    };
                    match goal {
                        BoolValue::Constant(true) => {
                            goal_literals.clear();
                            goal_literals.push(BoolValue::Constant(true));
                            break;
                        }
                        BoolValue::Constant(false) => {}
                        BoolValue::Literal(literal) => {
                            goal_literals.push(BoolValue::Literal(literal))
                        }
                    }
                }
            }
            if !goal_literals.contains(&BoolValue::Constant(true)) {
                let clause: Vec<_> = goal_literals
                    .iter()
                    .filter_map(|value| match value {
                        BoolValue::Literal(literal) => Some(*literal),
                        BoolValue::Constant(_) => None,
                    })
                    .collect();
                builder.add_clause(&clause)?;
            }
        }
        QueryMode::InductionBase { depth } | QueryMode::InductionStep { depth } => {
            let property =
                property.ok_or_else(|| BmcError::new("induction property is missing"))?;
            let step = mode.is_induction_step();
            let depth = depth as usize;
            let mut encoder = SequenceEncoder {
                frames: &frames,
                signals: &signal_layouts,
                builder: &mut builder,
                remaining: MAX_SEQUENCE_PREDICATE_EVALUATIONS,
            };
            let violations = encoder.induction_violations(property, depth + usize::from(step))?;
            if step {
                for (start, violation) in violations.into_iter().enumerate() {
                    add_unit(&mut builder, violation, start == depth)?;
                }
            } else {
                add_clause_values(&mut builder, &violations)?;
            }
        }
        QueryMode::InitialFeasibility | QueryMode::BoundedEnvironment => {}
    }

    Ok(EncodedQuery {
        cnf: builder.finish(),
        frames,
        signal_layouts,
        property,
        sequence_goal,
    })
}

fn check_direct_goal_internal(
    module: &TIRModule,
    property_name: &str,
    transitions: u64,
    limits: SolveLimits,
    mode: QueryMode,
    capture_query_cnf: bool,
) -> Result<BmcResult, BmcError> {
    let EncodedQuery {
        cnf,
        frames,
        signal_layouts,
        property,
        sequence_goal,
    } = encode_direct_goal(module, Some(property_name), transitions, mode)?;
    let query_cnf = capture_query_cnf.then(|| cnf.to_dimacs().into_bytes());
    let mut result = solve_query(cnf, transitions, limits, capture_query_cnf)?;
    result.query_cnf = query_cnf;
    if result.status == SatStatus::Satisfiable {
        let trace = decode_trace(module, &frames, &signal_layouts, &result.solve.assignment);
        if let QueryMode::InductionStep { depth } = mode {
            replay::validate_induction_step(module, property_name, &trace, depth).map_err(
                |message| {
                    BmcError::new(format!(
                        "independent induction-step replay failed: {message}"
                    ))
                },
            )?;
            result.induction_step_countermodel_frame = Some(depth);
            result.induction_step_countermodel_trace = trace;
        } else if let QueryMode::InductionBase { depth } = mode {
            let start = replay::validate_induction_base(module, property_name, &trace, depth)
                .map_err(|message| {
                    BmcError::new(format!(
                        "independent induction-base replay failed: {message}"
                    ))
                })?;
            record_counterexample(&mut result, module, start, trace);
        } else if matches!(mode, QueryMode::InitialFeasibility) {
            replay::validate_bounded_environment(module, &trace).map_err(|message| {
                BmcError::new(format!(
                    "independent induction feasibility replay failed: {message}"
                ))
            })?;
        } else {
            let property = property.ok_or_else(|| BmcError::new("replay property is missing"))?;
            let signal_indices: HashMap<_, _> = module
                .signals
                .iter()
                .enumerate()
                .map(|(index, signal)| (signal.name.as_str(), index))
                .collect();
            let guard = bounded_history_guard(module, property)?;
            let candidate_frame = if let Some(goal) = sequence_goal {
                replay::first_sequence_goal(property, goal, &trace, &signal_indices)
                    .map_err(BmcError::new)?
                    .map(|sample| sample as u64)
            } else {
                let mut candidate = None;
                for (start, values) in trace.iter().enumerate() {
                    if guard.is_some_and(|name| values[signal_indices[name]] == 0) {
                        continue;
                    }
                    let predicate = evaluate_expression(
                        &property.antecedent.terms[0].predicate,
                        values,
                        &signal_indices,
                    )?;
                    if (predicate != 0) == mode.cover_goal() {
                        candidate = Some(start as u64);
                        break;
                    }
                }
                candidate
            };
            let Some(candidate_frame) = candidate_frame else {
                return Err(BmcError::new(
                    "SAT assignment has no frame that satisfies the selected property goal",
                ));
            };
            if mode.cover_goal() {
                replay::validate_cover_witness(module, property_name, &trace, candidate_frame)
                    .map_err(|message| {
                        BmcError::new(format!("independent cover replay failed: {message}"))
                    })?;
                result.cover_witness_frame = Some(candidate_frame);
                result.cover_witness_trace = trace;
            } else {
                replay::validate_counterexample(module, property_name, &trace, candidate_frame)
                    .map_err(|message| {
                        BmcError::new(format!("independent witness replay failed: {message}"))
                    })?;
                record_counterexample(&mut result, module, candidate_frame, trace);
            }
        }
    }
    Ok(result)
}

fn record_counterexample(
    result: &mut BmcResult,
    module: &TIRModule,
    frame: u64,
    trace: Vec<Vec<u64>>,
) {
    let signals = module
        .signals
        .iter()
        .zip(trace[frame as usize].iter().copied());
    result.counterexample_frame = Some(frame);
    result.counterexample_signal_values = signals
        .clone()
        .map(|(signal, value)| (signal.name.clone(), value))
        .collect();
    result.counterexample_signals = signals
        .filter(|(signal, _)| signal.width == 1)
        .map(|(signal, value)| (signal.name.clone(), value != 0))
        .collect();
    result.counterexample_trace = trace;
}

fn decode_trace(
    module: &TIRModule,
    frames: &[Vec<BoolValue>],
    signal_layouts: &HashMap<&str, SignalLayout>,
    assignment: &[i8],
) -> Vec<Vec<u64>> {
    frames
        .iter()
        .map(|frame| {
            module
                .signals
                .iter()
                .map(|signal| {
                    let layout = signal_layouts[signal.name.as_str()];
                    frame[layout.offset..layout.offset + layout.width]
                        .iter()
                        .enumerate()
                        .fold(0_u64, |word, (bit, value)| {
                            let set = match value {
                                BoolValue::Constant(value) => *value,
                                BoolValue::Literal(literal) => {
                                    assignment[literal.unsigned_abs() as usize] == 1
                                }
                            };
                            word | (u64::from(set) << bit)
                        })
                })
                .collect()
        })
        .collect()
}

fn solve_query(
    cnf: Cnf,
    transitions: u64,
    limits: SolveLimits,
    retain_drat_proof: bool,
) -> Result<BmcResult, BmcError> {
    let variables = cnf.variable_count();
    let clauses = cnf.clause_count();
    let mut proof = BoundedProofBuffer::default();
    let solve = solve_cnf_with_drat(&cnf, limits, &[], 1_000_000, &mut proof)
        .map_err(|error| BmcError::new(error.to_string()))?;
    if solve.status == SatStatus::Satisfiable && !cnf.satisfies_assignment(&solve.assignment) {
        return Err(BmcError::new(
            "Rust SAT engine returned an assignment that does not satisfy its CNF query",
        ));
    }
    let mut drat_checked = false;
    if solve.status == SatStatus::Unsatisfiable {
        if solve.proof_record_count == 0 || proof.0.is_empty() {
            return Err(BmcError::new(
                "UNSAT result has no complete DRAT proof to validate",
            ));
        }
        let checked = verify_drat_cnf(
            &cnf,
            &proof.0,
            DratLimits {
                maximum_memory_bytes: 256 * 1024 * 1024,
                ..DratLimits::default()
            },
        );
        if !checked.accepted {
            return Err(BmcError::new(format!(
                "independent DRAT check failed: {}",
                checked.message
            )));
        }
        drat_checked = true;
    }
    let drat_records = if drat_checked {
        solve.proof_record_count
    } else {
        0
    };
    let drat_proof = (drat_checked && retain_drat_proof).then(|| std::mem::take(&mut proof.0));
    Ok(BmcResult {
        status: solve.status,
        transitions,
        variables,
        clauses,
        solve,
        drat_records,
        drat_checked,
        drat_proof,
        counterexample_frame: None,
        counterexample_signals: Vec::new(),
        counterexample_signal_values: Vec::new(),
        counterexample_trace: Vec::new(),
        induction_step_countermodel_frame: None,
        induction_step_countermodel_trace: Vec::new(),
        cover_witness_frame: None,
        cover_witness_trace: Vec::new(),
        query_cnf: None,
    })
}

#[derive(Default)]
struct BoundedProofBuffer(Vec<u8>);

impl Write for BoundedProofBuffer {
    fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
        let Some(new_length) = self.0.len().checked_add(bytes.len()) else {
            return Err(io::Error::other("DRAT output size overflow"));
        };
        if new_length > MAX_PROOF_BYTES {
            return Err(io::Error::other("DRAT output byte limit exceeded"));
        }
        self.0.try_reserve(bytes.len()).map_err(io::Error::other)?;
        self.0.extend_from_slice(bytes);
        Ok(bytes.len())
    }

    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

fn validate_module(module: &TIRModule, transitions: u64) -> Result<(), BmcError> {
    validate_model(module, transitions, false, false)
}

fn validate_model(
    module: &TIRModule,
    transitions: u64,
    allow_history: bool,
    allow_startup_image: bool,
) -> Result<(), BmcError> {
    if transitions > MAX_TRANSITIONS {
        return Err(BmcError::new("transition count exceeds the Rust BMC limit"));
    }
    if module.schema_version != "Q3A-TIR-0.5" {
        return Err(BmcError::new("Rust BMC requires Q3A-TIR-0.5"));
    }
    if !SUPPORTED_SEMANTIC_PROFILES.contains(&module.semantic_profile.as_str()) {
        return Err(BmcError::new(
            "T-IR semantic profile is outside the packed Rust BMC subset",
        ));
    }
    if !module.four_state_async_resets.is_empty()
        || module.four_state_falling_edge
        || module.four_state_rising_edge_used
        || (!allow_history && !module.history_guards.is_empty())
    {
        return Err(BmcError::new(
            "reset, edge-mixed, or history-guard T-IR is outside the Rust BMC subset",
        ));
    }
    if module.clocks.len() != 1 {
        return Err(BmcError::new("Rust BMC requires exactly one clock"));
    }
    let total_bits = module
        .signals
        .iter()
        .try_fold(0_u64, |bits, signal| bits.checked_add(signal.width))
        .ok_or_else(|| BmcError::new("total signal width overflows"))?;
    let frame_bits = transitions
        .checked_add(1)
        .and_then(|frames| frames.checked_mul(total_bits))
        .ok_or_else(|| BmcError::new("frame bit count overflows"))?;
    if frame_bits > MAX_FRAME_BITS {
        return Err(BmcError::new("frame bit count exceeds the Rust BMC limit"));
    }
    let mut names = HashMap::with_capacity(module.signals.len());
    for (index, signal) in module.signals.iter().enumerate() {
        if signal.name.is_empty() || !(1..=64).contains(&signal.width) || signal.is_signed {
            return Err(BmcError::new(format!(
                "Rust BMC requires unsigned signals of width 1 through 64: '{}'",
                signal.name
            )));
        }
        if names.insert(signal.name.as_str(), index).is_some() {
            return Err(BmcError::new(format!("duplicate signal '{}'", signal.name)));
        }
        if !(matches!(
            signal.role.as_str(),
            "input" | "output" | "internal" | "state" | "history_data" | "history_valid"
        ) || (allow_startup_image && signal.role == "initial_predicate" && signal.width == 1))
        {
            return Err(BmcError::new(format!(
                "signal role '{}' is outside the Rust BMC subset",
                signal.role
            )));
        }
    }
    let clock = module.clocks.first().expect("one clock was validated");
    let Some(clock_index) = names.get(clock.as_str()) else {
        return Err(BmcError::new("clock references an undeclared signal"));
    };
    if module.signals[*clock_index].role != "input" || module.signals[*clock_index].width != 1 {
        return Err(BmcError::new("clock signal must be a one-bit input"));
    }
    if module
        .properties
        .iter()
        .any(|property| !matches!(property.kind.as_str(), "assert" | "cover" | "assume"))
    {
        return Err(BmcError::new(
            "unsupported property kind in Rust transition model",
        ));
    }

    let mut combinational_drivers = HashSet::with_capacity(module.signals.len());
    for equation in &module.combinational_equations {
        let target = names
            .get(equation.target.as_str())
            .ok_or_else(|| BmcError::new("combinational target is missing"))?;
        if matches!(
            module.signals[*target].role.as_str(),
            "input" | "state" | "history_data" | "history_valid"
        ) || equation.target_width != module.signals[*target].width
            || equation.expression.width != module.signals[*target].width
            || !combinational_drivers.insert(equation.target.as_str())
        {
            return Err(BmcError::new(
                "invalid combinational equation width or target",
            ));
        }
    }
    let mut state_drivers = HashSet::with_capacity(module.signals.len());
    for equation in &module.next_state_equations {
        let target = names
            .get(equation.target.as_str())
            .ok_or_else(|| BmcError::new("next-state target is missing"))?;
        if !matches!(
            module.signals[*target].role.as_str(),
            "state" | "history_data" | "history_valid"
        ) || equation.target_width != module.signals[*target].width
            || equation.expression.width != module.signals[*target].width
            || !state_drivers.insert(equation.target.as_str())
        {
            return Err(BmcError::new("invalid next-state equation width or target"));
        }
    }
    for signal in &module.signals {
        if matches!(
            signal.role.as_str(),
            "state" | "history_data" | "history_valid"
        ) && !state_drivers.contains(signal.name.as_str())
        {
            return Err(BmcError::new(format!(
                "state signal '{}' has no next-state equation",
                signal.name
            )));
        }
        if matches!(
            signal.role.as_str(),
            "output" | "internal" | "initial_predicate"
        ) && !combinational_drivers.contains(signal.name.as_str())
        {
            return Err(BmcError::new(format!(
                "combinational signal '{}' has no driver",
                signal.name
            )));
        }
    }
    let mut initialized = HashSet::with_capacity(module.initial_values.len());
    for initial in &module.initial_values {
        let Some(index) = names.get(initial.signal.as_str()) else {
            return Err(BmcError::new("initial value references an unknown signal"));
        };
        let signal = &module.signals[*index];
        let state_or_input = matches!(signal.role.as_str(), "input" | "state");
        let startup_constraint = allow_startup_image
            && signal.role == "initial_predicate"
            && initial.value.to_uint64() == Ok(1);
        if !(state_or_input || startup_constraint)
            || initial.value.width() as u64 != signal.width
            || initial.value.to_uint64().is_err()
            || !initialized.insert(initial.signal.as_str())
        {
            return Err(BmcError::new("invalid or duplicate packed initial value"));
        }
    }
    if module.signals.iter().any(|signal| {
        signal.role == "initial_predicate" && !initialized.contains(signal.name.as_str())
    }) {
        return Err(BmcError::new(
            "startup predicate has no frame-zero constraint",
        ));
    }
    if allow_history {
        validate_history_chain(module)?;
    }
    Ok(())
}

fn validate_history_chain(module: &TIRModule) -> Result<(), BmcError> {
    if module.history_guards.is_empty() {
        return Ok(());
    }
    let invalid = || BmcError::new("invalid sampled-history state chain");
    let signals: HashMap<_, _> = module
        .signals
        .iter()
        .map(|signal| (signal.name.as_str(), signal))
        .collect();
    let equations: HashMap<_, _> = module
        .next_state_equations
        .iter()
        .map(|equation| (equation.target.as_str(), equation))
        .collect();
    let stage_expression = |state: &str, role| {
        let signal = signals.get(state).ok_or_else(invalid)?;
        let equation = equations.get(state).ok_or_else(invalid)?;
        let expression = &equation.expression;
        if signal.role != role
            || signal.width != 1
            || signal.is_signed
            || equation.target_width != 1
            || equation.falling_edge
            || equation.four_state_async_reset.is_some()
            || expression.width != 1
            || expression.is_signed
            || !expression.operands.is_empty()
        {
            return Err(invalid());
        }
        Ok(expression)
    };
    let mut bank_delays = HashSet::new();
    for guard in &module.history_guards {
        let (namespace, _) = history_path(&guard.valid_signal).ok_or_else(invalid)?;
        if !(1..=256).contains(&guard.delay)
            || !bank_delays.insert((namespace, guard.clock.as_str(), guard.delay))
            || guard.state_chain.len() as u64 != guard.delay
            || module.clocks.first() != Some(&guard.clock)
            || guard.state_chain.last() != Some(&guard.valid_signal)
        {
            return Err(invalid());
        }
        for (index, state) in guard.state_chain.iter().enumerate() {
            if *state != format!("{namespace}__q3a_history_valid_stage_{index}") {
                return Err(invalid());
            }
            let expression = stage_expression(state, "history_valid")?;
            let expected = if index == 0 {
                expression.kind == "literal" && expression.value == "1'b1"
            } else {
                expression.kind == "signal" && expression.value == guard.state_chain[index - 1]
            };
            if !expected {
                return Err(invalid());
            }
        }
    }
    for signal in module
        .signals
        .iter()
        .filter(|signal| signal.role == "history_data")
    {
        let (namespace, chain, stage) = history_data_stage(&signal.name).ok_or_else(invalid)?;
        let expression = stage_expression(&signal.name, "history_data")?;
        let predecessor_matches = if stage == 0 {
            module.clocks.first() != Some(&expression.value)
                && signals.get(expression.value.as_str()).is_some_and(|input| {
                    input.role == "input" && input.width == 1 && !input.is_signed
                })
        } else {
            let previous = format!("{namespace}__q3a_history_data_{chain}_stage_{}", stage - 1);
            expression.value == previous
                && signals
                    .get(previous.as_str())
                    .is_some_and(|signal| signal.role == "history_data")
        };
        if expression.kind != "signal" || !predecessor_matches {
            return Err(invalid());
        }
    }
    Ok(())
}

fn history_path(name: &str) -> Option<(&str, &str)> {
    let (namespace, local) = name
        .rfind('.')
        .map_or(("", name), |dot| name.split_at(dot + 1));
    if namespace
        .strip_suffix('.')
        .is_some_and(|path| path.split('.').any(str::is_empty))
    {
        return None;
    }
    Some((namespace, local))
}

fn history_data_stage(name: &str) -> Option<(&str, usize, usize)> {
    let (namespace, local) = history_path(name)?;
    let (chain, stage) = local
        .strip_prefix("__q3a_history_data_")?
        .split_once("_stage_")?;
    let chain = chain.parse().ok()?;
    let stage = stage.parse().ok()?;
    (local == format!("__q3a_history_data_{chain}_stage_{stage}"))
        .then_some((namespace, chain, stage))
}

fn bounded_history_guard<'a>(
    module: &TIRModule,
    property: &'a TIRProperty,
) -> Result<Option<&'a str>, BmcError> {
    let invalid =
        || BmcError::new("property history guard is outside the Rust bounded assertion subset");
    let (left_depth, left_warmup) =
        sampled_sequence_requirements(module, &property.antecedent).ok_or_else(invalid)?;
    let (right_depth, right_warmup) = if let Some(consequent) = &property.consequent {
        sampled_sequence_requirements(module, consequent).ok_or_else(invalid)?
    } else {
        (0, 0)
    };
    let depth = left_depth.max(right_depth);
    if depth != 0
        && (!matches!(property.kind.as_str(), "assert" | "assume" | "cover")
            || !property.split_history_guards)
    {
        return Err(invalid());
    }
    for (expected, delay, name) in [
        (
            depth,
            property.history_guard_delay,
            property.history_guard_signal.as_str(),
        ),
        (
            left_warmup,
            property.antecedent_history_guard_delay,
            property.antecedent_history_guard_signal.as_str(),
        ),
        (
            right_warmup,
            property.consequent_history_guard_delay,
            property.consequent_history_guard_signal.as_str(),
        ),
    ] {
        if delay != expected
            || (delay == 0 && !name.is_empty())
            || (delay != 0
                && !module.history_guards.iter().any(|guard| {
                    guard.clock == property.clock
                        && guard.delay == delay
                        && guard.valid_signal == name
                }))
        {
            return Err(invalid());
        }
    }
    Ok((left_warmup != 0).then_some(property.antecedent_history_guard_signal.as_str()))
}

fn sampled_sequence_requirements(module: &TIRModule, sequence: &TIRSequence) -> Option<(u64, u64)> {
    let (mut depth, mut warmup, mut earliest) = (0, 0, 0_u64);
    for term in &sequence.terms {
        earliest = earliest.checked_add(term.delay_from_previous)?;
        let mut pending = vec![&term.predicate];
        while let Some(expression) = pending.pop() {
            if expression.kind == "history_ref" {
                let (_, _, stage) = history_data_stage(&expression.value)?;
                let delay = u64::try_from(stage).ok()?.checked_add(1)?;
                if delay > 256
                    || expression.width != 1
                    || expression.is_signed
                    || !expression.operands.is_empty()
                    || !module.signals.iter().any(|signal| {
                        signal.role == "history_data" && signal.name == expression.value
                    })
                {
                    return None;
                }
                depth = depth.max(delay);
                warmup = warmup.max(delay.saturating_sub(earliest));
            } else {
                pending.extend(&expression.operands);
            }
        }
        earliest = earliest.checked_add(term.repeat_min.saturating_sub(1))?;
    }
    Some((depth, warmup))
}

fn validate_property(
    module: &TIRModule,
    property: &TIRProperty,
    cover_goal: bool,
) -> Result<(), BmcError> {
    let expected_kind = if cover_goal { "cover" } else { "assert" };
    validate_property_kind(module, property, expected_kind)
}

fn direct_input_assumption_predicate<'a>(
    module: &TIRModule,
    assumption: &'a TIRProperty,
) -> Result<&'a TypedExpression, BmcError> {
    validate_property_kind(module, assumption, "assume")?;
    let expression = &assumption.antecedent.terms[0].predicate;
    if !is_input_only_assumption(expression, module) {
        return Err(BmcError::new(
            "Rust formal assumptions must be single-sample Boolean expressions over unsigned data inputs",
        ));
    }
    Ok(expression)
}

fn is_input_only_assumption(expression: &TypedExpression, module: &TIRModule) -> bool {
    if expression.width != 1 || expression.is_signed {
        return false;
    }
    let input = |operand: &TypedExpression| {
        operand.kind == "signal"
            && !operand.is_signed
            && operand.operands.is_empty()
            && module.signals.iter().any(|item| {
                item.name == operand.value
                    && item.role == "input"
                    && item.width == operand.width
                    && !item.is_signed
                    && !module.clocks.contains(&item.name)
            })
    };
    match (expression.kind.as_str(), expression.operands.as_slice()) {
        ("signal", []) => input(expression),
        ("unary", [operand]) if expression.value == "!" => {
            is_input_only_assumption(operand, module)
        }
        ("binary", [left, right]) if matches!(expression.value.as_str(), "&&" | "||") => {
            is_input_only_assumption(left, module) && is_input_only_assumption(right, module)
        }
        ("binary", [left, right])
            if matches!(
                expression.value.as_str(),
                "==" | "!=" | "<" | "<=" | ">" | ">="
            ) =>
        {
            let literal = |operand: &TypedExpression| {
                matches!(operand.kind.as_str(), "constant" | "literal")
                    && !operand.is_signed
                    && operand.operands.is_empty()
            };
            left.width == right.width
                && (1..=64).contains(&left.width)
                && ((input(left) && (input(right) || literal(right)))
                    || (literal(left) && input(right)))
        }
        _ => false,
    }
}

fn bounded_assumption_window(
    module: &TIRModule,
    property: &TIRProperty,
) -> Result<BoundedAssertionWindow, BmcError> {
    if property.kind != "assume"
        || property.falling_edge
        || property.disable_iff.is_some()
        || !module.clocks.contains(&property.clock)
    {
        return Err(unsupported_bounded_sequence());
    }
    bounded_history_guard(module, property)?;
    for term in property.antecedent.terms.iter().chain(
        property
            .consequent
            .iter()
            .flat_map(|sequence| &sequence.terms),
    ) {
        let expression = &term.predicate;
        if expression.width != 1 || !bounded_assumption_reads_rtl(expression, module) {
            return Err(BmcError::new(
                "Rust bounded assumptions require Boolean predicates over unsigned RTL data signals",
            ));
        }
    }
    let antecedent_horizon = bounded_linear_sequence_horizon(module, &property.antecedent)?;
    let (implication_delay, consequent_horizon) =
        match (cover_implication_delay(property), &property.consequent) {
            (Some(delay), Some(consequent)) => {
                (delay, bounded_linear_sequence_horizon(module, consequent)?)
            }
            (None, None) if matches!(property.implication.as_str(), "" | "sequence") => (0, 0),
            _ => return Err(unsupported_bounded_sequence()),
        };
    let horizon = antecedent_horizon + implication_delay + consequent_horizon;
    if horizon > MAX_TRANSITIONS as usize {
        return Err(unsupported_bounded_sequence());
    }
    Ok(BoundedAssertionWindow {
        implication_delay,
        consequent_horizon,
        horizon,
    })
}

fn bounded_assumption_reads_rtl(expression: &TypedExpression, module: &TIRModule) -> bool {
    let ordinary_signal = expression.kind != "signal"
        || module.signals.iter().any(|signal| {
            signal.name == expression.value
                && !signal.is_signed
                && matches!(
                    signal.role.as_str(),
                    "input" | "output" | "internal" | "state"
                )
                && !module.clocks.contains(&signal.name)
        });
    // History references are checked separately against the signal chain and its guards.
    ordinary_signal
        && expression
            .operands
            .iter()
            .all(|operand| bounded_assumption_reads_rtl(operand, module))
}

/// A bounded run with a temporal assumption has open attempts near the final
/// sample, even when its antecedent is false in a particular witness.
pub fn bounded_assumptions_boundary_incomplete(
    module: &TIRModule,
    transitions: u64,
) -> Result<bool, BmcError> {
    if transitions > MAX_TRANSITIONS {
        return Err(BmcError::new("bound exceeds the Rust BMC transition limit"));
    }
    let mut incomplete = false;
    for property in module
        .properties
        .iter()
        .filter(|item| item.kind == "assume")
    {
        incomplete |= bounded_assumption_window(module, property)?.horizon != 0;
    }
    Ok(incomplete)
}

fn validate_property_kind(
    module: &TIRModule,
    property: &TIRProperty,
    expected_kind: &str,
) -> Result<(), BmcError> {
    bounded_history_guard(module, property)?;
    if property.history_guard_delay != 0 {
        return Err(BmcError::new(
            "sampled-history properties require bounded assertion checking",
        ));
    }
    validate_direct_property_kind(module, property, expected_kind)
}

fn validate_direct_property_kind(
    module: &TIRModule,
    property: &TIRProperty,
    expected_kind: &str,
) -> Result<(), BmcError> {
    if property.kind != expected_kind
        || !module.clocks.iter().any(|clock| clock == &property.clock)
        || !matches!(property.implication.as_str(), "" | "sequence")
        || property.consequent.is_some()
        || property.disable_iff.is_some()
        || property.falling_edge
    {
        return Err(BmcError::new(
            "Rust formal queries require a direct single-term property of the selected kind",
        ));
    }
    if single_sample_predicate(&property.antecedent).is_none() {
        return Err(BmcError::new(
            "property sequence is outside the direct single-cycle Rust BMC subset",
        ));
    }
    Ok(())
}

fn single_sample_predicate(sequence: &TIRSequence) -> Option<&TypedExpression> {
    let [term] = sequence.terms.as_slice() else {
        return None;
    };
    (term.delay_from_previous == 0
        && term.repeat_min == 1
        && term.repeat_max == 1
        && term.predicate.width == 1
        && is_single_term_automaton(sequence, term))
    .then_some(&term.predicate)
}

#[derive(Clone, Copy)]
struct BoundedAssertionWindow {
    implication_delay: usize,
    consequent_horizon: usize,
    horizon: usize,
}

#[derive(Clone, Copy)]
enum BoundedSequenceGoal {
    Assertion(BoundedAssertionWindow),
    Cover,
}

/// Return the horizon of the supported bounded assertion, including its consequent.
pub fn bounded_assertion_horizon(
    module: &TIRModule,
    property: &TIRProperty,
) -> Result<u64, BmcError> {
    if let Some(window) = bounded_sequence_window(module, property)? {
        return Ok(window.horizon as u64);
    }
    bounded_history_guard(module, property)?;
    validate_direct_property_kind(module, property, "assert")?;
    Ok(0)
}

/// Return the complete sampling offset of a supported induction assertion.
pub fn induction_assertion_horizon(
    module: &TIRModule,
    property: &TIRProperty,
) -> Result<u64, BmcError> {
    let horizon = bounded_assertion_horizon(module, property)?;
    if single_sample_predicate(&property.antecedent).is_some() && property.consequent.is_none()
        || bounded_induction_property_horizon(property) == Some(horizon)
    {
        return Ok(horizon);
    }
    Err(unsupported_bounded_sequence())
}

fn bounded_sequence_window(
    module: &TIRModule,
    property: &TIRProperty,
) -> Result<Option<BoundedAssertionWindow>, BmcError> {
    let implication_delay = match property.implication.as_str() {
        "overlapped" => Some(0),
        "nonoverlapped" => Some(1),
        "" | "sequence" if single_sample_predicate(&property.antecedent).is_none() => None,
        _ => return Ok(None),
    };
    if property.kind != "assert"
        || property.falling_edge
        || property.disable_iff.is_some()
        || !module.clocks.contains(&property.clock)
    {
        return Err(unsupported_bounded_sequence());
    }
    bounded_history_guard(module, property)?;
    let antecedent = bounded_linear_sequence_horizon(module, &property.antecedent)?;
    match (implication_delay, &property.consequent) {
        (Some(delay), Some(sequence)) => {
            let consequent_horizon = bounded_linear_sequence_horizon(module, sequence)?;
            let horizon = antecedent + delay + consequent_horizon;
            if horizon > MAX_TRANSITIONS as usize {
                return Err(unsupported_bounded_sequence());
            }
            Ok(Some(BoundedAssertionWindow {
                implication_delay: delay,
                consequent_horizon,
                horizon,
            }))
        }
        (None, None) => Ok(Some(BoundedAssertionWindow {
            implication_delay: 0,
            consequent_horizon: 0,
            horizon: antecedent,
        })),
        _ => Err(unsupported_bounded_sequence()),
    }
}

fn cover_implication_delay(property: &TIRProperty) -> Option<usize> {
    match property.implication.as_str() {
        "overlapped" => Some(0),
        "nonoverlapped" => Some(1),
        _ => None,
    }
}

/// Return the maximum completion offset of an accepted cover.
pub fn bounded_cover_horizon(module: &TIRModule, property: &TIRProperty) -> Result<u64, BmcError> {
    let implication_delay = cover_implication_delay(property);
    if implication_delay.is_none() && single_sample_predicate(&property.antecedent).is_some() {
        validate_direct_property_kind(module, property, "cover")?;
        bounded_history_guard(module, property)?;
        return Ok(0);
    }
    if property.kind != "cover"
        || property.falling_edge
        || property.disable_iff.is_some()
        || !module.clocks.contains(&property.clock)
    {
        return Err(unsupported_bounded_sequence());
    }
    bounded_history_guard(module, property)?;
    let antecedent = bounded_linear_sequence_horizon(module, &property.antecedent)?;
    let horizon = match (implication_delay, &property.consequent) {
        (Some(delay), Some(sequence)) => {
            antecedent + delay + bounded_linear_sequence_horizon(module, sequence)?
        }
        (None, None) if matches!(property.implication.as_str(), "" | "sequence") => antecedent,
        _ => return Err(unsupported_bounded_sequence()),
    };
    if horizon > MAX_TRANSITIONS as usize {
        return Err(unsupported_bounded_sequence());
    }
    Ok(horizon as u64)
}

fn bounded_cover_sequence(
    module: &TIRModule,
    property: &TIRProperty,
) -> Result<Option<BoundedSequenceGoal>, BmcError> {
    bounded_cover_horizon(module, property)?;
    Ok(
        (property.consequent.is_some() || single_sample_predicate(&property.antecedent).is_none())
            .then_some(BoundedSequenceGoal::Cover),
    )
}

fn unsupported_bounded_sequence() -> BmcError {
    BmcError::new(
        "Rust bounded sequence requires one qualified bounded linear path without disable iff",
    )
}

fn bounded_linear_sequence_horizon(
    module: &TIRModule,
    sequence: &TIRSequence,
) -> Result<usize, BmcError> {
    fn unsupported_sample(expression: &TypedExpression) -> bool {
        expression.is_signed || expression.operands.iter().any(unsupported_sample)
    }
    if sequence.terms.len() > 256
        || sequence.terms.iter().any(|term| {
            term.repeat_min == 0
                || term.repeat_max < term.repeat_min
                || unsupported_sample(&term.predicate)
                || !replay::expression_is_supported(&term.predicate, module)
        })
    {
        return Err(unsupported_bounded_sequence());
    }
    if single_sample_predicate(sequence).is_some() {
        return Ok(0);
    }
    if sequence_paths(sequence)
        .ok()
        .is_none_or(|paths| paths.len() != 1)
    {
        return Err(unsupported_bounded_sequence());
    }
    bounded_scalar_sequence_horizon(sequence)
        .map(|horizon| horizon as usize)
        .ok_or_else(unsupported_bounded_sequence)
}

struct SequenceEncoder<'a, 'model> {
    frames: &'a [Vec<BoolValue>],
    signals: &'a HashMap<&'model str, SignalLayout>,
    builder: &'a mut CnfBuilder,
    remaining: u64,
}

impl SequenceEncoder<'_, '_> {
    fn constrain_assumption(
        &mut self,
        property: &TIRProperty,
        window: BoundedAssertionWindow,
        complete_attempts: bool,
    ) -> Result<(), BmcError> {
        let antecedent_guard = q3aformal_model::antecedent_history_guard(property);
        let consequent_guard = q3aformal_model::consequent_history_guard(property);
        if let Some(consequent) = &property.consequent {
            let valid_end = self
                .frames
                .len()
                .saturating_sub(window.implication_delay + window.consequent_horizon);
            let mut consequent_matches = HashMap::new();
            let valid_start = if complete_attempts {
                self.frames.len().saturating_sub(window.horizon)
            } else {
                valid_end
            };
            for start in 0..valid_start {
                for (end, antecedent) in self.ends(&property.antecedent, start, valid_end)? {
                    let sample = end + window.implication_delay;
                    let consequent_match = match consequent_matches.entry(sample) {
                        std::collections::hash_map::Entry::Occupied(entry) => *entry.get(),
                        std::collections::hash_map::Entry::Vacant(entry) => {
                            *entry.insert(self.any_match(consequent, sample)?)
                        }
                    };
                    let active = self.guard_goal(antecedent, antecedent_guard, start)?;
                    let active = self.guard_goal(active, consequent_guard, sample)?;
                    add_clause_values(self.builder, &[active.invert(), consequent_match])?;
                }
            }
        } else {
            for start in 0..self.frames.len().saturating_sub(window.horizon) {
                let requirement = self.any_match(&property.antecedent, start)?;
                if antecedent_guard.is_empty() {
                    add_unit(self.builder, requirement, true)?;
                } else {
                    let ready = self.frames[start][self.signals[antecedent_guard].offset];
                    add_clause_values(self.builder, &[ready.invert(), requirement])?;
                }
            }
        }
        Ok(())
    }

    fn cover_matches(&mut self, property: &TIRProperty) -> Result<Vec<BoolValue>, BmcError> {
        let mut matches = Vec::with_capacity(self.frames.len());
        let mut consequent_matches = HashMap::new();
        let delay = cover_implication_delay(property).unwrap_or(0);
        let last_end = self.frames.len() - delay;
        let antecedent_guard = q3aformal_model::antecedent_history_guard(property);
        let consequent_guard = q3aformal_model::consequent_history_guard(property);
        // A cover can succeed on any complete path, including paths belonging
        // to attempts whose longest endpoint would lie beyond this bound.
        for start in 0..last_end {
            let hit = if let Some(consequent) = &property.consequent {
                let mut hit = BoolValue::Constant(false);
                for (end, antecedent) in self.ends(&property.antecedent, start, last_end)? {
                    if antecedent == BoolValue::Constant(false) {
                        continue;
                    }
                    let sample = end + delay;
                    let consequent_match = match consequent_matches.entry(sample) {
                        std::collections::hash_map::Entry::Occupied(entry) => *entry.get(),
                        std::collections::hash_map::Entry::Vacant(entry) => {
                            *entry.insert(self.any_match(consequent, sample)?)
                        }
                    };
                    let path = make_and(self.builder, antecedent, consequent_match)?;
                    let path = self.guard_goal(path, consequent_guard, sample)?;
                    hit = make_or(self.builder, hit, path)?;
                    if hit == BoolValue::Constant(true) {
                        break;
                    }
                }
                hit
            } else {
                self.any_match(&property.antecedent, start)?
            };
            let hit = self.guard_goal(hit, antecedent_guard, start)?;
            if hit == BoolValue::Constant(true) {
                return Ok(vec![hit]);
            }
            if hit != BoolValue::Constant(false) {
                matches.push(hit);
            }
        }
        Ok(matches)
    }

    fn assertion_violations(
        &mut self,
        property: &TIRProperty,
        window: BoundedAssertionWindow,
    ) -> Result<Vec<BoolValue>, BmcError> {
        let mut violations = Vec::new();
        let antecedent_guard = q3aformal_model::antecedent_history_guard(property);
        let consequent_guard = q3aformal_model::consequent_history_guard(property);
        if let Some(consequent) = &property.consequent {
            let last_end = self
                .frames
                .len()
                .saturating_sub(window.implication_delay + window.consequent_horizon);
            let mut consequent_matches = HashMap::new();
            for start in 0..last_end {
                for (end, antecedent) in self.ends(&property.antecedent, start, last_end)? {
                    let sample = end + window.implication_delay;
                    let consequent_match = match consequent_matches.entry(sample) {
                        std::collections::hash_map::Entry::Occupied(entry) => *entry.get(),
                        std::collections::hash_map::Entry::Vacant(entry) => {
                            *entry.insert(self.any_match(consequent, sample)?)
                        }
                    };
                    let violation = make_and(self.builder, antecedent, consequent_match.invert())?;
                    let violation = self.guard_goal(violation, antecedent_guard, start)?;
                    let violation = self.guard_goal(violation, consequent_guard, sample)?;
                    violations.push(violation);
                }
            }
        } else {
            for start in 0..self.frames.len().saturating_sub(window.horizon) {
                let violation = self.any_match(&property.antecedent, start)?.invert();
                violations.push(self.guard_goal(violation, antecedent_guard, start)?);
            }
        }
        Ok(violations)
    }

    fn induction_violations(
        &mut self,
        property: &TIRProperty,
        attempts: usize,
    ) -> Result<Vec<BoolValue>, BmcError> {
        let antecedent_guard = q3aformal_model::antecedent_history_guard(property);
        let consequent_guard = q3aformal_model::consequent_history_guard(property);
        let delay = usize::from(property.implication == "nonoverlapped");
        let mut consequent_matches = HashMap::new();
        let mut violations = Vec::with_capacity(attempts);
        // Every selected start has enough trailing samples for its longest path.
        for start in 0..attempts {
            let violation = if let Some(consequent) = &property.consequent {
                let mut violation = BoolValue::Constant(false);
                for (end, antecedent) in
                    self.ends(&property.antecedent, start, self.frames.len())?
                {
                    let sample = end + delay;
                    let matches = match consequent_matches.entry(sample) {
                        std::collections::hash_map::Entry::Occupied(entry) => *entry.get(),
                        std::collections::hash_map::Entry::Vacant(entry) => {
                            *entry.insert(self.any_match(consequent, sample)?)
                        }
                    };
                    let path = make_and(self.builder, antecedent, matches.invert())?;
                    let path = self.guard_goal(path, consequent_guard, sample)?;
                    violation = make_or(self.builder, violation, path)?;
                }
                violation
            } else {
                self.any_match(&property.antecedent, start)?.invert()
            };
            violations.push(self.guard_goal(violation, antecedent_guard, start)?);
        }
        Ok(violations)
    }

    fn guard_goal(
        &mut self,
        violation: BoolValue,
        guard: &str,
        sample: usize,
    ) -> Result<BoolValue, BmcError> {
        if guard.is_empty() {
            return Ok(violation);
        }
        make_and(
            self.builder,
            violation,
            self.frames[sample][self.signals[guard].offset],
        )
    }

    fn any_match(&mut self, sequence: &TIRSequence, start: usize) -> Result<BoolValue, BmcError> {
        self.ends(sequence, start, self.frames.len())?
            .into_values()
            .try_fold(BoolValue::Constant(false), |matched, item| {
                make_or(self.builder, matched, item)
            })
    }

    fn ends(
        &mut self,
        sequence: &TIRSequence,
        start: usize,
        end_exclusive: usize,
    ) -> Result<BTreeMap<usize, BoolValue>, BmcError> {
        let mut ends = BTreeMap::from([(start, BoolValue::Constant(true))]);
        for term in &sequence.terms {
            let mut next = BTreeMap::new();
            for (previous, mut predicate) in ends {
                let first = previous + term.delay_from_previous as usize;
                let available = end_exclusive.saturating_sub(first);
                let fitting = available.min(term.repeat_max as usize);
                if fitting < term.repeat_min as usize {
                    continue;
                }
                for offset in 0..fitting {
                    self.remaining = self.remaining.checked_sub(1).ok_or_else(|| {
                        BmcError::new("sequence predicate expansion exceeds the Rust BMC budget")
                    })?;
                    let sample = first + offset;
                    let term_value = encode_expression(
                        &term.predicate,
                        &self.frames[sample],
                        self.signals,
                        self.builder,
                    )?;
                    predicate = make_and(self.builder, predicate, term_value[0])?;
                    if offset + 1 >= term.repeat_min as usize {
                        let existing = next.entry(sample).or_insert(BoolValue::Constant(false));
                        *existing = make_or(self.builder, *existing, predicate)?;
                    }
                }
                if next.len() > MAX_SEQUENCE_ENDPOINTS {
                    return Err(BmcError::new(
                        "sequence endpoint count exceeds the Rust BMC budget",
                    ));
                }
            }
            ends = next;
        }
        Ok(ends)
    }
}

fn is_single_term_automaton(
    sequence: &q3aformal_model::TIRSequence,
    term: &q3aformal_model::TIRSequenceTerm,
) -> bool {
    let automaton = &sequence.automaton;
    let elided = automaton.state_count == 0
        && automaton.start_state == 0
        && automaton.accepting_state == 0
        && automaton.transitions.is_empty();
    let canonical = automaton.state_count == 2
        && automaton.start_state == 0
        && automaton.accepting_state == 1
        && automaton.transitions.len() == 1
        && {
            let transition = &automaton.transitions[0];
            transition.source_state == 0
                && transition.target_state == 1
                && transition.delay_cycles == 0
                && transition.repeat_min == 1
                && transition.repeat_max == 1
                && transition.predicate == term.predicate
        };
    elided || canonical
}

/// A direct assignment may read a signed decimal integer constant from elaboration.
/// Other signed expressions remain outside the Rust transition subset.
fn signed_parameter_assignment(expression: &TypedExpression) -> Option<(u64, u64)> {
    let (constant, extend) = match (expression.kind.as_str(), expression.operands.as_slice()) {
        ("constant", []) => (expression, false),
        ("assignment_resize", [constant])
            if expression.value == "assignment" && !expression.is_signed =>
        {
            (constant, true)
        }
        _ => return None,
    };
    if !(1..=64).contains(&expression.width)
        || constant.kind != "constant"
        || constant.width != 32
        || !constant.is_signed
        || !constant.operands.is_empty()
    {
        return None;
    }
    let value: i32 = constant.value.parse().ok()?;
    Some((
        if extend {
            value as i64 as u64
        } else {
            value as u32 as u64
        },
        expression.width,
    ))
}

fn encode_expression(
    expression: &TypedExpression,
    frame: &[BoolValue],
    signals: &HashMap<&str, SignalLayout>,
    builder: &mut CnfBuilder,
) -> Result<Vec<BoolValue>, BmcError> {
    encode_expression_inner(expression, frame, signals, builder, None)
}

fn encode_product_expression(
    expression: &TypedExpression,
    frame: &[BoolValue],
    signals: &HashMap<&str, SignalLayout>,
    builder: &mut CnfBuilder,
    constants: &mut ProductConstantCache,
) -> Result<Vec<BoolValue>, BmcError> {
    encode_expression_inner(expression, frame, signals, builder, Some(constants))
}

fn encode_expression_inner(
    expression: &TypedExpression,
    frame: &[BoolValue],
    signals: &HashMap<&str, SignalLayout>,
    builder: &mut CnfBuilder,
    mut product_constants: Option<&mut ProductConstantCache>,
) -> Result<Vec<BoolValue>, BmcError> {
    if !(1..=64).contains(&expression.width) || expression.is_signed {
        return Err(BmcError::new(
            "Rust BMC expression must be unsigned and 1 through 64 bits",
        ));
    }
    match expression.kind.as_str() {
        "signal" | "history_ref" => {
            let layout = *signals
                .get(expression.value.as_str())
                .ok_or_else(|| BmcError::new(format!("unknown signal '{}'", expression.value)))?;
            if layout.width != expression.width as usize {
                return Err(BmcError::new(
                    "signal expression width does not match its declaration",
                ));
            }
            Ok(frame[layout.offset..layout.offset + layout.width].to_vec())
        }
        "literal" | "constant" => {
            let value = parse_packed_literal(&expression.value, expression.width)?;
            let mut bits = Vec::with_capacity(expression.width as usize);
            for bit in 0..expression.width {
                let value = ((value >> bit) & 1) != 0;
                bits.push(if let Some(constants) = product_constants.as_deref_mut() {
                    BoolValue::Literal(constants.literal(builder, value)?)
                } else {
                    BoolValue::Constant(value)
                });
            }
            Ok(bits)
        }
        "concatenation" => {
            let mut bits = Vec::with_capacity(expression.width as usize);
            for operand in expression.operands.iter().rev() {
                let operand_bits = encode_expression_inner(
                    operand,
                    frame,
                    signals,
                    builder,
                    product_constants.as_deref_mut(),
                )?;
                bits.extend(operand_bits);
            }
            if bits.len() != expression.width as usize {
                return Err(BmcError::new(
                    "product concatenation width does not match its operands",
                ));
            }
            Ok(bits)
        }
        "select" if expression.operands.len() == 2 => {
            let base = encode_expression_inner(
                &expression.operands[0],
                frame,
                signals,
                builder,
                product_constants.as_deref_mut(),
            )?;
            let offset = &expression.operands[1];
            let offset = if offset.kind == "constant" {
                offset.value.parse::<usize>().map_err(|_| {
                    BmcError::new("packed select offset is not a nonnegative integer")
                })?
            } else {
                return Err(BmcError::new(
                    "variable packed select offsets are outside the Rust BMC subset",
                ));
            };
            let end = offset
                .checked_add(expression.width as usize)
                .filter(|end| *end <= base.len())
                .ok_or_else(|| BmcError::new("packed select extends beyond its base"))?;
            Ok(base[offset..end].to_vec())
        }
        "casez_match"
            if expression.value == "masked-equality"
                && expression.width == 1
                && expression.operands.len() == 3 =>
        {
            let selector = encode_expression_inner(
                &expression.operands[0],
                frame,
                signals,
                builder,
                product_constants.as_deref_mut(),
            )?;
            let pattern = encode_expression_inner(
                &expression.operands[1],
                frame,
                signals,
                builder,
                product_constants.as_deref_mut(),
            )?;
            let mask = encode_expression_inner(
                &expression.operands[2],
                frame,
                signals,
                builder,
                product_constants.as_deref_mut(),
            )?;
            if selector.is_empty()
                || selector.len() != pattern.len()
                || selector.len() != mask.len()
            {
                return Err(BmcError::new(
                    "casez selector, pattern, and mask widths must match",
                ));
            }
            if let Some(constants) = product_constants {
                let mut constrained_bits = Vec::with_capacity(selector.len());
                for ((selector_bit, pattern_bit), mask_bit) in
                    selector.into_iter().zip(pattern).zip(mask)
                {
                    let equal =
                        product_make_xor(builder, selector_bit, pattern_bit, constants)?.invert();
                    constrained_bits.push(product_make_or(
                        builder,
                        mask_bit.invert(),
                        equal,
                        constants,
                    )?);
                }
                let mut matched = BoolValue::Literal(constants.literal(builder, true)?);
                for bit in constrained_bits {
                    matched = product_make_and(builder, matched, bit, constants)?;
                }
                return Ok(vec![matched]);
            }
            let mut matched = BoolValue::Constant(true);
            for ((selector_bit, pattern_bit), mask_bit) in
                selector.into_iter().zip(pattern).zip(mask)
            {
                let equal = make_xor(builder, selector_bit, pattern_bit)?.invert();
                let constrained = make_or(builder, mask_bit.invert(), equal)?;
                matched = make_and(builder, matched, constrained)?;
            }
            Ok(vec![matched])
        }
        "unary" if expression.operands.len() == 1 => {
            let operand = encode_expression_inner(
                &expression.operands[0],
                frame,
                signals,
                builder,
                product_constants.as_deref_mut(),
            )?;
            match expression.value.as_str() {
                "!" if expression.width == 1 => {
                    let truth = if let Some(constants) = product_constants.as_deref_mut() {
                        product_truth_bits(builder, &operand, constants)?
                    } else {
                        truth_bits(builder, &operand)?
                    };
                    Ok(vec![truth.invert()])
                }
                "~" if operand.len() == expression.width as usize => {
                    Ok(operand.into_iter().map(BoolValue::invert).collect())
                }
                "+" => resize_unsigned(operand, expression.width as usize),
                "&" | "|" | "^" if expression.width == 1 => {
                    Ok(vec![reduce_bits(builder, &operand, &expression.value)?])
                }
                _ => Err(BmcError::new(format!(
                    "unary operator '{}' is outside the packed Rust BMC subset",
                    expression.value
                ))),
            }
        }
        "binary" if expression.operands.len() == 2 => {
            let left = encode_expression_inner(
                &expression.operands[0],
                frame,
                signals,
                builder,
                product_constants.as_deref_mut(),
            )?;
            if is_shift_operator(&expression.value) {
                let Some(amount) = shift_count(expression)? else {
                    let right = encode_expression_inner(
                        &expression.operands[1],
                        frame,
                        signals,
                        builder,
                        product_constants.as_deref_mut(),
                    )?;
                    return encode_runtime_shift(
                        left,
                        &right,
                        expression.value.starts_with('<'),
                        builder,
                        product_constants,
                    );
                };
                let offset = amount.min(left.len() as u64) as usize;
                let fill = if let Some(constants) = product_constants.as_deref_mut() {
                    // Preserve reference literal allocation order, including
                    // the encoded distance and its zero-fill literal.
                    let mut amount = expression.operands[1].clone();
                    amount.is_signed = false;
                    encode_expression_inner(&amount, frame, signals, builder, Some(constants))?;
                    BoolValue::Literal(constants.literal(builder, false)?)
                } else {
                    BoolValue::Constant(false)
                };
                return Ok((0..left.len())
                    .map(|bit| {
                        let source = if expression.value.starts_with('<') {
                            bit.checked_sub(offset)
                        } else {
                            Some(bit + offset)
                        };
                        source
                            .and_then(|source| left.get(source).copied())
                            .unwrap_or(fill)
                    })
                    .collect());
            }
            let right = encode_expression_inner(
                &expression.operands[1],
                frame,
                signals,
                builder,
                product_constants.as_deref_mut(),
            )?;
            match expression.value.as_str() {
                "&" | "|" | "^" | "~^" | "^~"
                    if left.len() == right.len() && left.len() == expression.width as usize =>
                {
                    if let Some(constants) = product_constants {
                        // The reference creates a zero-fill literal even when
                        // both operands already match the result width.
                        constants.literal(builder, false)?;
                        return left
                            .into_iter()
                            .zip(right)
                            .map(|(a, b)| match expression.value.as_str() {
                                "&" => product_make_and(builder, a, b, constants),
                                "|" => product_make_or(builder, a, b, constants),
                                "^" => product_make_xor(builder, a, b, constants),
                                _ => product_make_xor(builder, a, b, constants)
                                    .map(BoolValue::invert),
                            })
                            .collect();
                    }
                    let values = left
                        .into_iter()
                        .zip(right)
                        .map(|(a, b)| match expression.value.as_str() {
                            "&" => make_and(builder, a, b),
                            "|" => make_or(builder, a, b),
                            "^" => make_xor(builder, a, b),
                            "~^" | "^~" => make_xor(builder, a, b).map(BoolValue::invert),
                            _ => unreachable!(),
                        })
                        .collect::<Result<Vec<_>, _>>()?;
                    Ok(values)
                }
                "&&" | "||" if expression.width == 1 => {
                    if let Some(constants) = product_constants {
                        let a = product_truth_bits(builder, &left, constants)?;
                        let b = product_truth_bits(builder, &right, constants)?;
                        return Ok(vec![if expression.value == "&&" {
                            product_make_and(builder, a, b, constants)?
                        } else {
                            product_make_or(builder, a, b, constants)?
                        }]);
                    }
                    let a = truth_bits(builder, &left)?;
                    let b = truth_bits(builder, &right)?;
                    Ok(vec![if expression.value == "&&" {
                        make_and(builder, a, b)?
                    } else {
                        make_or(builder, a, b)?
                    }])
                }
                "==" | "!=" | "<" | "<=" | ">" | ">=" if expression.width == 1 => {
                    let comparison = if let Some(constants) = product_constants.as_deref_mut() {
                        compare_product_vectors(
                            builder,
                            &left,
                            &right,
                            &expression.value,
                            constants,
                        )?
                    } else if left.len() == right.len() {
                        compare_vectors(builder, &left, &right, &expression.value)?
                    } else {
                        return Err(BmcError::new(
                            "comparison operands have unsupported packed widths",
                        ));
                    };
                    Ok(vec![comparison])
                }
                "+" | "-"
                    if left.len() == right.len() && left.len() == expression.width as usize =>
                {
                    let subtract = expression.value == "-";
                    if let Some(constants) = product_constants {
                        product_add_vectors(builder, &left, &right, subtract, constants)
                    } else {
                        add_vectors(builder, &left, &right, subtract)
                    }
                }
                "**" if replay::packed_power_operands(expression).is_some() => {
                    encode_packed_power(builder, left, &right)
                }
                "*" if left.len() == right.len() && left.len() == expression.width as usize => {
                    multiply_vectors(builder, &left, &right)
                }
                "/" | "%"
                    if left.len() == right.len() && left.len() == expression.width as usize =>
                {
                    divide_vectors(builder, &left, &right, expression.value == "%")
                }
                _ => Err(BmcError::new(format!(
                    "binary operator '{}' has unsupported packed widths or is outside the Rust BMC subset",
                    expression.value
                ))),
            }
        }
        "conditional" if expression.operands.len() == 3 => {
            let condition = encode_expression_inner(
                &expression.operands[0],
                frame,
                signals,
                builder,
                product_constants.as_deref_mut(),
            )?;
            // Product clauses for condition reduction precede the gates of
            // either branch in the reference encoding.
            let product_select = product_constants
                .as_deref_mut()
                .map(|constants| product_truth_bits(builder, &condition, constants))
                .transpose()?;
            let when_true = encode_expression_inner(
                &expression.operands[1],
                frame,
                signals,
                builder,
                product_constants.as_deref_mut(),
            )?;
            let when_false = encode_expression_inner(
                &expression.operands[2],
                frame,
                signals,
                builder,
                product_constants.as_deref_mut(),
            )?;
            if when_true.len() != expression.width as usize
                || when_false.len() != expression.width as usize
            {
                return Err(BmcError::new(
                    "conditional branch widths do not match the result",
                ));
            }
            if let (Some(constants), Some(select)) = (product_constants, product_select) {
                constants.literal(builder, false)?;
                return when_true
                    .into_iter()
                    .zip(when_false)
                    .map(|(a, b)| product_make_mux(builder, select, a, b, constants))
                    .collect();
            }
            let select = truth_bits(builder, &condition)?;
            when_true
                .into_iter()
                .zip(when_false)
                .map(|(a, b)| make_mux(builder, select, a, b))
                .collect()
        }
        "assignment_resize" if expression.operands.len() == 1 => {
            let value = encode_expression_inner(
                &expression.operands[0],
                frame,
                signals,
                builder,
                product_constants,
            )?;
            resize_unsigned(value, expression.width as usize)
        }
        _ => Err(BmcError::new(format!(
            "T-IR expression kind '{}' is outside the packed Rust BMC subset",
            expression.kind
        ))),
    }
}

fn parse_packed_literal(text: &str, width: u64) -> Result<u64, BmcError> {
    if !(1..=64).contains(&width) {
        return Err(BmcError::new(
            "packed literal width is outside 1 through 64",
        ));
    }
    let mask = width_mask(width as usize);
    let lower = text.to_ascii_lowercase();
    match lower.as_str() {
        "'0" => return Ok(0),
        "'1" => return Ok(mask),
        _ => {}
    }
    let (literal_width, base, digits) = if let Some(apostrophe) = lower.find('\'') {
        let literal_width = lower[..apostrophe]
            .parse::<u64>()
            .map_err(|_| BmcError::new("malformed packed literal width"))?;
        let radix = &lower[apostrophe + 1..];
        if radix.starts_with('s') {
            return Err(BmcError::new(
                "signed packed literals are outside the Rust BMC subset",
            ));
        }
        let Some(&base) = radix.as_bytes().first() else {
            return Err(BmcError::new("missing packed literal base"));
        };
        let digits = radix
            .get(1..)
            .ok_or_else(|| BmcError::new("malformed packed literal digits"))?;
        let base = match base {
            b'b' => 2,
            b'o' => 8,
            b'd' => 10,
            b'h' => 16,
            _ => return Err(BmcError::new("unsupported packed literal base")),
        };
        (literal_width, base, digits)
    } else {
        (width, 10, lower.as_str())
    };
    if literal_width != width {
        return Err(BmcError::new(
            "packed literal width does not match its T-IR type",
        ));
    }
    let digits = digits.replace('_', "");
    let value = PackedValue::parse_unsigned(width as usize, &digits, base)
        .and_then(|value| value.to_uint64())
        .map_err(|error| BmcError::new(format!("unsupported two-state literal: {error}")))?;
    Ok(value & mask)
}

fn is_shift_operator(operator: &str) -> bool {
    matches!(operator, "<<" | ">>" | "<<<" | ">>>")
}

/// A direct unsigned signal selects a runtime distance; literals use fixed wiring.
fn shift_count(expression: &TypedExpression) -> Result<Option<u64>, BmcError> {
    let [base, count] = expression.operands.as_slice() else {
        return Err(BmcError::new("shift requires two operands"));
    };
    if base.is_signed
        || expression.is_signed
        || base.width != expression.width
        || !(1..=64).contains(&count.width)
        || !count.operands.is_empty()
    {
        return Err(BmcError::new("unsupported Rust packed shift"));
    }
    if count.kind == "signal" && !count.is_signed {
        return Ok(None);
    }
    if !matches!(count.kind.as_str(), "literal" | "constant") {
        return Err(BmcError::new("unsupported Rust shift distance"));
    }
    let value = parse_packed_literal(&count.value, count.width)?;
    if count.is_signed && value >> (count.width - 1) != 0 {
        return Err(BmcError::new(
            "negative constant shift distances are unsupported",
        ));
    }
    Ok(Some(value))
}

fn encode_runtime_shift(
    mut result: Vec<BoolValue>,
    count: &[BoolValue],
    left_shift: bool,
    builder: &mut CnfBuilder,
    mut constants: Option<&mut ProductConstantCache>,
) -> Result<Vec<BoolValue>, BmcError> {
    let fill = match constants.as_deref_mut() {
        Some(cache) => BoolValue::Literal(cache.literal(builder, false)?),
        None => BoolValue::Constant(false),
    };
    let width = result.len();
    // Visit lanes in the direction that preserves the previous stage's source.
    let stages = (0..count.len())
        .take_while(|&stage| (1u64 << stage) < width as u64)
        .count();
    let mut mux = |builder: &mut CnfBuilder, select, high, low| match constants.as_deref_mut() {
        Some(cache) => product_make_mux(builder, select, high, low, cache),
        None => make_mux(builder, select, high, low),
    };
    for (stage, &select) in count[..stages].iter().enumerate() {
        let distance = 1 << stage;
        for lane in 0..width {
            let (bit, source) = if left_shift {
                let bit = width - 1 - lane;
                (bit, bit.checked_sub(distance))
            } else {
                (lane, Some(lane + distance))
            };
            let shifted = source
                .and_then(|source| result.get(source).copied())
                .unwrap_or(fill);
            result[bit] = mux(builder, select, shifted, result[bit])?;
        }
    }
    if let Some((&first, remaining)) = count[stages..].split_first() {
        let overflow =
            remaining
                .iter()
                .try_fold(first, |overflow, &bit| match constants.as_deref_mut() {
                    Some(cache) => product_make_or(builder, overflow, bit, cache),
                    None => make_or(builder, overflow, bit),
                })?;
        for bit in &mut result {
            *bit = match constants.as_deref_mut() {
                Some(cache) => product_make_mux(builder, overflow, fill, *bit, cache)?,
                None => make_mux(builder, overflow, fill, *bit)?,
            };
        }
    }
    Ok(result)
}

fn evaluate_expression(
    expression: &TypedExpression,
    frame: &[u64],
    signals: &HashMap<&str, usize>,
) -> Result<u64, BmcError> {
    let mask = width_mask(expression.width as usize);
    match expression.kind.as_str() {
        "signal" | "history_ref" => signals
            .get(expression.value.as_str())
            .map(|index| frame[*index] & mask)
            .ok_or_else(|| BmcError::new(format!("unknown signal '{}'", expression.value))),
        "literal" | "constant" => parse_packed_literal(&expression.value, expression.width),
        "select" if expression.operands.len() == 2 => {
            let base = evaluate_expression(&expression.operands[0], frame, signals)?;
            let offset = &expression.operands[1];
            if offset.kind != "constant" {
                return Err(BmcError::new(
                    "variable packed select offsets are outside the Rust replay subset",
                ));
            }
            let offset = offset
                .value
                .parse::<usize>()
                .map_err(|_| BmcError::new("packed select offset is malformed"))?;
            let end = offset
                .checked_add(expression.width as usize)
                .filter(|end| *end <= 64)
                .ok_or_else(|| BmcError::new("packed select extends beyond its base"))?;
            if end > expression.operands[0].width as usize {
                return Err(BmcError::new("packed select extends beyond its base"));
            }
            Ok((base >> offset) & mask)
        }
        "casez_match"
            if expression.value == "masked-equality"
                && expression.width == 1
                && expression.operands.len() == 3 =>
        {
            let selector_width = expression.operands[0].width;
            if !(1..=64).contains(&selector_width)
                || expression.operands[1].width != selector_width
                || expression.operands[2].width != selector_width
            {
                return Err(BmcError::new(
                    "casez selector, pattern, and mask widths must match",
                ));
            }
            let selector = evaluate_expression(&expression.operands[0], frame, signals)?;
            let pattern = evaluate_expression(&expression.operands[1], frame, signals)?;
            let mask = evaluate_expression(&expression.operands[2], frame, signals)?;
            Ok(u64::from(((selector ^ pattern) & mask) == 0))
        }
        "unary" if expression.operands.len() == 1 => {
            let operand = evaluate_expression(&expression.operands[0], frame, signals)?;
            match expression.value.as_str() {
                "!" => Ok(u64::from(operand == 0)),
                "~" => Ok(!operand & mask),
                "+" => Ok(operand & mask),
                "&" => Ok(u64::from(operand == mask)),
                "|" => Ok(u64::from(operand != 0)),
                "^" => Ok(u64::from((operand & mask).count_ones() % 2 == 1)),
                _ => Err(BmcError::new(
                    "unsupported unary operator in counterexample replay",
                )),
            }
        }
        "binary" if expression.operands.len() == 2 => {
            let left = evaluate_expression(&expression.operands[0], frame, signals)?;
            if is_shift_operator(&expression.value) {
                let amount = match shift_count(expression)? {
                    Some(amount) => amount,
                    None => evaluate_expression(&expression.operands[1], frame, signals)?,
                };
                let amount = amount.min(64) as u32;
                return Ok(if expression.value.starts_with('<') {
                    left.checked_shl(amount).unwrap_or(0) & mask
                } else {
                    left.checked_shr(amount).unwrap_or(0)
                });
            }
            let right = evaluate_expression(&expression.operands[1], frame, signals)?;
            match expression.value.as_str() {
                "&&" => Ok(u64::from(left != 0 && right != 0)),
                "||" => Ok(u64::from(left != 0 || right != 0)),
                "&" => Ok(left & right & mask),
                "|" => Ok((left | right) & mask),
                "^" => Ok((left ^ right) & mask),
                "~^" | "^~" => Ok(!(left ^ right) & mask),
                "==" => Ok(u64::from(left == right)),
                "!=" => Ok(u64::from(left != right)),
                "<" => Ok(u64::from(left < right)),
                "<=" => Ok(u64::from(left <= right)),
                ">" => Ok(u64::from(left > right)),
                ">=" => Ok(u64::from(left >= right)),
                "+" => Ok(left.wrapping_add(right) & mask),
                "-" => Ok(left.wrapping_sub(right) & mask),
                "*" => Ok(left.wrapping_mul(right) & mask),
                "**" if replay::packed_power_operands(expression).is_some() => {
                    Ok(left.wrapping_pow(right as u32) & mask)
                }
                "/" => Ok(left.checked_div(right).unwrap_or(mask)),
                "%" => Ok(left.checked_rem(right).unwrap_or(left & mask)),
                _ => Err(BmcError::new(
                    "unsupported binary operator in counterexample replay",
                )),
            }
        }
        "conditional" if expression.operands.len() == 3 => {
            let condition = evaluate_expression(&expression.operands[0], frame, signals)? != 0;
            Ok(evaluate_expression(
                &expression.operands[if condition { 1 } else { 2 }],
                frame,
                signals,
            )? & mask)
        }
        "assignment_resize" if expression.operands.len() == 1 => {
            Ok(evaluate_expression(&expression.operands[0], frame, signals)? & mask)
        }
        _ => Err(BmcError::new(
            "unsupported T-IR expression during counterexample replay",
        )),
    }
}

fn width_mask(width: usize) -> u64 {
    if width >= 64 {
        u64::MAX
    } else if width == 0 {
        0
    } else {
        (1_u64 << width) - 1
    }
}

fn resize_unsigned(mut value: Vec<BoolValue>, width: usize) -> Result<Vec<BoolValue>, BmcError> {
    if width == 0 || width > 64 {
        return Err(BmcError::new(
            "packed expression width is outside 1 through 64",
        ));
    }
    value.truncate(width);
    value.resize(width, BoolValue::Constant(false));
    Ok(value)
}

fn truth_bits(builder: &mut CnfBuilder, value: &[BoolValue]) -> Result<BoolValue, BmcError> {
    let mut truth = BoolValue::Constant(false);
    for bit in value {
        truth = make_or(builder, truth, *bit)?;
    }
    Ok(truth)
}

fn product_truth_bits(
    builder: &mut CnfBuilder,
    value: &[BoolValue],
    constants: &mut ProductConstantCache,
) -> Result<BoolValue, BmcError> {
    let mut truth = BoolValue::Literal(constants.literal(builder, false)?);
    for bit in value {
        truth = product_make_or(builder, truth, *bit, constants)?;
    }
    Ok(truth)
}

fn reduce_bits(
    builder: &mut CnfBuilder,
    value: &[BoolValue],
    operator: &str,
) -> Result<BoolValue, BmcError> {
    match operator {
        "&" => {
            let mut result = BoolValue::Constant(true);
            for bit in value {
                result = make_and(builder, result, *bit)?;
            }
            Ok(result)
        }
        "|" => truth_bits(builder, value),
        "^" => {
            let mut result = BoolValue::Constant(false);
            for bit in value {
                result = make_xor(builder, result, *bit)?;
            }
            Ok(result)
        }
        _ => Err(BmcError::new("unsupported packed reduction operator")),
    }
}

fn compare_vectors(
    builder: &mut CnfBuilder,
    left: &[BoolValue],
    right: &[BoolValue],
    operator: &str,
) -> Result<BoolValue, BmcError> {
    let equal = {
        let mut result = BoolValue::Constant(true);
        for (a, b) in left.iter().zip(right) {
            let same = make_xor(builder, *a, *b)?.invert();
            result = make_and(builder, result, same)?;
        }
        result
    };
    let less_than = |a: &[BoolValue], b: &[BoolValue], builder: &mut CnfBuilder| {
        let mut less = BoolValue::Constant(false);
        let mut equal_prefix = BoolValue::Constant(true);
        for (a_bit, b_bit) in a.iter().zip(b).rev() {
            let differing_less = make_and(builder, a_bit.invert(), *b_bit)?;
            let selected_less = make_and(builder, equal_prefix, differing_less)?;
            less = make_or(builder, less, selected_less)?;
            let same_bit = make_xor(builder, *a_bit, *b_bit)?.invert();
            equal_prefix = make_and(builder, equal_prefix, same_bit)?;
        }
        Ok::<_, BmcError>(less)
    };
    match operator {
        "==" => Ok(equal),
        "!=" => Ok(equal.invert()),
        "<" => less_than(left, right, builder),
        "<=" => {
            let less = less_than(left, right, builder)?;
            make_or(builder, less, equal)
        }
        ">" => less_than(right, left, builder),
        ">=" => {
            let greater = less_than(right, left, builder)?;
            make_or(builder, greater, equal)
        }
        _ => Err(BmcError::new("unsupported comparison operator")),
    }
}

/// Product PDR must reproduce the reference bit-blaster's non-compact
/// comparator construction, including its shared zero-extension literal,
/// explicit equality gates, and gate order. The diagnostic encoder above may
/// simplify these operations because it does not emit reference certificates.
fn compare_product_vectors(
    builder: &mut CnfBuilder,
    left: &[BoolValue],
    right: &[BoolValue],
    operator: &str,
    constants: &mut ProductConstantCache,
) -> Result<BoolValue, BmcError> {
    if left.is_empty() || right.is_empty() {
        return Err(BmcError::new(
            "product comparison operands must have nonzero widths",
        ));
    }

    // C++ calls extend_bits() on both operands. The shared fill literal is
    // allocated even when neither operand needs extension; its allocation
    // order is part of the saved DIMACS identity.
    let zero_fill = constants.literal(builder, false)?;
    let comparison_width = left.len().max(right.len());
    let mut left = left.to_vec();
    let mut right = right.to_vec();
    left.resize(comparison_width, BoolValue::Literal(zero_fill));
    right.resize(comparison_width, BoolValue::Literal(zero_fill));

    let mut equal = || -> Result<BoolValue, BmcError> {
        let mut equal_bits = Vec::with_capacity(left.len());
        for (left_bit, right_bit) in left.iter().zip(&right) {
            equal_bits.push(product_make_xor(builder, *left_bit, *right_bit, constants)?.invert());
        }
        let mut result = BoolValue::Literal(constants.literal(builder, true)?);
        for bit in equal_bits {
            result = product_make_and(builder, result, bit, constants)?;
        }
        Ok(result)
    };

    let less_than = |a: &[BoolValue],
                     b: &[BoolValue],
                     builder: &mut CnfBuilder,
                     constants: &mut ProductConstantCache|
     -> Result<BoolValue, BmcError> {
        let mut less = BoolValue::Literal(constants.literal(builder, false)?);
        let mut equal_prefix = BoolValue::Literal(constants.literal(builder, true)?);
        for index in (0..a.len()).rev() {
            let left_less = product_make_and(builder, a[index].invert(), b[index], constants)?;
            let this_bit_less = product_make_and(builder, equal_prefix, left_less, constants)?;
            less = product_make_or(builder, less, this_bit_less, constants)?;
            let same = product_make_xor(builder, a[index], b[index], constants)?.invert();
            equal_prefix = product_make_and(builder, equal_prefix, same, constants)?;
        }
        Ok(less)
    };

    match operator {
        "==" => equal(),
        "!=" => Ok(equal()?.invert()),
        "<" | "<=" | ">" | ">=" => {
            let less = less_than(&left, &right, builder, constants)?;
            let greater = less_than(&right, &left, builder, constants)?;
            let same = product_make_xor(builder, less, greater, constants)?.invert();
            match operator {
                "<" => Ok(less),
                "<=" => product_make_or(builder, less, same, constants),
                ">" => Ok(greater),
                ">=" => product_make_or(builder, greater, same, constants),
                _ => unreachable!(),
            }
        }
        _ => Err(BmcError::new("unsupported product comparison operator")),
    }
}

fn product_literal(
    builder: &mut CnfBuilder,
    value: BoolValue,
    constants: &mut ProductConstantCache,
) -> Result<Literal, BmcError> {
    match value {
        BoolValue::Literal(literal) => Ok(literal),
        BoolValue::Constant(value) => constants.literal(builder, value),
    }
}

fn product_make_and(
    builder: &mut CnfBuilder,
    left: BoolValue,
    right: BoolValue,
    constants: &mut ProductConstantCache,
) -> Result<BoolValue, BmcError> {
    let left = product_literal(builder, left, constants)?;
    let right = product_literal(builder, right, constants)?;
    let output = builder.new_variable()?;
    builder.add_clause(&[-output, left])?;
    builder.add_clause(&[-output, right])?;
    builder.add_clause(&[output, -left, -right])?;
    Ok(BoolValue::Literal(output))
}

fn product_make_or(
    builder: &mut CnfBuilder,
    left: BoolValue,
    right: BoolValue,
    constants: &mut ProductConstantCache,
) -> Result<BoolValue, BmcError> {
    let left = product_literal(builder, left, constants)?;
    let right = product_literal(builder, right, constants)?;
    let output = builder.new_variable()?;
    builder.add_clause(&[-left, output])?;
    builder.add_clause(&[-right, output])?;
    builder.add_clause(&[left, right, -output])?;
    Ok(BoolValue::Literal(output))
}

fn product_make_xor(
    builder: &mut CnfBuilder,
    left: BoolValue,
    right: BoolValue,
    constants: &mut ProductConstantCache,
) -> Result<BoolValue, BmcError> {
    let left = product_literal(builder, left, constants)?;
    let right = product_literal(builder, right, constants)?;
    let output = builder.new_variable()?;
    builder.add_clause(&[left, right, -output])?;
    builder.add_clause(&[-left, -right, -output])?;
    builder.add_clause(&[-left, right, output])?;
    builder.add_clause(&[left, -right, output])?;
    Ok(BoolValue::Literal(output))
}

fn product_make_mux(
    builder: &mut CnfBuilder,
    select: BoolValue,
    when_true: BoolValue,
    when_false: BoolValue,
    constants: &mut ProductConstantCache,
) -> Result<BoolValue, BmcError> {
    let select = product_literal(builder, select, constants)?;
    let when_true = product_literal(builder, when_true, constants)?;
    let when_false = product_literal(builder, when_false, constants)?;
    let output = builder.new_variable()?;
    builder.add_clause(&[-select, -when_true, output])?;
    builder.add_clause(&[-select, when_true, -output])?;
    builder.add_clause(&[select, -when_false, output])?;
    builder.add_clause(&[select, when_false, -output])?;
    Ok(BoolValue::Literal(output))
}

fn product_add_vectors(
    builder: &mut CnfBuilder,
    left: &[BoolValue],
    right: &[BoolValue],
    subtract: bool,
    constants: &mut ProductConstantCache,
) -> Result<Vec<BoolValue>, BmcError> {
    // The reference allocates the extension fill before the initial carry.
    constants.literal(builder, false)?;
    let mut carry = BoolValue::Literal(constants.literal(builder, subtract)?);
    let mut result = Vec::with_capacity(left.len());
    for (&a, &source_b) in left.iter().zip(right) {
        let b = if subtract {
            source_b.invert()
        } else {
            source_b
        };
        let propagate = product_make_xor(builder, a, b, constants)?;
        result.push(product_make_xor(builder, propagate, carry, constants)?);
        // Match the gate order of the frozen C++ product encoder.
        let propagated = product_make_and(builder, propagate, carry, constants)?;
        let generated = product_make_and(builder, a, b, constants)?;
        carry = product_make_or(builder, generated, propagated, constants)?;
    }
    Ok(result)
}

fn add_vectors(
    builder: &mut CnfBuilder,
    left: &[BoolValue],
    right: &[BoolValue],
    subtract: bool,
) -> Result<Vec<BoolValue>, BmcError> {
    if left.len() != right.len() || left.is_empty() {
        return Err(BmcError::new("arithmetic operands have mismatched widths"));
    }
    let mut carry = BoolValue::Constant(subtract);
    let mut result = Vec::with_capacity(left.len());
    for (a, right_bit) in left.iter().zip(right) {
        let b = if subtract {
            right_bit.invert()
        } else {
            *right_bit
        };
        let propagate = make_xor(builder, *a, b)?;
        result.push(make_xor(builder, propagate, carry)?);
        let generate = make_and(builder, *a, b)?;
        let propagated_carry = make_and(builder, propagate, carry)?;
        carry = make_or(builder, generate, propagated_carry)?;
    }
    Ok(result)
}

fn encode_packed_power(
    builder: &mut CnfBuilder,
    mut factor: Vec<BoolValue>,
    exponent: &[BoolValue],
) -> Result<Vec<BoolValue>, BmcError> {
    let mut result = vec![BoolValue::Constant(false); factor.len()];
    result[0] = BoolValue::Constant(true);
    for (index, &enable) in exponent.iter().enumerate() {
        if enable != BoolValue::Constant(false) {
            let multiplied = multiply_vectors(builder, &result, &factor)?;
            for (bit, product) in result.iter_mut().zip(multiplied) {
                *bit = make_mux(builder, enable, product, *bit)?;
            }
        }
        if index + 1 < exponent.len() {
            factor = multiply_vectors(builder, &factor, &factor)?;
        }
    }
    Ok(result)
}

fn multiply_vectors(
    builder: &mut CnfBuilder,
    left: &[BoolValue],
    right: &[BoolValue],
) -> Result<Vec<BoolValue>, BmcError> {
    if left.len() != right.len() || left.is_empty() {
        return Err(BmcError::new(
            "multiplication operands have mismatched widths",
        ));
    }
    let width = left.len();
    let mut columns = vec![Vec::new(); width];
    for (left_index, left_bit) in left.iter().copied().enumerate() {
        for (right_index, right_bit) in right.iter().copied().take(width - left_index).enumerate() {
            let partial = match (left_bit, right_bit) {
                (BoolValue::Constant(false), _) | (_, BoolValue::Constant(false)) => {
                    BoolValue::Constant(false)
                }
                (BoolValue::Constant(true), value) | (value, BoolValue::Constant(true)) => value,
                (BoolValue::Literal(_), BoolValue::Literal(_)) => {
                    make_and(builder, left_bit, right_bit)?
                }
            };
            columns[left_index + right_index].push(partial);
        }
    }

    // Truncate modulo 2^width. Compress partial-product columns before one final carry pass.
    let mut first = vec![BoolValue::Constant(false); width];
    let mut second = first.clone();
    for bit in 0..width {
        let mut column = std::mem::take(&mut columns[bit]);
        let mut next = 0;
        while next + 2 < column.len() {
            let a = column[next];
            let b = column[next + 1];
            let c = column[next + 2];
            next += 3;
            let parity = make_xor(builder, a, b)?;
            column.push(make_xor(builder, parity, c)?);
            if bit + 1 < width {
                let ab = make_and(builder, a, b)?;
                let pc = make_and(builder, parity, c)?;
                columns[bit + 1].push(make_or(builder, ab, pc)?);
            }
        }
        if next < column.len() {
            first[bit] = column[next];
            next += 1;
        }
        if next < column.len() {
            second[bit] = column[next];
        }
    }
    add_vectors(builder, &first, &second, false)
}

fn divide_vectors(
    builder: &mut CnfBuilder,
    dividend: &[BoolValue],
    divisor: &[BoolValue],
    remainder: bool,
) -> Result<Vec<BoolValue>, BmcError> {
    if dividend.len() != divisor.len() || dividend.is_empty() {
        return Err(BmcError::new("division operands have mismatched widths"));
    }
    let width = dividend.len();
    let mut rest = vec![BoolValue::Constant(false); width];
    let mut quotient = vec![BoolValue::Constant(false); width];
    for bit in (0..width).rev() {
        for index in (1..width).rev() {
            rest[index] = rest[index - 1];
        }
        rest[0] = dividend[bit];
        let less = unsigned_less_than(builder, &rest, divisor)?;
        let subtract = less.invert();
        quotient[bit] = subtract;
        let difference = add_vectors(builder, &rest, divisor, true)?;
        for (lane, diff_bit) in rest.iter_mut().zip(difference) {
            *lane = make_mux(builder, subtract, diff_bit, *lane)?;
        }
    }
    Ok(if remainder { rest } else { quotient })
}

fn unsigned_less_than(
    builder: &mut CnfBuilder,
    left: &[BoolValue],
    right: &[BoolValue],
) -> Result<BoolValue, BmcError> {
    if left.len() != right.len() || left.is_empty() {
        return Err(BmcError::new("comparison operands have mismatched widths"));
    }
    let mut less = BoolValue::Constant(false);
    let mut equal_prefix = BoolValue::Constant(true);
    for (a_bit, b_bit) in left.iter().zip(right).rev() {
        let differing_less = make_and(builder, a_bit.invert(), *b_bit)?;
        let selected_less = make_and(builder, equal_prefix, differing_less)?;
        less = make_or(builder, less, selected_less)?;
        let same_bit = make_xor(builder, *a_bit, *b_bit)?.invert();
        equal_prefix = make_and(builder, equal_prefix, same_bit)?;
    }
    Ok(less)
}

fn add_unit(builder: &mut CnfBuilder, value: BoolValue, expected: bool) -> Result<(), BmcError> {
    match value {
        BoolValue::Constant(actual) if actual != expected => {
            builder.add_clause(&[]).map_err(Into::into)
        }
        BoolValue::Constant(_) => Ok(()),
        BoolValue::Literal(literal) => builder
            .add_clause(&[if expected { literal } else { -literal }])
            .map_err(Into::into),
    }
}

fn equate(builder: &mut CnfBuilder, left: BoolValue, right: BoolValue) -> Result<(), BmcError> {
    match (left, right) {
        (BoolValue::Constant(a), BoolValue::Constant(b)) => {
            if a == b {
                Ok(())
            } else {
                builder.add_clause(&[]).map_err(Into::into)
            }
        }
        (BoolValue::Literal(literal), BoolValue::Constant(value))
        | (BoolValue::Constant(value), BoolValue::Literal(literal)) => builder
            .add_clause(&[if value { literal } else { -literal }])
            .map_err(Into::into),
        (BoolValue::Literal(left), BoolValue::Literal(right)) if left == right => Ok(()),
        (BoolValue::Literal(left), BoolValue::Literal(right)) if left == -right => {
            builder.add_clause(&[]).map_err(Into::into)
        }
        (BoolValue::Literal(left), BoolValue::Literal(right)) => {
            builder.add_clause(&[-left, right])?;
            builder.add_clause(&[left, -right])?;
            Ok(())
        }
    }
}

fn equate_vector(
    builder: &mut CnfBuilder,
    left: &[BoolValue],
    right: &[BoolValue],
) -> Result<(), BmcError> {
    if left.len() != right.len() {
        return Err(BmcError::new(
            "equation target and expression widths differ",
        ));
    }
    for (left_bit, right_bit) in left.iter().zip(right) {
        equate(builder, *left_bit, *right_bit)?;
    }
    Ok(())
}

fn make_and(
    builder: &mut CnfBuilder,
    left: BoolValue,
    right: BoolValue,
) -> Result<BoolValue, BmcError> {
    match (left, right) {
        (BoolValue::Constant(false), _) | (_, BoolValue::Constant(false)) => {
            Ok(BoolValue::Constant(false))
        }
        (BoolValue::Constant(true), value) | (value, BoolValue::Constant(true)) => Ok(value),
        (BoolValue::Literal(a), BoolValue::Literal(b)) if a == b => Ok(BoolValue::Literal(a)),
        (BoolValue::Literal(a), BoolValue::Literal(b)) if a == -b => Ok(BoolValue::Constant(false)),
        (BoolValue::Literal(a), BoolValue::Literal(b)) => {
            let output = builder.new_variable()?;
            builder.add_clause(&[-output, a])?;
            builder.add_clause(&[-output, b])?;
            builder.add_clause(&[output, -a, -b])?;
            Ok(BoolValue::Literal(output))
        }
    }
}

fn make_or(
    builder: &mut CnfBuilder,
    left: BoolValue,
    right: BoolValue,
) -> Result<BoolValue, BmcError> {
    match (left, right) {
        (BoolValue::Constant(true), _) | (_, BoolValue::Constant(true)) => {
            Ok(BoolValue::Constant(true))
        }
        (BoolValue::Constant(false), value) | (value, BoolValue::Constant(false)) => Ok(value),
        (BoolValue::Literal(a), BoolValue::Literal(b)) if a == b => Ok(BoolValue::Literal(a)),
        (BoolValue::Literal(a), BoolValue::Literal(b)) if a == -b => Ok(BoolValue::Constant(true)),
        (BoolValue::Literal(a), BoolValue::Literal(b)) => {
            let output = builder.new_variable()?;
            builder.add_clause(&[output, -a])?;
            builder.add_clause(&[output, -b])?;
            builder.add_clause(&[-output, a, b])?;
            Ok(BoolValue::Literal(output))
        }
    }
}

fn make_xor(
    builder: &mut CnfBuilder,
    left: BoolValue,
    right: BoolValue,
) -> Result<BoolValue, BmcError> {
    match (left, right) {
        (BoolValue::Constant(a), BoolValue::Constant(b)) => Ok(BoolValue::Constant(a ^ b)),
        (BoolValue::Constant(false), value) | (value, BoolValue::Constant(false)) => Ok(value),
        (BoolValue::Constant(true), value) | (value, BoolValue::Constant(true)) => {
            Ok(value.invert())
        }
        (BoolValue::Literal(a), BoolValue::Literal(b)) if a == b => Ok(BoolValue::Constant(false)),
        (BoolValue::Literal(a), BoolValue::Literal(b)) if a == -b => Ok(BoolValue::Constant(true)),
        (BoolValue::Literal(a), BoolValue::Literal(b)) => {
            let output = builder.new_variable()?;
            builder.add_clause(&[-a, -b, -output])?;
            builder.add_clause(&[a, b, -output])?;
            builder.add_clause(&[a, -b, output])?;
            builder.add_clause(&[-a, b, output])?;
            Ok(BoolValue::Literal(output))
        }
    }
}

fn make_mux(
    builder: &mut CnfBuilder,
    select: BoolValue,
    when_true: BoolValue,
    when_false: BoolValue,
) -> Result<BoolValue, BmcError> {
    if when_true == when_false {
        return Ok(when_true);
    }
    match select {
        BoolValue::Constant(true) => return Ok(when_true),
        BoolValue::Constant(false) => return Ok(when_false),
        _ => {}
    }
    if when_true == BoolValue::Constant(true) && when_false == BoolValue::Constant(false) {
        return Ok(select);
    }
    if when_true == BoolValue::Constant(false) && when_false == BoolValue::Constant(true) {
        return Ok(select.invert());
    }
    let BoolValue::Literal(select) = select else {
        unreachable!("constant selector handled above")
    };
    let output = builder.new_variable()?;
    add_clause_values(
        builder,
        &[
            BoolValue::Literal(-select),
            when_true.invert(),
            BoolValue::Literal(output),
        ],
    )?;
    add_clause_values(
        builder,
        &[
            BoolValue::Literal(-select),
            when_true,
            BoolValue::Literal(-output),
        ],
    )?;
    add_clause_values(
        builder,
        &[
            BoolValue::Literal(select),
            when_false.invert(),
            BoolValue::Literal(output),
        ],
    )?;
    add_clause_values(
        builder,
        &[
            BoolValue::Literal(select),
            when_false,
            BoolValue::Literal(-output),
        ],
    )?;
    Ok(BoolValue::Literal(output))
}

fn add_clause_values(builder: &mut CnfBuilder, values: &[BoolValue]) -> Result<(), BmcError> {
    let mut literals = Vec::with_capacity(values.len());
    for value in values {
        match value {
            BoolValue::Constant(true) => return Ok(()),
            BoolValue::Constant(false) => {}
            BoolValue::Literal(literal) => literals.push(*literal),
        }
    }
    builder.add_clause(&literals).map_err(Into::into)
}

#[cfg(test)]
mod tests {
    use super::{
        BoolValue, InductionConclusion, SignalLayout, add_unit, add_vectors,
        check_direct_assertion, check_direct_assertion_with_query_cnf, check_direct_cover,
        check_direct_k_induction, compare_vectors, encode_expression, evaluate_expression,
        make_and, make_mux, make_or, make_xor,
    };
    use q3aformal_four_state::PackedValue;
    use q3aformal_model::{
        SourceLocation, TIREquation, TIRInitialValue, TIRModule, TIRProperty, TIRSequence,
        TIRSequenceAutomaton, TIRSequenceTerm, TIRSequenceTransition, TIRSignal, TypedExpression,
    };
    use q3aformal_sat::{CnfBuilder, SatStatus, SolveLimits};
    use std::collections::HashMap;

    fn bit(name: &str, role: &str) -> TIRSignal {
        TIRSignal {
            name: name.into(),
            width: 1,
            role: role.into(),
            ..TIRSignal::default()
        }
    }

    fn signal(name: &str) -> TypedExpression {
        TypedExpression {
            kind: "signal".into(),
            value: name.into(),
            width: 1,
            ..TypedExpression::default()
        }
    }

    fn packed_signal(name: &str, width: u64) -> TypedExpression {
        TypedExpression {
            kind: "signal".into(),
            value: name.into(),
            width,
            ..TypedExpression::default()
        }
    }

    fn packed_literal(value: &str, width: u64) -> TypedExpression {
        TypedExpression {
            kind: "literal".into(),
            value: value.into(),
            width,
            ..TypedExpression::default()
        }
    }

    fn casez_match(selector_width: u64, pattern: &str, mask: &str) -> TypedExpression {
        TypedExpression {
            kind: "casez_match".into(),
            value: "masked-equality".into(),
            width: 1,
            operands: vec![
                packed_signal("sel", selector_width),
                packed_literal(pattern, selector_width),
                packed_literal(mask, selector_width),
            ],
            ..TypedExpression::default()
        }
    }

    fn packed_binary(
        operator: &str,
        left: TypedExpression,
        right: TypedExpression,
        width: u64,
    ) -> TypedExpression {
        TypedExpression {
            kind: "binary".into(),
            value: operator.into(),
            width,
            operands: vec![left, right],
            ..TypedExpression::default()
        }
    }

    fn literal(value: bool) -> TypedExpression {
        TypedExpression {
            kind: "literal".into(),
            value: if value { "1'b1" } else { "1'b0" }.into(),
            width: 1,
            ..TypedExpression::default()
        }
    }

    fn unary(operator: &str, operand: TypedExpression) -> TypedExpression {
        TypedExpression {
            kind: "unary".into(),
            value: operator.into(),
            width: 1,
            operands: vec![operand],
            ..TypedExpression::default()
        }
    }

    fn binary(operator: &str, left: TypedExpression, right: TypedExpression) -> TypedExpression {
        TypedExpression {
            kind: "binary".into(),
            value: operator.into(),
            width: 1,
            operands: vec![left, right],
            ..TypedExpression::default()
        }
    }

    fn assertion(predicate: TypedExpression) -> TIRProperty {
        let mut sequence = TIRSequence::default();
        sequence.terms.push(TIRSequenceTerm {
            predicate,
            ..TIRSequenceTerm::default()
        });
        TIRProperty {
            name: "p_safe".into(),
            kind: "assert".into(),
            clock: "clk".into(),
            implication: "sequence".into(),
            antecedent: sequence,
            ..TIRProperty::default()
        }
    }

    fn solve_gate(
        gate: fn(
            &mut CnfBuilder,
            super::BoolValue,
            super::BoolValue,
        ) -> Result<super::BoolValue, super::BmcError>,
        expected: [bool; 4],
    ) {
        for a_value in [false, true] {
            for b_value in [false, true] {
                let mut builder = CnfBuilder::new();
                let a = builder.new_variable().unwrap();
                let b = builder.new_variable().unwrap();
                let result = gate(
                    &mut builder,
                    super::BoolValue::Literal(a),
                    super::BoolValue::Literal(b),
                )
                .unwrap();
                super::equate(
                    &mut builder,
                    result,
                    super::BoolValue::Constant(
                        expected[usize::from(a_value) * 2 + usize::from(b_value)],
                    ),
                )
                .unwrap();
                super::add_unit(&mut builder, super::BoolValue::Literal(a), a_value).unwrap();
                super::add_unit(&mut builder, super::BoolValue::Literal(b), b_value).unwrap();
                assert_eq!(
                    q3aformal_sat::solve_cnf(&builder.finish(), SolveLimits::default(), &[])
                        .unwrap()
                        .status,
                    SatStatus::Satisfiable
                );
            }
        }
    }

    fn constrain_word(builder: &mut CnfBuilder, bits: &[BoolValue], value: u64) {
        for (index, bit) in bits.iter().enumerate() {
            add_unit(builder, *bit, ((value >> index) & 1) != 0).unwrap();
        }
    }

    fn output_status(builder: &CnfBuilder, bits: &[BoolValue], value: u64) -> SatStatus {
        let mut query = builder.clone();
        constrain_word(&mut query, bits, value);
        q3aformal_sat::solve_cnf(&query.finish(), SolveLimits::default(), &[])
            .unwrap()
            .status
    }

    #[test]
    fn scalar_boolean_gates_match_all_input_combinations() {
        solve_gate(make_and, [false, false, false, true]);
        solve_gate(make_or, [false, true, true, true]);
        solve_gate(make_xor, [false, true, true, false]);
    }

    #[test]
    fn multi_bit_casez_match_encoding_and_replay_cover_every_selector_value() {
        let expression = casez_match(4, "8", "12");
        let signal_indices = HashMap::from([("sel", 0_usize)]);
        for selector in 0..16_u64 {
            let expected = selector & 0b1100 == 0b1000;
            assert_eq!(
                evaluate_expression(&expression, &[selector], &signal_indices).unwrap(),
                u64::from(expected),
                "replay selector {selector:#06b}"
            );

            let mut builder = CnfBuilder::new();
            let input_bits: Vec<_> = (0..4)
                .map(|_| BoolValue::Literal(builder.new_variable().unwrap()))
                .collect();
            let signal_layouts = HashMap::from([(
                "sel",
                SignalLayout {
                    offset: 0,
                    width: 4,
                },
            )]);
            let result =
                encode_expression(&expression, &input_bits, &signal_layouts, &mut builder).unwrap();
            super::equate(&mut builder, result[0], BoolValue::Constant(expected)).unwrap();
            for (bit_index, input) in input_bits.into_iter().enumerate() {
                add_unit(&mut builder, input, ((selector >> bit_index) & 1) != 0).unwrap();
            }
            assert_eq!(
                q3aformal_sat::solve_cnf(&builder.finish(), SolveLimits::default(), &[])
                    .unwrap()
                    .status,
                SatStatus::Satisfiable,
                "CNF selector {selector:#06b}"
            );
        }
    }

    #[test]
    fn scalar_mux_selects_both_branches() {
        for select in [false, true] {
            for data in [false, true] {
                let mut builder = CnfBuilder::new();
                let s = builder.new_variable().unwrap();
                let a = builder.new_variable().unwrap();
                let result = make_mux(
                    &mut builder,
                    super::BoolValue::Literal(s),
                    super::BoolValue::Literal(a),
                    super::BoolValue::Constant(false),
                )
                .unwrap();
                super::add_unit(&mut builder, super::BoolValue::Literal(s), select).unwrap();
                super::add_unit(&mut builder, super::BoolValue::Literal(a), data).unwrap();
                let expected = if select { data } else { false };
                super::equate(&mut builder, result, super::BoolValue::Constant(expected)).unwrap();
                assert_eq!(
                    q3aformal_sat::solve_cnf(&builder.finish(), SolveLimits::default(), &[])
                        .unwrap()
                        .status,
                    SatStatus::Satisfiable
                );
            }
        }
    }

    #[test]
    fn bounded_assertion_observes_initial_and_next_state_frames() {
        let mut module = TIRModule {
            name: "toggle".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![bit("clk", "input"), bit("q", "state")],
            ..TIRModule::default()
        };
        module
            .initial_values
            .push(TIRInitialValue::new_bit("q".into(), 0, SourceLocation::default()).unwrap());
        module.next_state_equations.push(TIREquation {
            target: "q".into(),
            target_width: 1,
            expression: literal(true),
            ..TIREquation::default()
        });
        module.properties.push(assertion(unary("!", signal("q"))));

        let frame_zero =
            check_direct_assertion(&module, "p_safe", 0, SolveLimits::default()).unwrap();
        let frame_one =
            check_direct_assertion(&module, "p_safe", 1, SolveLimits::default()).unwrap();
        assert_eq!(frame_zero.status, SatStatus::Unsatisfiable);
        assert_eq!(frame_one.status, SatStatus::Satisfiable);
        assert!(frame_zero.drat_checked);
        assert!(frame_zero.drat_records > 0);
        assert_eq!(frame_zero.transitions, 0);
        assert!(frame_one.clauses > frame_zero.clauses);
        assert_eq!(frame_one.counterexample_frame, Some(1));
        assert!(
            frame_one
                .counterexample_signals
                .contains(&("q".into(), true))
        );
    }

    #[test]
    fn bounded_environment_checks_assumptions_without_a_goal_or_witness_claim() {
        let mut positive = assertion(signal("req"));
        positive.name = "require_request".into();
        positive.kind = "assume".into();
        let mut negative = assertion(unary("!", signal("req")));
        negative.name = "forbid_request".into();
        negative.kind = "assume".into();
        let mut module = TIRModule {
            name: "environment".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![bit("clk", "input"), bit("req", "input")],
            ..TIRModule::default()
        };
        let run =
            |model: &TIRModule| super::check_bounded_environment(model, 3, SolveLimits::default());
        let unrestricted = run(&module).unwrap();
        assert_eq!(unrestricted.status, SatStatus::Satisfiable);
        assert_eq!(unrestricted.clauses, 0);

        module.properties.push(positive);
        let restricted = run(&module).unwrap();
        assert_eq!(restricted.status, SatStatus::Satisfiable);
        assert_eq!(restricted.clauses, 4);
        assert!(restricted.cover_witness_frame.is_none());
        assert!(restricted.counterexample_frame.is_none());

        module.properties.push(negative);
        let contradiction = run(&module).unwrap();
        assert_eq!(contradiction.status, SatStatus::Unsatisfiable);
        assert!(contradiction.drat_checked);
        assert!(contradiction.drat_records > 0);
        assert!(contradiction.counterexample_frame.is_none());

        let mut response = assertion(signal("req"));
        response.name = "response".into();
        response.kind = "assume".into();
        response.implication = "nonoverlapped".into();
        response.consequent = Some(assertion(literal(false)).antecedent);
        module.properties.pop();
        module.properties.push(response);

        let partial = super::check_bounded_environment(&module, 0, SolveLimits::default()).unwrap();
        assert_eq!(partial.status, SatStatus::Satisfiable);
        assert_eq!(
            super::bounded_assumptions_boundary_incomplete(&module, 0),
            Ok(true)
        );
        let completed =
            super::check_bounded_environment_with_query_cnf(&module, 1, SolveLimits::default())
                .unwrap();
        assert_eq!(completed.status, SatStatus::Unsatisfiable);
        assert!(completed.drat_checked);
        assert!(completed.drat_proof.is_some());
        assert!(completed.query_cnf.is_some());
    }

    #[test]
    fn bounded_temporal_assumptions_observe_clocked_and_combinational_values() {
        let mut assumption = assertion(signal("q"));
        assumption.name = "a_clear_output_after_q".into();
        assumption.kind = "assume".into();
        assumption.implication = "nonoverlapped".into();
        assumption.consequent = Some(assertion(unary("!", signal("out"))).antecedent);
        let mut module = TIRModule {
            name: "state_assumption".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![bit("clk", "input"), bit("q", "state"), bit("out", "output")],
            properties: vec![assertion(unary("!", signal("q"))), assumption],
            ..TIRModule::default()
        };
        module
            .initial_values
            .push(TIRInitialValue::new_bit("q".into(), 0, SourceLocation::default()).unwrap());
        module.next_state_equations.push(TIREquation {
            target: "q".into(),
            target_width: 1,
            expression: literal(true),
            ..TIREquation::default()
        });
        module.combinational_equations.push(TIREquation {
            target: "out".into(),
            target_width: 1,
            expression: signal("q"),
            ..TIREquation::default()
        });

        let prefix = check_direct_assertion(&module, "p_safe", 1, SolveLimits::default()).unwrap();
        assert_eq!(prefix.counterexample_frame, Some(1));
        let closed = super::check_bounded_environment(&module, 2, SolveLimits::default()).unwrap();
        assert_eq!(closed.status, SatStatus::Unsatisfiable);
        assert!(closed.drat_checked);

        let trace = [vec![0, 0, 0], vec![0, 1, 1], vec![0, 1, 1]];
        let error = super::replay::validate_bounded_environment(&module, &trace).unwrap_err();
        assert!(error.contains("assumption 'a_clear_output_after_q' is false at frame 2"));
        let mut direct = assertion(signal("q"));
        direct.kind = "assume".into();
        assert!(super::direct_input_assumption_predicate(&module, &direct).is_err());
    }

    #[test]
    fn bounded_witness_replay_checks_input_assumptions_at_the_final_sample() {
        let mut module = TIRModule {
            name: "assumed_toggle".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![
                bit("clk", "input"),
                bit("en", "input"),
                bit("q", "state"),
                TIRSignal {
                    width: 3,
                    ..bit("level", "input")
                },
            ],
            ..TIRModule::default()
        };
        module
            .initial_values
            .push(TIRInitialValue::new_bit("q".into(), 0, SourceLocation::default()).unwrap());
        module.next_state_equations.push(TIREquation {
            target: "q".into(),
            target_width: 1,
            expression: literal(true),
            ..TIREquation::default()
        });
        let mut assumption = assertion(unary("!", signal("en")));
        assumption.name = "a_disabled".into();
        assumption.kind = "assume".into();
        let mut capacity = assertion(binary(
            "||",
            signal("en"),
            binary("<", packed_signal("level", 3), packed_literal("3'd4", 3)),
        ));
        capacity.name = "a_capacity".into();
        capacity.kind = "assume".into();
        module.properties = vec![assertion(unary("!", signal("q"))), assumption, capacity];
        let result = check_direct_assertion(&module, "p_safe", 1, SolveLimits::default()).unwrap();
        assert_eq!(result.counterexample_frame, Some(1));
        let mut trace = result.counterexample_trace;
        assert_eq!([trace[0][1], trace[1][1]], [0, 0]);
        // Changing only the final input does not affect any recorded state update.
        trace[1][1] = 1;
        let diagnostic = super::validate_bmc_counterexample(&module, "p_safe", &trace, 1)
            .expect_err("final-frame assumption violation must invalidate the trace");
        assert!(diagnostic.contains("assumption 'a_disabled' is false at frame 1"));
        trace[1][1] = 0;
        trace[1][3] = 4;
        let diagnostic = super::validate_bmc_counterexample(&module, "p_safe", &trace, 1)
            .expect_err("compound packed-input assumption must also hold at the final frame");
        assert!(diagnostic.contains("assumption 'a_capacity' is false at frame 1"));
    }

    #[test]
    fn signed_integer_parameter_assignments_match_frozen_witness_values() {
        for (serialized, expected) in [
            (
                include_str!(
                    "../../source-manager/fixtures/lower-direct-parameter-value/defaults.json"
                ),
                [13, 0xffff_fffe, 0xf_ffff_fffd],
            ),
            (
                include_str!(
                    "../../source-manager/fixtures/lower-direct-parameter-value/override.json"
                ),
                [5, 6, 5],
            ),
        ] {
            let mut module = q3aformal_model::parse_tir_model_for_replay(serialized).unwrap();
            let holds =
                check_direct_assertion(&module, "p_nonzero", 0, SolveLimits::default()).unwrap();
            assert_eq!(holds.status, SatStatus::Unsatisfiable);
            module.properties = vec![assertion(binary(
                "==",
                packed_signal("wide_value", 36),
                packed_literal("36'd0", 36),
            ))];
            let result =
                check_direct_assertion(&module, "p_safe", 0, SolveLimits::default()).unwrap();
            assert_eq!(result.counterexample_frame, Some(0));
            let mut trace = result.counterexample_trace;
            for (name, expected) in ["low_value", "exact_value", "wide_value"]
                .into_iter()
                .zip(expected)
            {
                let index = module
                    .signals
                    .iter()
                    .position(|signal| signal.name == name)
                    .unwrap();
                assert_eq!(trace[0][index], expected, "{name}");
            }
            assert!(super::validate_bmc_counterexample(&module, "p_safe", &trace, 0).is_ok());
            let index = module
                .signals
                .iter()
                .position(|signal| signal.name == "wide_value")
                .unwrap();
            trace[0][index] ^= 1 << 32;
            assert!(super::validate_bmc_counterexample(&module, "p_safe", &trace, 0).is_err());
            module.combinational_equations[0].expression.operands[0].width = 31;
            assert!(check_direct_assertion(&module, "p_safe", 0, SolveLimits::default()).is_err());
        }
    }

    #[test]
    fn bounded_sampled_history_requires_validity_in_solving_and_replay() {
        let serialized = include_str!("../../source-manager/fixtures/pdr-pipeline-tir.json");
        let module = q3aformal_model::parse_tir_model_for_replay(serialized).unwrap();
        let solve = |name, count| {
            check_direct_assertion(&module, name, count, SolveLimits::default()).unwrap()
        };
        for (name, count) in [("p_safe", 5), ("p_bad", 1)] {
            let result = solve(name, count);
            assert_eq!(result.status, SatStatus::Unsatisfiable);
            assert!(result.drat_checked);
        }
        let result = solve("p_bad", 5);
        assert_eq!(result.counterexample_frame, Some(2));
        assert!(super::supports_bmc_counterexample_replay(&module, "p_bad"));
        let mut trace = result.counterexample_trace;
        assert!(super::validate_bmc_counterexample(&module, "p_bad", &trace, 1).is_err());
        let valid = module
            .signals
            .iter()
            .position(|signal| signal.name == module.history_guards[0].valid_signal)
            .unwrap();
        trace[0][valid] = 1;
        let error = super::validate_bmc_counterexample(&module, "p_bad", &trace, 2).unwrap_err();
        assert!(error.contains("must be zero"));
        let mut malformed = module.clone();
        malformed.history_guards[0].state_chain.reverse();
        assert!(check_direct_assertion(&malformed, "p_bad", 2, SolveLimits::default()).is_err());
        assert!(check_direct_k_induction(&malformed, "p_safe", 2, SolveLimits::default()).is_err());
        let wrong_start =
            serialized.replace("\"initially_valid\":false", "\"initially_valid\":true");
        assert!(q3aformal_model::parse_tir_model_for_replay(&wrong_start).is_err());
    }

    #[test]
    fn sampled_induction_distinguishes_initialized_base_and_arbitrary_step() {
        let module = q3aformal_model::parse_tir_model_for_replay(include_str!(
            "../../source-manager/fixtures/pdr-pipeline-tir.json"
        ))
        .unwrap();
        let check = |property, depth| {
            check_direct_k_induction(&module, property, depth, SolveLimits::default()).unwrap()
        };
        let one = check("p_safe", 1);
        assert_eq!(one.conclusion, super::InductionConclusion::NotKInductive);
        assert!(one.base.unwrap().drat_checked);
        let step = one.step.unwrap();
        assert_eq!(step.induction_step_countermodel_frame, Some(1));
        let valid = module
            .signals
            .iter()
            .position(|signal| signal.name == module.history_guards[0].valid_signal)
            .unwrap();
        let previous = module
            .signals
            .iter()
            .position(|signal| signal.name == module.history_guards[0].state_chain[0])
            .unwrap();
        let mut trace = step.induction_step_countermodel_trace;
        trace[0][previous] = 0;
        trace[1][valid] = 0;
        let error =
            super::replay::validate_induction_step(&module, "p_safe", &trace, 1).unwrap_err();
        assert!(error.contains("target is not false"), "{error}");

        let two = check("p_safe", 2);
        assert_eq!(two.conclusion, super::InductionConclusion::Proven);
        assert!(two.base.unwrap().drat_checked);
        assert!(two.step.unwrap().drat_checked);

        let three = check("p_bad", 3);
        assert_eq!(three.conclusion, super::InductionConclusion::Counterexample);
        assert_eq!(three.base.unwrap().counterexample_frame, Some(2));
        assert!(three.step.unwrap().drat_checked);
    }

    #[test]
    fn bounded_history_rejects_cross_chain_edges_and_early_activation() {
        let model = q3aformal_model::parse_tir_model_for_replay(include_str!(
            "../../source-manager/fixtures/lower-hierarchy-child-history/reference.json"
        ))
        .unwrap();
        let property = "second.p_mixed";
        let mut wrong_chain = model.clone();
        let second_stage = wrong_chain
            .next_state_equations
            .iter_mut()
            .find(|equation| equation.target == "__q3a_history_data_1_stage_1")
            .unwrap();
        second_stage.expression.value = "__q3a_history_data_0_stage_0".to_owned();
        assert!(check_direct_assertion(&wrong_chain, property, 2, SolveLimits::default()).is_err());
        let mut early_guard = model;
        let check = early_guard
            .properties
            .iter_mut()
            .find(|check| check.name == property)
            .unwrap();
        check.history_guard_delay = 1;
        check.antecedent_history_guard_delay = 1;
        check.history_guard_signal = "__q3a_history_valid_stage_0".to_owned();
        check.antecedent_history_guard_signal = check.history_guard_signal.clone();
        assert!(check_direct_assertion(&early_guard, property, 2, SolveLimits::default()).is_err());
    }

    #[test]
    fn bounded_history_supports_namespaced_banks_and_imported_guards() {
        let serialized = include_str!(
            "../../source-manager/fixtures/lower-hierarchy-child-history/reference.json"
        );
        let flat = q3aformal_model::parse_tir_model_for_replay(serialized).unwrap();
        let nested = serialized.replace(r#""__q3a_history_"#, r#""outer.inner.__q3a_history_"#);
        let mut mixed = q3aformal_model::parse_tir_model_for_replay(&nested).unwrap();
        mixed.signals.extend(
            flat.signals
                .into_iter()
                .filter(|signal| matches!(signal.role.as_str(), "history_data" | "history_valid")),
        );
        mixed.next_state_equations.extend(flat.next_state_equations);
        mixed.history_guards.extend(flat.history_guards);
        let property_name = "second.p_mixed";
        let property = mixed
            .properties
            .iter_mut()
            .find(|property| property.name == property_name)
            .unwrap();
        property.antecedent = flat
            .properties
            .into_iter()
            .find(|property| property.name == property_name)
            .unwrap()
            .antecedent;
        let result = check_direct_assertion(&mixed, property_name, 2, SolveLimits::default())
            .expect("local history data can use an imported validity chain");
        assert_eq!(result.counterexample_frame, Some(2));

        for (target, replacement) in [
            (
                "outer.inner.__q3a_history_data_1_stage_1",
                "__q3a_history_data_1_stage_0",
            ),
            (
                "outer.inner.__q3a_history_valid_stage_1",
                "__q3a_history_valid_stage_0",
            ),
        ] {
            let mut corrupted = mixed.clone();
            corrupted
                .next_state_equations
                .iter_mut()
                .find(|equation| equation.target == target)
                .unwrap()
                .expression
                .value = replacement.to_owned();
            assert!(
                check_direct_assertion(&corrupted, property_name, 2, SolveLimits::default())
                    .is_err(),
                "{target}"
            );
        }
    }

    #[test]
    fn bounded_implication_checks_the_right_sample_and_rejects_pending_witnesses() {
        let serialized = include_str!("../../source-manager/fixtures/pdr-pipeline-tir.json");
        let mut module = q3aformal_model::parse_tir_model_for_replay(serialized).unwrap();
        let check = |model: &TIRModule, bound| {
            check_direct_assertion(model, "p_temporal", bound, SolveLimits::default()).unwrap()
        };
        let pending = check(&module, 0);
        assert_eq!(pending.status, SatStatus::Unsatisfiable);
        assert!(pending.drat_checked);
        let failure = check(&module, 1);
        assert_eq!(failure.counterexample_frame, Some(1));
        let trace = failure.counterexample_trace;
        assert!(super::validate_bmc_counterexample(&module, "p_temporal", &trace[..1], 0).is_err());
        assert!(super::validate_bmc_counterexample(&module, "p_temporal", &trace, 0).is_err());
        assert!(super::supports_bmc_counterexample_replay(
            &module,
            "p_temporal"
        ));

        // Both variants use the same signal for the antecedent and consequent.
        // An overlapped implication therefore cannot fail on any sample.
        let property = module
            .properties
            .iter_mut()
            .find(|property| property.name == "p_temporal")
            .unwrap();
        property.implication = "overlapped".to_owned();
        assert_eq!(check(&module, 1).status, SatStatus::Unsatisfiable);
        assert!(super::validate_bmc_counterexample(&module, "p_temporal", &trace, 1).is_err());
    }

    #[test]
    fn k_induction_requires_checked_base_and_step_proofs() {
        let mut module = TIRModule {
            name: "inductive_hold".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![bit("clk", "input"), bit("q", "state")],
            ..TIRModule::default()
        };
        module
            .initial_values
            .push(TIRInitialValue::new_bit("q".into(), 0, SourceLocation::default()).unwrap());
        module.next_state_equations.push(TIREquation {
            target: "q".into(),
            target_width: 1,
            expression: signal("q"),
            ..TIREquation::default()
        });
        module.properties.push(assertion(unary("!", signal("q"))));

        let result = check_direct_k_induction(&module, "p_safe", 1, SolveLimits::default())
            .expect("depth-1 induction");
        assert_eq!(result.conclusion, InductionConclusion::Proven);
        assert_eq!(result.depth, 1);
        assert_eq!(result.initial_feasibility.status, SatStatus::Satisfiable);
        let base = result.base.expect("induction base query");
        assert_eq!(base.status, SatStatus::Unsatisfiable);
        assert!(base.drat_checked);
        assert!(base.query_cnf.is_some());
        assert!(
            base.drat_proof
                .as_ref()
                .is_some_and(|proof| !proof.is_empty())
        );
        let step = result.step.expect("induction step query");
        assert_eq!(step.status, SatStatus::Unsatisfiable);
        assert!(step.drat_checked);
        assert!(step.query_cnf.is_some());
        assert!(
            step.drat_proof
                .as_ref()
                .is_some_and(|proof| !proof.is_empty())
        );
    }

    #[test]
    fn k_induction_sat_step_is_not_misreported_as_a_reachable_failure() {
        let mut module = TIRModule {
            name: "needs_two_induction_frames".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![bit("clk", "input"), bit("x", "state"), bit("y", "state")],
            ..TIRModule::default()
        };
        for name in ["x", "y"] {
            module
                .initial_values
                .push(TIRInitialValue::new_bit(name.into(), 0, SourceLocation::default()).unwrap());
        }
        module.next_state_equations.extend([
            TIREquation {
                target: "x".into(),
                target_width: 1,
                expression: signal("y"),
                ..TIREquation::default()
            },
            TIREquation {
                target: "y".into(),
                target_width: 1,
                expression: literal(false),
                ..TIREquation::default()
            },
        ]);
        module.properties.push(assertion(unary("!", signal("x"))));

        let depth_one = check_direct_k_induction(&module, "p_safe", 1, SolveLimits::default())
            .expect("depth-1 induction");
        assert_eq!(depth_one.conclusion, InductionConclusion::NotKInductive);
        assert_eq!(
            depth_one.base.as_ref().unwrap().status,
            SatStatus::Unsatisfiable
        );
        assert_eq!(
            depth_one.step.as_ref().unwrap().status,
            SatStatus::Satisfiable
        );
        let step = depth_one.step.as_ref().unwrap();
        assert_eq!(step.induction_step_countermodel_frame, Some(1));
        assert_eq!(step.induction_step_countermodel_trace.len(), 2);
        assert_eq!(step.induction_step_countermodel_trace[0][1], 0);
        assert_eq!(step.induction_step_countermodel_trace[1][1], 1);
        super::replay::validate_induction_step(
            &module,
            "p_safe",
            &step.induction_step_countermodel_trace,
            1,
        )
        .expect("SAT step countermodel replay");
        let mut forged = step.induction_step_countermodel_trace.clone();
        forged[0][2] = 0;
        assert!(super::replay::validate_induction_step(&module, "p_safe", &forged, 1).is_err());

        let depth_two = check_direct_k_induction(&module, "p_safe", 2, SolveLimits::default())
            .expect("depth-2 induction");
        assert_eq!(depth_two.conclusion, InductionConclusion::Proven);
        assert_eq!(
            depth_two.base.as_ref().unwrap().status,
            SatStatus::Unsatisfiable
        );
        assert!(depth_two.base.as_ref().unwrap().drat_checked);
        assert_eq!(
            depth_two.step.as_ref().unwrap().status,
            SatStatus::Unsatisfiable
        );
        assert!(depth_two.step.as_ref().unwrap().drat_checked);
    }

    #[test]
    fn k_induction_reports_only_a_replayed_base_failure_as_counterexample() {
        let mut module = TIRModule {
            name: "reachable_violation".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![bit("clk", "input"), bit("q", "state")],
            ..TIRModule::default()
        };
        module
            .initial_values
            .push(TIRInitialValue::new_bit("q".into(), 1, SourceLocation::default()).unwrap());
        module.next_state_equations.push(TIREquation {
            target: "q".into(),
            target_width: 1,
            expression: signal("q"),
            ..TIREquation::default()
        });
        module.properties.push(assertion(unary("!", signal("q"))));

        let result = check_direct_k_induction(&module, "p_safe", 1, SolveLimits::default())
            .expect("reachable base counterexample");
        assert_eq!(result.conclusion, InductionConclusion::Counterexample);
        let base = result.base.expect("base counterexample query");
        assert_eq!(base.status, SatStatus::Satisfiable);
        assert_eq!(base.counterexample_frame, Some(0));
        assert_eq!(base.counterexample_trace[0][1], 1);
        assert!(result.step.unwrap().drat_checked);
    }

    #[test]
    fn k_induction_does_not_prove_an_infeasible_initial_model() {
        let mut module = TIRModule {
            name: "infeasible_initial_model".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![
                bit("clk", "input"),
                bit("q", "state"),
                bit("comb", "output"),
            ],
            ..TIRModule::default()
        };
        module
            .initial_values
            .push(TIRInitialValue::new_bit("q".into(), 0, SourceLocation::default()).unwrap());
        module.next_state_equations.push(TIREquation {
            target: "q".into(),
            target_width: 1,
            expression: signal("q"),
            ..TIREquation::default()
        });
        module.combinational_equations.push(TIREquation {
            target: "comb".into(),
            target_width: 1,
            expression: unary("!", signal("comb")),
            ..TIREquation::default()
        });
        module.properties.push(assertion(unary("!", signal("q"))));

        let result = check_direct_k_induction(&module, "p_safe", 1, SolveLimits::default())
            .expect("initial feasibility check");
        assert_eq!(result.conclusion, InductionConclusion::InconsistentModel);
        assert_eq!(result.initial_feasibility.status, SatStatus::Unsatisfiable);
        assert!(result.initial_feasibility.drat_checked);
        assert!(result.base.is_none());
        assert!(result.step.is_none());
    }

    #[test]
    fn query_capture_is_opt_in_and_serializes_the_pre_solve_cnf() {
        let module = TIRModule {
            name: "free_input".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![bit("clk", "input"), bit("req", "input")],
            properties: vec![assertion(signal("req"))],
            ..TIRModule::default()
        };

        let ordinary = check_direct_assertion(&module, "p_safe", 0, SolveLimits::default())
            .expect("ordinary BMC query");
        assert!(ordinary.query_cnf.is_none());

        let captured =
            check_direct_assertion_with_query_cnf(&module, "p_safe", 0, SolveLimits::default())
                .expect("captured BMC query");
        let cnf = captured.query_cnf.expect("captured DIMACS bytes");
        assert_eq!(
            std::str::from_utf8(&cnf).expect("DIMACS is ASCII"),
            "p cnf 2 1\n-2 0\n"
        );
        assert_eq!(captured.status, SatStatus::Satisfiable);
        assert_eq!(captured.counterexample_frame, Some(0));
        assert!(captured.drat_proof.is_none());
    }

    #[test]
    fn captured_unsat_query_retains_the_checked_proof_body() {
        let module = TIRModule {
            name: "tautology".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![bit("clk", "input")],
            properties: vec![assertion(literal(true))],
            ..TIRModule::default()
        };

        let ordinary = check_direct_assertion(&module, "p_safe", 0, SolveLimits::default())
            .expect("ordinary BMC query");
        assert_eq!(ordinary.status, SatStatus::Unsatisfiable);
        assert!(ordinary.drat_checked);
        assert!(ordinary.drat_proof.is_none());

        let captured =
            check_direct_assertion_with_query_cnf(&module, "p_safe", 0, SolveLimits::default())
                .expect("captured BMC query");
        assert_eq!(captured.status, SatStatus::Unsatisfiable);
        assert!(captured.drat_checked);
        assert!(
            captured
                .drat_proof
                .as_deref()
                .is_some_and(|proof| !proof.is_empty())
        );
    }

    #[test]
    fn unconstrained_input_assertion_has_a_bounded_counterexample() {
        let mut module = TIRModule {
            name: "free_input".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![bit("clk", "input"), bit("req", "input")],
            ..TIRModule::default()
        };
        module.properties.push(assertion(signal("req")));
        let result = check_direct_assertion(&module, "p_safe", 0, SolveLimits::default()).unwrap();
        assert_eq!(result.status, SatStatus::Satisfiable);
        assert_eq!(result.counterexample_frame, Some(0));
        assert!(
            result
                .counterexample_signals
                .contains(&("req".into(), false))
        );
    }

    #[test]
    fn direct_cover_returns_a_replay_validated_witness() {
        let mut property = assertion(signal("req"));
        property.name = "c_req".into();
        property.kind = "cover".into();
        let module = TIRModule {
            name: "direct_cover".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![bit("clk", "input"), bit("req", "input")],
            properties: vec![property],
            ..TIRModule::default()
        };

        let result = check_direct_cover(&module, "c_req", 0, SolveLimits::default()).unwrap();
        assert_eq!(result.status, SatStatus::Satisfiable);
        assert_eq!(result.cover_witness_frame, Some(0));
        assert_eq!(result.cover_witness_trace.len(), 1);
        assert_eq!(result.cover_witness_trace[0][1], 1);
        assert!(result.counterexample_frame.is_none());
        assert!(result.counterexample_trace.is_empty());
    }

    #[test]
    fn direct_cover_can_find_a_later_frame_and_validate_the_transition() {
        let mut property = assertion(signal("q"));
        property.name = "c_q".into();
        property.kind = "cover".into();
        let module = TIRModule {
            name: "delayed_cover".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![bit("clk", "input"), bit("q", "state")],
            initial_values: vec![
                TIRInitialValue::new_bit("q".into(), 0, SourceLocation::default()).unwrap(),
            ],
            next_state_equations: vec![TIREquation {
                target: "q".into(),
                target_width: 1,
                expression: literal(true),
                ..TIREquation::default()
            }],
            properties: vec![property],
            ..TIRModule::default()
        };

        let result = check_direct_cover(&module, "c_q", 1, SolveLimits::default()).unwrap();
        assert_eq!(result.status, SatStatus::Satisfiable);
        assert_eq!(result.cover_witness_frame, Some(1));
        assert_eq!(result.cover_witness_trace.len(), 2);
        assert_eq!(result.cover_witness_trace[0][1], 0);
        assert_eq!(result.cover_witness_trace[1][1], 1);
    }

    #[test]
    fn cover_miss_is_only_bounded_and_has_a_checked_unsat_proof() {
        let mut property = assertion(literal(false));
        property.name = "c_never".into();
        property.kind = "cover".into();
        let module = TIRModule {
            name: "bounded_cover_miss".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![bit("clk", "input")],
            properties: vec![property],
            ..TIRModule::default()
        };

        let result = check_direct_cover(&module, "c_never", 3, SolveLimits::default()).unwrap();
        assert_eq!(result.status, SatStatus::Unsatisfiable);
        assert!(result.drat_checked);
        assert!(result.cover_witness_frame.is_none());
        assert!(result.cover_witness_trace.is_empty());
    }

    #[test]
    fn bounded_sequence_cover_accepts_complete_short_paths_and_checks_the_endpoint() {
        let mut property = assertion(literal(true));
        property.name = "c_delayed".into();
        property.kind = "cover".into();
        let terms: Vec<_> = [
            (0, 1, literal(true)),
            (1, 3, literal(true)),
            (0, 1, signal("q")),
        ]
        .into_iter()
        .map(
            |(delay_from_previous, repeat_max, predicate)| TIRSequenceTerm {
                delay_from_previous,
                repeat_max,
                predicate,
                ..TIRSequenceTerm::default()
            },
        )
        .collect();
        property.antecedent.automaton = TIRSequenceAutomaton {
            state_count: 4,
            start_state: 0,
            accepting_state: 3,
            transitions: terms
                .iter()
                .enumerate()
                .map(|(index, term)| TIRSequenceTransition {
                    source_state: index as u64,
                    target_state: index as u64 + 1,
                    delay_cycles: term.delay_from_previous,
                    repeat_min: term.repeat_min,
                    repeat_max: term.repeat_max,
                    predicate: term.predicate.clone(),
                    ..TIRSequenceTransition::default()
                })
                .collect(),
        };
        property.antecedent.terms = terms;
        let mut module = TIRModule {
            name: "delayed_cover".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![bit("clk", "input"), bit("q", "state")],
            initial_values: vec![
                TIRInitialValue::new_bit("q".into(), 0, SourceLocation::default()).unwrap(),
            ],
            next_state_equations: vec![TIREquation {
                target: "q".into(),
                target_width: 1,
                expression: literal(true),
                ..TIREquation::default()
            }],
            properties: vec![property],
            ..TIRModule::default()
        };

        let name = "c_delayed";
        assert_eq!(
            super::bounded_cover_horizon(&module, &module.properties[0]),
            Ok(3)
        );
        assert!(super::supports_bmc_cover_replay(&module, name));

        let miss = check_direct_cover(&module, name, 0, SolveLimits::default()).unwrap();
        assert_eq!(miss.status, SatStatus::Unsatisfiable);
        assert!(miss.drat_checked);

        let hit = check_direct_cover(&module, name, 1, SolveLimits::default()).unwrap();
        assert_eq!(hit.status, SatStatus::Satisfiable);
        assert_eq!(hit.cover_witness_frame, Some(1));
        assert!(
            super::validate_bmc_cover_witness(&module, name, &hit.cover_witness_trace, 1).is_ok()
        );
        assert!(
            super::validate_bmc_cover_witness(&module, name, &hit.cover_witness_trace, 0).is_err()
        );

        // An implication without its consequent is malformed.
        module.properties[0].implication = "overlapped".to_owned();
        assert!(!super::supports_bmc_cover_replay(&module, name));
        assert!(check_direct_cover(&module, name, 1, SolveLimits::default()).is_err());

        let ranged_consequent = module.properties[0].antecedent.clone();
        for (kind, delay) in [("overlapped", 0), ("nonoverlapped", 1)] {
            module.properties[0].implication = kind.to_owned();
            module.properties[0].consequent = Some(ranged_consequent.clone());
            module.properties[0].antecedent = assertion(literal(false)).antecedent;
            assert_eq!(
                super::bounded_cover_horizon(&module, &module.properties[0]),
                Ok(3 + delay)
            );
            let vacuous =
                check_direct_cover(&module, name, 3 + delay, SolveLimits::default()).unwrap();
            assert_eq!(vacuous.status, SatStatus::Unsatisfiable);
            assert!(vacuous.drat_checked);

            module.properties[0].antecedent = assertion(literal(true)).antecedent;
            let short = check_direct_cover(&module, name, delay, SolveLimits::default()).unwrap();
            assert_eq!(short.status, SatStatus::Unsatisfiable);
            assert!(short.drat_checked);
            let complete =
                check_direct_cover(&module, name, delay + 1, SolveLimits::default()).unwrap();
            assert_eq!(complete.status, SatStatus::Satisfiable);
            assert_eq!(complete.cover_witness_frame, Some(delay + 1));
            assert!(
                super::validate_bmc_cover_witness(
                    &module,
                    name,
                    &complete.cover_witness_trace,
                    delay,
                )
                .is_err()
            );
        }
    }

    #[test]
    fn accepts_the_canonical_single_term_automaton_from_rtl_lowering() {
        let mut module = TIRModule {
            name: "lowered_direct_assertion".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![bit("clk", "input"), bit("req", "input")],
            ..TIRModule::default()
        };
        let mut property = assertion(signal("req"));
        property.split_history_guards = true;
        let predicate = property.antecedent.terms[0].predicate.clone();
        property.antecedent.automaton = TIRSequenceAutomaton {
            state_count: 2,
            start_state: 0,
            accepting_state: 1,
            transitions: vec![TIRSequenceTransition {
                source_state: 0,
                target_state: 1,
                delay_cycles: 0,
                repeat_min: 1,
                repeat_max: 1,
                predicate,
                ..TIRSequenceTransition::default()
            }],
        };
        module.properties.push(property);

        let result = check_direct_assertion(&module, "p_safe", 0, SolveLimits::default()).unwrap();
        assert_eq!(result.status, SatStatus::Satisfiable);
        assert_eq!(result.counterexample_frame, Some(0));
        assert!(
            result
                .counterexample_signals
                .contains(&("req".into(), false))
        );
    }

    #[test]
    fn combinational_equations_constrain_property_frames() {
        let mut module = TIRModule {
            name: "gated_output".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![
                bit("clk", "input"),
                bit("req", "input"),
                bit("ready", "output"),
            ],
            ..TIRModule::default()
        };
        module.combinational_equations.push(TIREquation {
            target: "ready".into(),
            target_width: 1,
            expression: binary("&", signal("req"), literal(false)),
            ..TIREquation::default()
        });
        module
            .properties
            .push(assertion(unary("!", signal("ready"))));
        let result = check_direct_assertion(&module, "p_safe", 0, SolveLimits::default()).unwrap();
        assert_eq!(result.status, SatStatus::Unsatisfiable);
    }

    #[test]
    fn packed_state_copy_has_canonical_boundaries_and_numeric_witness() {
        let mut module = TIRModule {
            name: "packed_state".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![
                bit("clk", "input"),
                TIRSignal {
                    name: "d".into(),
                    width: 8,
                    role: "input".into(),
                    ..TIRSignal::default()
                },
                TIRSignal {
                    name: "q".into(),
                    width: 8,
                    role: "state".into(),
                    ..TIRSignal::default()
                },
            ],
            initial_values: vec![TIRInitialValue::new_packed(
                "q".into(),
                PackedValue::new(8, 0xa5).unwrap(),
                SourceLocation::default(),
            )],
            next_state_equations: vec![TIREquation {
                target: "q".into(),
                target_width: 8,
                expression: packed_signal("d", 8),
                ..TIREquation::default()
            }],
            ..TIRModule::default()
        };
        module.properties.push(assertion(packed_binary(
            "==",
            packed_signal("q", 8),
            packed_literal("8'hA5", 8),
            1,
        )));

        let at_initial =
            check_direct_assertion(&module, "p_safe", 0, SolveLimits::default()).unwrap();
        assert_eq!(at_initial.status, SatStatus::Unsatisfiable);
        assert!(at_initial.drat_checked);

        let after_one_transition =
            check_direct_assertion(&module, "p_safe", 1, SolveLimits::default()).unwrap();
        assert_eq!(after_one_transition.status, SatStatus::Satisfiable);
        assert_eq!(after_one_transition.counterexample_frame, Some(1));
        assert_ne!(
            after_one_transition
                .counterexample_signal_values
                .iter()
                .find(|(name, _)| name == "q")
                .map(|(_, value)| *value),
            Some(0xa5)
        );

        let mut too_wide = module.clone();
        too_wide.signals[1].width = 65;
        assert!(check_direct_assertion(&too_wide, "p_safe", 0, SolveLimits::default()).is_err());
        let mut signed = module;
        signed.signals[1].is_signed = true;
        assert!(check_direct_assertion(&signed, "p_safe", 0, SolveLimits::default()).is_err());
    }

    #[test]
    fn packed_addition_and_xor_match_the_expected_transition() {
        let q = packed_signal("q", 8);
        let incremented = packed_binary("+", q.clone(), packed_literal("8'h01", 8), 8);
        let next = packed_binary("^", incremented, packed_literal("8'h02", 8), 8);
        let mut module = TIRModule {
            name: "packed_arithmetic".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![
                bit("clk", "input"),
                TIRSignal {
                    name: "q".into(),
                    width: 8,
                    role: "state".into(),
                    ..TIRSignal::default()
                },
            ],
            initial_values: vec![TIRInitialValue::new_packed(
                "q".into(),
                PackedValue::new(8, 0).unwrap(),
                SourceLocation::default(),
            )],
            next_state_equations: vec![TIREquation {
                target: "q".into(),
                target_width: 8,
                expression: next,
                ..TIREquation::default()
            }],
            ..TIRModule::default()
        };
        module.properties.push(assertion(packed_binary(
            "==",
            q,
            packed_literal("8'h00", 8),
            1,
        )));

        let result = check_direct_assertion(&module, "p_safe", 1, SolveLimits::default()).unwrap();
        assert_eq!(result.status, SatStatus::Satisfiable);
        assert_eq!(result.counterexample_frame, Some(1));
        assert_eq!(
            result
                .counterexample_signal_values
                .iter()
                .find(|(name, _)| name == "q")
                .map(|(_, value)| *value),
            Some(3)
        );
    }

    #[test]
    fn packed_unsigned_comparisons_match_every_two_bit_pair() {
        for operator in ["==", "!=", "<", "<=", ">", ">="] {
            for left_value in 0..4_u64 {
                for right_value in 0..4_u64 {
                    let mut builder = CnfBuilder::new();
                    let left: Vec<_> = (0..2)
                        .map(|_| BoolValue::Literal(builder.new_variable().unwrap()))
                        .collect();
                    let right: Vec<_> = (0..2)
                        .map(|_| BoolValue::Literal(builder.new_variable().unwrap()))
                        .collect();
                    constrain_word(&mut builder, &left, left_value);
                    constrain_word(&mut builder, &right, right_value);
                    let result = compare_vectors(&mut builder, &left, &right, operator).unwrap();
                    let expected = match operator {
                        "==" => left_value == right_value,
                        "!=" => left_value != right_value,
                        "<" => left_value < right_value,
                        "<=" => left_value <= right_value,
                        ">" => left_value > right_value,
                        ">=" => left_value >= right_value,
                        _ => unreachable!(),
                    };
                    assert_eq!(
                        output_status(&builder, &[result], u64::from(expected)),
                        SatStatus::Satisfiable,
                        "expected result: {left_value} {operator} {right_value}"
                    );
                    assert_eq!(
                        output_status(&builder, &[result], u64::from(!expected)),
                        SatStatus::Unsatisfiable,
                        "wrong result must be impossible: {left_value} {operator} {right_value}"
                    );
                }
            }
        }
    }

    #[test]
    fn packed_addition_and_subtraction_match_every_two_bit_pair() {
        for subtract in [false, true] {
            for left_value in 0..4_u64 {
                for right_value in 0..4_u64 {
                    let mut builder = CnfBuilder::new();
                    let left: Vec<_> = (0..2)
                        .map(|_| BoolValue::Literal(builder.new_variable().unwrap()))
                        .collect();
                    let right: Vec<_> = (0..2)
                        .map(|_| BoolValue::Literal(builder.new_variable().unwrap()))
                        .collect();
                    constrain_word(&mut builder, &left, left_value);
                    constrain_word(&mut builder, &right, right_value);
                    let result = add_vectors(&mut builder, &left, &right, subtract).unwrap();
                    let expected = if subtract {
                        left_value.wrapping_sub(right_value) & 3
                    } else {
                        left_value.wrapping_add(right_value) & 3
                    };
                    for possible in 0..4_u64 {
                        let status = output_status(&builder, &result, possible);
                        assert_eq!(
                            status,
                            if possible == expected {
                                SatStatus::Satisfiable
                            } else {
                                SatStatus::Unsatisfiable
                            },
                            "incorrect two-bit arithmetic result: {left_value} {} {right_value} = {possible}",
                            if subtract { "-" } else { "+" }
                        );
                    }
                }
            }
        }
    }

    #[test]
    fn packed_multiplication_matches_all_three_and_four_bit_pairs_in_cnf_and_replay() {
        for width in [3, 4] {
            let expression = packed_binary(
                "*",
                packed_signal("a", width),
                packed_signal("b", width),
                width,
            );
            let mut builder = CnfBuilder::new();
            let input_bits: Vec<_> = (0..2 * width)
                .map(|_| BoolValue::Literal(builder.new_variable().unwrap()))
                .collect();
            let signal_layouts = HashMap::from([
                (
                    "a",
                    SignalLayout {
                        offset: 0,
                        width: width as usize,
                    },
                ),
                (
                    "b",
                    SignalLayout {
                        offset: width as usize,
                        width: width as usize,
                    },
                ),
            ]);
            let replay_indices = HashMap::from([("a", 0_usize), ("b", 1_usize)]);
            let product =
                encode_expression(&expression, &input_bits, &signal_layouts, &mut builder)
                    .expect("packed multiplication must lower to CNF");
            let unconstrained = builder.clone();
            let value_count = 1_u64 << width;
            let mask = value_count - 1;

            for left in 0..value_count {
                for right in 0..value_count {
                    let expected = left.wrapping_mul(right) & mask;
                    assert_eq!(
                        evaluate_expression(&expression, &[left, right], &replay_indices).unwrap(),
                        expected,
                        "{width}-bit replay product {left} * {right}"
                    );

                    let mut possible = unconstrained.clone();
                    constrain_word(&mut possible, &input_bits[..width as usize], left);
                    constrain_word(&mut possible, &input_bits[width as usize..], right);
                    constrain_word(&mut possible, &product, expected);
                    assert_eq!(
                        q3aformal_sat::solve_cnf(&possible.finish(), SolveLimits::default(), &[])
                            .unwrap()
                            .status,
                        SatStatus::Satisfiable,
                        "expected {width}-bit product {left} * {right} = {expected}"
                    );

                    let mut impossible = unconstrained.clone();
                    constrain_word(&mut impossible, &input_bits[..width as usize], left);
                    constrain_word(&mut impossible, &input_bits[width as usize..], right);
                    constrain_word(&mut impossible, &product, expected ^ 1);
                    assert_eq!(
                        q3aformal_sat::solve_cnf(
                            &impossible.finish(),
                            SolveLimits::default(),
                            &[],
                        )
                        .unwrap()
                        .status,
                        SatStatus::Unsatisfiable,
                        "wrong {width}-bit product must be impossible for {left} * {right}"
                    );
                }
            }
        }
    }

    #[test]
    fn stateless_pdr_certification_requires_only_an_empty_invariant() {
        let mut module = TIRModule {
            name: "stateless_safe".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![bit("clk", "input"), bit("req", "input")],
            ..TIRModule::default()
        };
        let predicate = binary("==", signal("req"), signal("req"));
        let mut property = assertion(predicate.clone());
        property.antecedent.automaton = TIRSequenceAutomaton {
            state_count: 2,
            start_state: 0,
            accepting_state: 1,
            transitions: vec![TIRSequenceTransition {
                source_state: 0,
                target_state: 1,
                repeat_min: 1,
                repeat_max: 1,
                predicate,
                ..TIRSequenceTransition::default()
            }],
        };
        module.properties.push(property);
        let empty = crate::PdrInvariant::new();
        let certificate = crate::certify_direct_pdr_invariant(
            &module,
            "p_safe",
            &empty,
            8,
            SolveLimits::default(),
        )
        .unwrap();
        assert_eq!(
            certificate.conclusion,
            crate::PdrCertificationConclusion::CertifiedForTir
        );
        assert_eq!(certificate.drat_checked_queries, 1);
        for invalid in [
            crate::PdrInvariant::from([vec![1]]),
            crate::PdrInvariant::from([vec![]]),
        ] {
            let error = crate::regenerate_product_pdr_obligations(&module, "p_safe", &invalid)
                .err()
                .expect("stateless invariant may not constrain a nonexistent state");
            assert!(
                error
                    .to_string()
                    .contains("stateless PDR requires an empty invariant"),
                "{error}"
            );
        }
    }

    #[test]
    fn clock_assumptions_and_malformed_implications_fail_closed() {
        let mut module = TIRModule {
            name: "unsupported_property_forms".into(),
            semantic_profile: "Q3A-P0-R0.9.1".into(),
            clocks: vec!["clk".into()],
            signals: vec![bit("clk", "input"), bit("req", "input")],
            ..TIRModule::default()
        };
        module.properties.push(assertion(signal("req")));
        let mut assumption = assertion(signal("clk"));
        assumption.name = "a_clock".into();
        assumption.kind = "assume".into();
        module.properties.push(assumption);
        assert!(check_direct_assertion(&module, "p_safe", 0, SolveLimits::default()).is_err());

        module.properties.pop();
        let property = &mut module.properties[0];
        property.implication = "overlapped".into();
        property.consequent = Some(TIRSequence::default());
        assert!(check_direct_assertion(&module, "p_safe", 0, SolveLimits::default()).is_err());
    }
}
