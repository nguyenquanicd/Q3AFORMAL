//! Initial Rust port of Q3AFORMAL's watched-literal CDCL search core.
//!
//! The initial port includes watched propagation, 1-UIP learning, standalone
//! DRAT streaming, assumptions for ordinary SAT queries, and bounded search.
//! Incremental learning, complete capacity-aware memory accounting, and
//! spill-to-disk solver-state support remain open. The proof-recording entry
//! point can poll a host memory callback before initial solver state, conflict
//! analysis, and selected learned-clause vector growth; it does not intercept
//! every individual allocation.

use crate::{Cnf, Literal};
use std::collections::HashMap;
use std::io::Write;

const NO_LINK: u32 = u32::MAX;
const NO_CLAUSE: u32 = u32::MAX;
const WATCH_POSITION_OVERFLOW: u8 = u8::MAX;

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum SatStatus {
    Satisfiable,
    Unsatisfiable,
    Unknown,
}

#[derive(Clone, Copy, Debug, Default, Eq, PartialEq)]
pub struct SolveLimits {
    /// Zero means unlimited.
    pub decisions: u64,
    /// Zero means unlimited. This counts propagated trail assignments.
    pub propagations: u64,
    /// Enable deterministic geometric restarts, as in the C++ solver.
    pub restart_search: bool,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct SolveResult {
    pub status: SatStatus,
    /// Index zero is unused. Values are -1 (unassigned), 0 (false), 1 (true).
    pub assignment: Vec<i8>,
    pub decisions: u64,
    pub propagations: u64,
    pub conflicts: u64,
    pub learned_clauses: u64,
    pub backjumps: u64,
    pub nonchronological_backjumps: u64,
    pub restarts: u64,
    /// Number of DRAT records successfully streamed for a complete UNSAT
    /// result. Zero for ordinary solves, SAT, UNKNOWN, or an incomplete proof.
    pub proof_record_count: u64,
    pub limit_reason: Option<&'static str>,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub enum SolverError {
    InvalidAssumption(Literal),
    ClauseIndexLimit,
    ClauseWidthLimit,
    ProofAssumptionsUnsupported,
    ProofOutputFailed(String),
    MemoryBudget(String),
    AllocationFailed(&'static str),
    SearchInvariant(&'static str),
}

impl std::fmt::Display for SolverError {
    fn fmt(&self, formatter: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::InvalidAssumption(literal) => {
                write!(
                    formatter,
                    "SAT assumption references an invalid variable: {literal}"
                )
            }
            Self::ClauseIndexLimit => {
                formatter.write_str("SAT clause index exceeds the compact watch-link range")
            }
            Self::ClauseWidthLimit => {
                formatter.write_str("SAT clause width exceeds the supported watch-position range")
            }
            Self::ProofAssumptionsUnsupported => formatter
                .write_str("DRAT recording requires assumptions to be encoded as CNF unit clauses"),
            Self::ProofOutputFailed(message) => {
                write!(formatter, "DRAT proof output failed: {message}")
            }
            Self::MemoryBudget(message) => formatter.write_str(message),
            Self::AllocationFailed(message) => formatter.write_str(message),
            Self::SearchInvariant(message) => formatter.write_str(message),
        }
    }
}

impl std::error::Error for SolverError {}

#[derive(Debug)]
struct WatchPositions {
    compact: Vec<[u8; 2]>,
    overflow: HashMap<usize, u32>,
}

impl WatchPositions {
    fn with_capacity(capacity: usize) -> Self {
        Self {
            compact: Vec::with_capacity(capacity),
            overflow: HashMap::new(),
        }
    }

    fn len(&self) -> usize {
        self.compact.len()
    }

    fn add(&mut self, second: usize) -> Result<(), SolverError> {
        let clause = self.compact.len();
        let mut positions = [0, 0];
        if second >= usize::from(WATCH_POSITION_OVERFLOW) {
            positions[1] = WATCH_POSITION_OVERFLOW;
            self.overflow.try_reserve(1).map_err(|_| {
                SolverError::AllocationFailed("SAT watch-position map allocation failed")
            })?;
            self.overflow.insert(clause * 2 + 1, second as u32);
        } else {
            positions[1] = second as u8;
        }
        self.compact
            .try_reserve_exact(1)
            .map_err(|_| SolverError::AllocationFailed("SAT watch-position allocation failed"))?;
        self.compact.push(positions);
        Ok(())
    }

    fn pending_add_bytes(&self) -> u64 {
        capacity_growth_bytes(&self.compact, 1)
    }

    fn get(&self, clause: usize, slot: usize) -> usize {
        let compact = self.compact[clause][slot];
        if compact == WATCH_POSITION_OVERFLOW {
            self.overflow[&(clause * 2 + slot)] as usize
        } else {
            usize::from(compact)
        }
    }

    fn set(&mut self, clause: usize, slot: usize, position: usize) {
        let key = clause * 2 + slot;
        if position >= usize::from(WATCH_POSITION_OVERFLOW) {
            self.compact[clause][slot] = WATCH_POSITION_OVERFLOW;
            self.overflow.insert(key, position as u32);
        } else {
            self.compact[clause][slot] = position as u8;
            self.overflow.remove(&key);
        }
    }
}

struct Engine<'a> {
    cnf: &'a Cnf,
    base_clause_count: usize,
    learned_offsets: Vec<usize>,
    learned_literals: Vec<Literal>,
    watch_positions: WatchPositions,
    watch_heads: Vec<u32>,
    watch_next: Vec<u32>,
    assignment: Vec<i8>,
    decision_level: Vec<u32>,
    reason: Vec<u32>,
    activity: Vec<u64>,
    trail: Vec<Literal>,
    trail_limits: Vec<usize>,
    propagation_head: usize,
    next_unassigned: usize,
    saved_phase: Vec<i8>,
    limits: SolveLimits,
    result: SolveResult,
}

enum Propagation {
    Stable,
    Conflict(usize),
    LimitReached,
}

fn variable(literal: Literal) -> usize {
    literal.unsigned_abs() as usize
}

fn literal_index(literal: Literal) -> usize {
    (variable(literal) - 1) * 2 + usize::from(literal < 0)
}

fn empty_result(variable_count: u32, status: SatStatus) -> SolveResult {
    SolveResult {
        status,
        assignment: vec![-1; variable_count as usize + 1],
        decisions: 0,
        propagations: 0,
        conflicts: 0,
        learned_clauses: 0,
        backjumps: 0,
        nonchronological_backjumps: 0,
        restarts: 0,
        proof_record_count: 0,
        limit_reason: None,
    }
}

struct DratRecorder<'a> {
    output: &'a mut dyn Write,
    record_limit: u64,
    records: u64,
}

fn record_drat_clause(
    recorder: &mut Option<DratRecorder<'_>>,
    result: &mut SolveResult,
    clause: &[Literal],
) -> Result<bool, SolverError> {
    let Some(recorder) = recorder else {
        return Ok(true);
    };
    if recorder.record_limit != 0 && recorder.records >= recorder.record_limit {
        result.limit_reason = Some("sat_proof_records");
        return Ok(false);
    }
    for literal in clause {
        write!(recorder.output, "{literal} ")
            .map_err(|error| SolverError::ProofOutputFailed(error.to_string()))?;
    }
    recorder
        .output
        .write_all(b"0\n")
        .map_err(|error| SolverError::ProofOutputFailed(error.to_string()))?;
    recorder.records += 1;
    result.proof_record_count = recorder.records;
    Ok(true)
}

fn discard_partial_drat(recorder: &mut Option<DratRecorder<'_>>, result: &mut SolveResult) {
    if let Some(recorder) = recorder {
        recorder.records = 0;
    }
    result.proof_record_count = 0;
}

fn finish_unsat(
    recorder: &mut Option<DratRecorder<'_>>,
    result: &mut SolveResult,
) -> Result<(), SolverError> {
    if recorder.is_some() && !record_drat_clause(recorder, result, &[])? {
        result.status = SatStatus::Unknown;
        result.limit_reason = Some("sat_proof_records");
        discard_partial_drat(recorder, result);
    } else {
        result.status = SatStatus::Unsatisfiable;
    }
    Ok(())
}

/// Solve a normalized CNF with Q3AFORMAL's initial Rust CDCL core.
///
/// This implements watched propagation, 1-UIP learning, deterministic
/// activity selection, assumptions, decision/propagation limits, and optional
/// restarts. For a standalone CNF proof, use [`solve_cnf_with_drat`]. The Rust
/// SAT library is not wired into the product CLI or PDR engine yet.
pub fn solve_cnf(
    cnf: &Cnf,
    limits: SolveLimits,
    assumptions: &[Literal],
) -> Result<SolveResult, SolverError> {
    solve_cnf_internal(cnf, limits, assumptions, None, 0, None)
}

/// Solve a standalone CNF and stream a DRAT refutation as textual records.
///
/// The output is complete only when the returned status is `Unsatisfiable`
/// and `proof_record_count` is nonzero. Discard staged output on every other
/// status and on any returned error. Temporary assumptions are rejected;
/// encode them as unit clauses in the input CNF instead. A zero record limit
/// means unlimited.
pub fn solve_cnf_with_drat<W: Write>(
    cnf: &Cnf,
    limits: SolveLimits,
    assumptions: &[Literal],
    proof_record_limit: u64,
    output: &mut W,
) -> Result<SolveResult, SolverError> {
    if !assumptions.is_empty() {
        return Err(SolverError::ProofAssumptionsUnsupported);
    }
    solve_cnf_internal(
        cnf,
        limits,
        assumptions,
        Some(output),
        proof_record_limit,
        None,
    )
}

/// Solve a standalone CNF and stream DRAT while checking memory headroom at
/// initialization and before conflict-analysis and learned-clause growth.
pub fn solve_cnf_with_drat_memory<W, F>(
    cnf: &Cnf,
    limits: SolveLimits,
    assumptions: &[Literal],
    proof_record_limit: u64,
    output: &mut W,
    mut memory_check: F,
) -> Result<SolveResult, SolverError>
where
    W: Write,
    F: FnMut(u64) -> Result<(), String>,
{
    if !assumptions.is_empty() {
        return Err(SolverError::ProofAssumptionsUnsupported);
    }
    solve_cnf_internal(
        cnf,
        limits,
        assumptions,
        Some(output),
        proof_record_limit,
        Some(&mut memory_check),
    )
}

fn solve_cnf_internal(
    cnf: &Cnf,
    limits: SolveLimits,
    assumptions: &[Literal],
    proof_output: Option<&mut dyn Write>,
    proof_record_limit: u64,
    mut memory_check: Option<&mut dyn FnMut(u64) -> Result<(), String>>,
) -> Result<SolveResult, SolverError> {
    let mut proof = proof_output.map(|output| DratRecorder {
        output,
        record_limit: proof_record_limit,
        records: 0,
    });
    for &literal in assumptions {
        if literal == 0 || variable(literal) > cnf.variable_count as usize {
            return Err(SolverError::InvalidAssumption(literal));
        }
    }
    if cnf.contains_empty_clause {
        let mut result = empty_result(cnf.variable_count, SatStatus::Unsatisfiable);
        result.conflicts = 1;
        finish_unsat(&mut proof, &mut result)?;
        return Ok(result);
    }
    if cnf.clause_count() > (u32::MAX as usize / 2) {
        return Err(SolverError::ClauseIndexLimit);
    }

    checkpoint_memory(&mut memory_check, estimated_solver_bytes(cnf))?;
    let variable_slots = cnf.variable_count as usize + 1;
    let base_clause_count = cnf.clause_count();
    let mut watch_positions = WatchPositions::with_capacity(base_clause_count);
    let mut watch_heads = vec![NO_LINK; cnf.variable_count as usize * 2];
    let mut watch_next = vec![NO_LINK; base_clause_count * 2];

    for clause_index in 0..base_clause_count {
        let clause = cnf
            .clause(clause_index)
            .expect("clause count is consistent");
        if clause.len() > u32::MAX as usize {
            return Err(SolverError::ClauseWidthLimit);
        }
        watch_positions.add(usize::from(clause.len() > 1))?;
        if clause.len() > 1 {
            attach(
                &mut watch_heads,
                &mut watch_next,
                clause_index,
                0,
                clause[0],
            );
            attach(
                &mut watch_heads,
                &mut watch_next,
                clause_index,
                1,
                clause[1],
            );
        }
    }

    let mut engine = Engine {
        cnf,
        base_clause_count,
        learned_offsets: Vec::new(),
        learned_literals: Vec::new(),
        watch_positions,
        watch_heads,
        watch_next,
        assignment: vec![-1; variable_slots],
        decision_level: vec![0; variable_slots],
        reason: vec![NO_CLAUSE; variable_slots],
        activity: vec![0; variable_slots],
        trail: Vec::with_capacity(cnf.variable_count as usize),
        trail_limits: Vec::new(),
        propagation_head: 0,
        next_unassigned: 1,
        saved_phase: if limits.restart_search {
            vec![1; variable_slots]
        } else {
            Vec::new()
        },
        limits,
        result: empty_result(cnf.variable_count, SatStatus::Unknown),
    };

    for clause_index in 0..base_clause_count {
        let clause = cnf
            .clause(clause_index)
            .expect("clause count is consistent");
        if clause.len() == 1 && !engine.enqueue(clause[0], clause_index as u32) {
            engine.result.conflicts = 1;
            finish_unsat(&mut proof, &mut engine.result)?;
            return Ok(engine.finish());
        }
    }
    for &literal in assumptions {
        if !engine.enqueue(literal, NO_CLAUSE) {
            engine.result.conflicts = 1;
            finish_unsat(&mut proof, &mut engine.result)?;
            return Ok(engine.finish());
        }
    }

    match engine.propagate() {
        Propagation::Stable => {}
        Propagation::LimitReached => {
            engine.unknown("sat_propagations");
            discard_partial_drat(&mut proof, &mut engine.result);
            return Ok(engine.finish());
        }
        Propagation::Conflict(_) => {
            engine.result.conflicts = 1;
            finish_unsat(&mut proof, &mut engine.result)?;
            return Ok(engine.finish());
        }
    }

    let mut seen = vec![0_u8; variable_slots];
    let mut restart_interval = 64_u64;
    let mut next_restart = restart_interval;

    loop {
        match engine.propagate() {
            Propagation::Stable => {}
            Propagation::LimitReached => {
                engine.unknown("sat_propagations");
                discard_partial_drat(&mut proof, &mut engine.result);
                return Ok(engine.finish());
            }
            Propagation::Conflict(conflict_clause) => {
                engine.result.conflicts += 1;
                if engine.trail_limits.is_empty() {
                    finish_unsat(&mut proof, &mut engine.result)?;
                    return Ok(engine.finish());
                }
                checkpoint_memory(
                    &mut memory_check,
                    u64::from(cnf.variable_count)
                        .saturating_add(1)
                        .saturating_mul(std::mem::size_of::<Literal>() as u64),
                )?;
                let (learned, target_level) =
                    engine.analyze_conflict(conflict_clause, &mut seen)?;
                let current_level = engine.trail_limits.len();
                if target_level < current_level {
                    engine.result.backjumps += 1;
                    if current_level - target_level > 1 {
                        engine.result.nonchronological_backjumps += 1;
                    }
                }
                engine.backtrack(target_level)?;
                let learned_pending = engine.learned_append_pending_bytes(&learned);
                checkpoint_memory(&mut memory_check, learned_pending)?;
                let learned_clause = engine.append_learned(&learned)?;
                engine.result.learned_clauses += 1;
                if !record_drat_clause(&mut proof, &mut engine.result, &learned)? {
                    engine.unknown("sat_proof_records");
                    discard_partial_drat(&mut proof, &mut engine.result);
                    return Ok(engine.finish());
                }
                if !engine.enqueue(learned[0], learned_clause as u32) {
                    return Err(SolverError::SearchInvariant(
                        "SAT learned clause was not asserting after backtracking",
                    ));
                }
                if engine.limits.restart_search && engine.result.conflicts >= next_restart {
                    if !engine.trail_limits.is_empty() {
                        engine.backtrack(0)?;
                        engine.result.restarts += 1;
                    }
                    restart_interval = (restart_interval + restart_interval / 2).min(1024);
                    next_restart = engine.result.conflicts + restart_interval;
                }
                continue;
            }
        }

        let selected = if engine.result.conflicts == 0 {
            engine.next_unassigned()
        } else {
            engine.strongest_unassigned()
        };
        if selected == 0 {
            if !engine.model_satisfies(assumptions) {
                return Err(SolverError::SearchInvariant(
                    "SAT solver produced a model that violates a clause or assumption",
                ));
            }
            engine.result.status = SatStatus::Satisfiable;
            discard_partial_drat(&mut proof, &mut engine.result);
            return Ok(engine.finish());
        }
        if engine.limits.decisions != 0 && engine.result.decisions >= engine.limits.decisions {
            engine.unknown("sat_decisions");
            discard_partial_drat(&mut proof, &mut engine.result);
            return Ok(engine.finish());
        }

        let positive = if !engine.saved_phase.is_empty() {
            engine.saved_phase[selected] != 0
        } else {
            true
        };
        let decision = if positive {
            selected as Literal
        } else {
            -(selected as Literal)
        };
        engine.trail_limits.push(engine.trail.len());
        engine.result.decisions += 1;
        if !engine.enqueue(decision, NO_CLAUSE) {
            return Err(SolverError::SearchInvariant(
                "SAT decision contradicted an assigned variable",
            ));
        }
    }
}

fn checkpoint_memory(
    checker: &mut Option<&mut dyn FnMut(u64) -> Result<(), String>>,
    pending: u64,
) -> Result<(), SolverError> {
    if let Some(checker) = checker.as_deref_mut() {
        checker(pending).map_err(SolverError::MemoryBudget)?;
    }
    Ok(())
}

fn estimated_solver_bytes(cnf: &Cnf) -> u64 {
    let variables = u64::from(cnf.variable_count).saturating_add(1);
    let clauses = cnf.clause_count() as u64;
    let literals = (0..cnf.clause_count()).fold(0_u64, |total, index| {
        total.saturating_add(cnf.clause(index).map_or(0, |clause| clause.len() as u64))
    });
    variables
        .saturating_mul(32)
        .saturating_add(clauses.saturating_mul(48))
        .saturating_add(literals.saturating_mul(16))
}

fn capacity_growth_bytes<T>(values: &Vec<T>, additional: usize) -> u64 {
    let needed = values.len().saturating_add(additional);
    needed
        .saturating_sub(values.capacity())
        .saturating_mul(std::mem::size_of::<T>()) as u64
}

fn reserve_exact<T>(values: &mut Vec<T>, additional: usize) -> Result<(), SolverError> {
    values
        .try_reserve_exact(additional)
        .map_err(|_| SolverError::AllocationFailed("SAT solver vector allocation failed"))
}

fn attach(heads: &mut [u32], next: &mut [u32], clause: usize, slot: usize, literal: Literal) {
    let link = (clause * 2 + slot) as u32;
    let index = literal_index(literal);
    next[link as usize] = heads[index];
    heads[index] = link;
}

impl Engine<'_> {
    fn finish(mut self) -> SolveResult {
        self.result.assignment = self.assignment;
        self.result
    }

    fn unknown(&mut self, reason: &'static str) {
        self.result.status = SatStatus::Unknown;
        self.result.limit_reason = Some(reason);
    }

    fn clause_len(&self, clause: usize) -> usize {
        if clause < self.base_clause_count {
            return self.cnf.clause(clause).expect("base clause exists").len();
        }
        let learned = clause - self.base_clause_count;
        let start = self.learned_offsets[learned];
        let end = self
            .learned_offsets
            .get(learned + 1)
            .copied()
            .unwrap_or(self.learned_literals.len());
        end - start
    }

    fn literal(&self, clause: usize, position: usize) -> Literal {
        if clause < self.base_clause_count {
            return self.cnf.clause(clause).expect("base clause exists")[position];
        }
        let learned = clause - self.base_clause_count;
        self.learned_literals[self.learned_offsets[learned] + position]
    }

    fn value_of(&self, literal: Literal) -> i8 {
        let assigned = self.assignment[variable(literal)];
        if assigned < 0 {
            -1
        } else if (literal > 0) == (assigned != 0) {
            1
        } else {
            0
        }
    }

    fn enqueue(&mut self, literal: Literal, reason: u32) -> bool {
        let existing = self.value_of(literal);
        if existing >= 0 {
            return existing == 1;
        }
        let var = variable(literal);
        self.assignment[var] = i8::from(literal > 0);
        self.decision_level[var] = self.trail_limits.len() as u32;
        self.reason[var] = reason;
        self.trail.push(literal);
        true
    }

    fn propagate(&mut self) -> Propagation {
        while self.propagation_head < self.trail.len() {
            if self.limits.propagations != 0 && self.result.propagations >= self.limits.propagations
            {
                return Propagation::LimitReached;
            }
            let assigned = self.trail[self.propagation_head];
            self.propagation_head += 1;
            self.result.propagations += 1;
            let falsified = -assigned;
            let falsified_index = literal_index(falsified);
            let mut previous = NO_LINK;
            let mut current = self.watch_heads[falsified_index];

            while current != NO_LINK {
                let next = self.watch_next[current as usize];
                let clause = (current / 2) as usize;
                let slot = (current & 1) as usize;
                let false_watch = self.watch_positions.get(clause, slot);
                let other_slot = 1 - slot;
                let other_watch = self.watch_positions.get(clause, other_slot);
                let other_literal = self.literal(clause, other_watch);

                if self.value_of(other_literal) == 1 {
                    previous = current;
                    current = next;
                    continue;
                }

                let len = self.clause_len(clause);
                if len > 2 {
                    let mut replacement = None;
                    for candidate in 0..len {
                        if candidate == false_watch || candidate == other_watch {
                            continue;
                        }
                        if self.value_of(self.literal(clause, candidate)) != 0 {
                            replacement = Some(candidate);
                            break;
                        }
                    }
                    if let Some(position) = replacement {
                        self.watch_positions.set(clause, slot, position);
                        if previous == NO_LINK {
                            self.watch_heads[falsified_index] = next;
                        } else {
                            self.watch_next[previous as usize] = next;
                        }
                        let new_literal = self.literal(clause, position);
                        let new_index = literal_index(new_literal);
                        self.watch_next[current as usize] = self.watch_heads[new_index];
                        self.watch_heads[new_index] = current;
                        current = next;
                        continue;
                    }
                }

                if !self.enqueue(other_literal, clause as u32) {
                    return Propagation::Conflict(clause);
                }
                previous = current;
                current = next;
            }
        }
        Propagation::Stable
    }

    fn next_unassigned(&mut self) -> usize {
        while self.next_unassigned < self.assignment.len()
            && self.assignment[self.next_unassigned] >= 0
        {
            self.next_unassigned += 1;
        }
        if self.next_unassigned < self.assignment.len() {
            self.next_unassigned
        } else {
            0
        }
    }

    fn strongest_unassigned(&self) -> usize {
        let mut selected = 0;
        for variable in 1..self.assignment.len() {
            if self.assignment[variable] < 0
                && (selected == 0 || self.activity[variable] > self.activity[selected])
            {
                selected = variable;
            }
        }
        selected
    }

    fn bump_activity(&mut self, variable: usize) {
        if self.activity[variable] == u64::MAX {
            for score in &mut self.activity {
                *score /= 2;
            }
        }
        self.activity[variable] += 1;
    }

    fn backtrack(&mut self, target_level: usize) -> Result<(), SolverError> {
        if target_level >= self.trail_limits.len() {
            return Err(SolverError::SearchInvariant(
                "SAT conflict analysis requested an invalid backtrack level",
            ));
        }
        let target_size = self.trail_limits[target_level];
        while self.trail.len() > target_size {
            let literal = self.trail.pop().expect("trail length was checked");
            let var = variable(literal);
            if !self.saved_phase.is_empty() {
                self.saved_phase[var] = self.assignment[var];
            }
            self.assignment[var] = -1;
            self.next_unassigned = self.next_unassigned.min(var);
            self.decision_level[var] = 0;
            self.reason[var] = NO_CLAUSE;
        }
        self.trail_limits.truncate(target_level);
        self.propagation_head = self.propagation_head.min(self.trail.len());
        Ok(())
    }

    fn analyze_conflict(
        &mut self,
        conflict_clause: usize,
        seen: &mut [u8],
    ) -> Result<(Vec<Literal>, usize), SolverError> {
        let current_level = self.trail_limits.len() as u32;
        let mut learned = vec![0];
        let mut paths_at_current_level = 0_usize;
        let mut trail_index = self.trail.len();
        let mut resolved = 0;
        let mut clause = conflict_clause;

        loop {
            if clause >= self.watch_positions.len() {
                return Err(SolverError::SearchInvariant(
                    "SAT conflict analysis referenced a missing clause",
                ));
            }
            for position in 0..self.clause_len(clause) {
                let literal = self.literal(clause, position);
                let var = variable(literal);
                if (resolved != 0 && var == variable(resolved))
                    || seen[var] != 0
                    || self.decision_level[var] == 0
                {
                    continue;
                }
                seen[var] = 1;
                self.bump_activity(var);
                if self.decision_level[var] == current_level {
                    paths_at_current_level += 1;
                } else {
                    learned.push(literal);
                }
            }

            loop {
                if trail_index == 0 {
                    return Err(SolverError::SearchInvariant(
                        "SAT conflict analysis exhausted the assignment trail",
                    ));
                }
                trail_index -= 1;
                resolved = self.trail[trail_index];
                if seen[variable(resolved)] != 0 {
                    break;
                }
            }
            let resolved_variable = variable(resolved);
            seen[resolved_variable] = 0;
            if paths_at_current_level == 0 {
                return Err(SolverError::SearchInvariant(
                    "SAT conflict analysis found no current-level path",
                ));
            }
            paths_at_current_level -= 1;
            if paths_at_current_level == 0 {
                break;
            }
            let reason = self.reason[resolved_variable];
            if reason == NO_CLAUSE {
                return Err(SolverError::SearchInvariant(
                    "SAT conflict analysis reached a decision before the UIP",
                ));
            }
            clause = reason as usize;
        }

        learned[0] = -resolved;
        let mut backtrack_level = 0;
        if learned.len() > 1 {
            for &literal in learned.iter().skip(1) {
                seen[variable(literal)] = 0;
            }
            let mut highest = 1;
            for index in 1..learned.len() {
                let level = self.decision_level[variable(learned[index])];
                if level as usize > backtrack_level {
                    backtrack_level = level as usize;
                    highest = index;
                }
            }
            learned.swap(1, highest);
        }
        Ok((learned, backtrack_level))
    }

    fn append_learned(&mut self, clause: &[Literal]) -> Result<usize, SolverError> {
        let clause_index = self.base_clause_count + self.learned_offsets.len();
        if clause_index > (u32::MAX as usize / 2) {
            return Err(SolverError::ClauseIndexLimit);
        }
        if clause.len() > u32::MAX as usize {
            return Err(SolverError::ClauseWidthLimit);
        }
        let required_watch_links = (clause_index + 1).saturating_mul(2);
        let watch_links_to_add = required_watch_links.saturating_sub(self.watch_next.len());
        reserve_exact(&mut self.learned_offsets, 1)?;
        reserve_exact(&mut self.learned_literals, clause.len())?;
        reserve_exact(&mut self.watch_next, watch_links_to_add)?;
        self.learned_offsets.push(self.learned_literals.len());
        self.learned_literals.extend_from_slice(clause);
        self.watch_positions.add(usize::from(clause.len() > 1))?;
        self.watch_next.resize(required_watch_links, NO_LINK);
        if clause.len() > 1 {
            attach(
                &mut self.watch_heads,
                &mut self.watch_next,
                clause_index,
                0,
                clause[0],
            );
            attach(
                &mut self.watch_heads,
                &mut self.watch_next,
                clause_index,
                1,
                clause[1],
            );
        }
        Ok(clause_index)
    }

    fn learned_append_pending_bytes(&self, clause: &[Literal]) -> u64 {
        let clause_index = self.base_clause_count + self.learned_offsets.len();
        capacity_growth_bytes(&self.learned_offsets, 1)
            .saturating_add(capacity_growth_bytes(&self.learned_literals, clause.len()))
            .saturating_add(capacity_growth_bytes(
                &self.watch_next,
                (clause_index + 1)
                    .saturating_mul(2)
                    .saturating_sub(self.watch_next.len()),
            ))
            .saturating_add(self.watch_positions.pending_add_bytes())
    }

    fn model_satisfies(&self, assumptions: &[Literal]) -> bool {
        for clause in 0..self.watch_positions.len() {
            let mut satisfied = false;
            for position in 0..self.clause_len(clause) {
                if self.value_of(self.literal(clause, position)) == 1 {
                    satisfied = true;
                    break;
                }
            }
            if !satisfied {
                return false;
            }
        }
        assumptions
            .iter()
            .all(|&literal| self.value_of(literal) == 1)
    }
}

#[cfg(test)]
mod tests {
    use super::{SatStatus, SolveLimits, SolverError, solve_cnf, solve_cnf_with_drat};
    use crate::{
        DratLimits, artifact_metadata_for_inputs, read_dimacs, verify_drat,
        verify_drat_artifact_for_inputs, write_drat_artifact_stream,
    };
    use std::io::{self, Cursor, Write};

    fn status(cnf: &[u8], assumptions: &[i32], limits: SolveLimits) -> SatStatus {
        let parsed = read_dimacs(cnf).unwrap();
        solve_cnf(&parsed, limits, assumptions).unwrap().status
    }

    fn brute_force_satisfiable(variable_count: usize, clauses: &[Vec<i32>]) -> bool {
        (0..(1_usize << variable_count)).any(|assignment| {
            clauses.iter().all(|clause| {
                clause.iter().any(|&literal| {
                    let variable = literal.unsigned_abs() as usize - 1;
                    let value = (assignment >> variable) & 1 != 0;
                    value == (literal > 0)
                })
            })
        })
    }

    #[test]
    fn solves_unit_binary_empty_and_empty_formula_cases() {
        assert_eq!(
            status(b"p cnf 2 1\n1 2 0\n", &[], SolveLimits::default()),
            SatStatus::Satisfiable
        );
        assert_eq!(
            status(b"p cnf 1 2\n1 0\n-1 0\n", &[], SolveLimits::default()),
            SatStatus::Unsatisfiable
        );
        assert_eq!(
            status(
                b"p cnf 2 4\n1 2 0\n1 -2 0\n-1 2 0\n-1 -2 0\n",
                &[],
                SolveLimits::default()
            ),
            SatStatus::Unsatisfiable
        );
        assert_eq!(
            status(b"p cnf 0 0\n", &[], SolveLimits::default()),
            SatStatus::Satisfiable
        );
        assert_eq!(
            status(b"p cnf 0 1\n0\n", &[], SolveLimits::default()),
            SatStatus::Unsatisfiable
        );
    }

    #[test]
    fn assumptions_and_resource_limits_produce_expected_outcomes() {
        assert_eq!(
            status(b"p cnf 2 1\n1 2 0\n", &[-1, -2], SolveLimits::default()),
            SatStatus::Unsatisfiable
        );
        assert_eq!(
            status(
                b"p cnf 2 1\n1 2 0\n",
                &[],
                SolveLimits {
                    decisions: 1,
                    ..SolveLimits::default()
                }
            ),
            SatStatus::Unknown
        );
        assert_eq!(
            status(
                b"p cnf 2 2\n1 0\n2 0\n",
                &[],
                SolveLimits {
                    propagations: 1,
                    ..SolveLimits::default()
                }
            ),
            SatStatus::Unknown
        );

        let cnf = read_dimacs(b"p cnf 1 0\n").unwrap();
        assert_eq!(
            solve_cnf(&cnf, SolveLimits::default(), &[2]),
            Err(SolverError::InvalidAssumption(2))
        );
    }

    #[test]
    fn matches_cpp_reference_status_and_core_counters_on_recorded_cnf_shapes() {
        let parsed = read_dimacs(b"p cnf 2 2\n1 2 0\n-1 2 0\n").unwrap();
        let sat = solve_cnf(&parsed, SolveLimits::default(), &[]).unwrap();
        assert_eq!(sat.status, SatStatus::Satisfiable);
        assert_eq!(sat.assignment, vec![-1, 1, 1]);
        assert_eq!((sat.decisions, sat.propagations, sat.conflicts), (1, 2, 0));

        let parsed = read_dimacs(b"p cnf 2 4\n1 2 0\n1 -2 0\n-1 2 0\n-1 -2 0\n").unwrap();
        let unsat = solve_cnf(&parsed, SolveLimits::default(), &[]).unwrap();
        assert_eq!(unsat.status, SatStatus::Unsatisfiable);
        assert_eq!(
            (
                unsat.decisions,
                unsat.propagations,
                unsat.conflicts,
                unsat.learned_clauses,
                unsat.backjumps,
            ),
            (1, 2, 2, 1, 1)
        );

        let parsed = read_dimacs(b"p cnf 2 1\n1 2 0\n").unwrap();
        let unknown = solve_cnf(
            &parsed,
            SolveLimits {
                decisions: 1,
                ..SolveLimits::default()
            },
            &[],
        )
        .unwrap();
        assert_eq!(unknown.status, SatStatus::Unknown);
        assert_eq!((unknown.decisions, unknown.propagations), (1, 1));

        let parsed = read_dimacs(b"p cnf 2 2\n1 0\n2 0\n").unwrap();
        let limited = solve_cnf(
            &parsed,
            SolveLimits {
                propagations: 1,
                ..SolveLimits::default()
            },
            &[],
        )
        .unwrap();
        assert_eq!(limited.status, SatStatus::Unknown);
        assert_eq!(limited.propagations, 1);

        let parsed = read_dimacs(b"p cnf 2 1\n1 2 0\n").unwrap();
        let assumed = solve_cnf(&parsed, SolveLimits::default(), &[-1, -2]).unwrap();
        assert_eq!(assumed.status, SatStatus::Unsatisfiable);
        assert_eq!((assumed.propagations, assumed.conflicts), (1, 1));
    }

    #[test]
    fn exhaustive_two_variable_formulas_match_independent_truth_tables() {
        let candidate_clauses = [
            vec![1],
            vec![-1],
            vec![2],
            vec![-2],
            vec![1, 2],
            vec![1, -2],
            vec![-1, 2],
            vec![-1, -2],
        ];
        for mask in 0_u16..256 {
            let clauses: Vec<Vec<i32>> = candidate_clauses
                .iter()
                .enumerate()
                .filter(|(bit, _)| mask & (1 << bit) != 0)
                .map(|(_, clause)| clause.clone())
                .collect();
            let mut source = format!("p cnf 2 {}\n", clauses.len());
            for clause in &clauses {
                for literal in clause {
                    source.push_str(&format!("{literal} "));
                }
                source.push_str("0\n");
            }
            let expected = if brute_force_satisfiable(2, &clauses) {
                SatStatus::Satisfiable
            } else {
                SatStatus::Unsatisfiable
            };
            assert_eq!(
                status(source.as_bytes(), &[], SolveLimits::default()),
                expected,
                "mask {mask:#010b}"
            );
        }
    }

    #[test]
    fn deterministic_three_variable_formulas_match_independent_truth_tables() {
        let mut state = 0x6a09_e667_f3bc_c909_u64;
        let mut next = || {
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            state
        };
        for sample in 0..4096 {
            let clause_count = (next() % 10) as usize;
            let mut clauses = Vec::with_capacity(clause_count);
            for _ in 0..clause_count {
                let mut clause = Vec::with_capacity(3);
                for variable in 1..=3 {
                    match next() % 3 {
                        1 => clause.push(variable),
                        2 => clause.push(-variable),
                        _ => {}
                    }
                }
                if clause.is_empty() {
                    clause.push(((next() % 3) + 1) as i32);
                }
                clauses.push(clause);
            }
            let mut source = format!("p cnf 3 {}\n", clauses.len());
            for clause in &clauses {
                for literal in clause {
                    source.push_str(&format!("{literal} "));
                }
                source.push_str("0\n");
            }
            let expected = if brute_force_satisfiable(3, &clauses) {
                SatStatus::Satisfiable
            } else {
                SatStatus::Unsatisfiable
            };
            assert_eq!(
                status(source.as_bytes(), &[], SolveLimits::default()),
                expected,
                "generated three-variable sample {sample}"
            );
        }
    }

    #[test]
    fn compact_watch_positions_handle_long_clauses() {
        let mut source = String::from("p cnf 300 300\n");
        for variable in 1..=300 {
            source.push_str(&format!("{variable} "));
        }
        source.push_str("0\n");
        for variable in 1..300 {
            source.push_str(&format!("-{variable} 0\n"));
        }
        let cnf = read_dimacs(source.as_bytes()).unwrap();
        let result = solve_cnf(&cnf, SolveLimits::default(), &[]).unwrap();
        assert_eq!(result.status, SatStatus::Satisfiable);
        assert_eq!(result.assignment[300], 1);
        assert_eq!(result.propagations, 300);
    }

    #[test]
    fn streams_complete_rup_refutations_and_checks_them_independently() {
        let source = b"p cnf 3 4\n-1 2 0\n-1 -2 0\n1 3 0\n1 -3 0\n";
        let cnf = read_dimacs(source).unwrap();
        let mut proof = Vec::new();
        let result = solve_cnf_with_drat(&cnf, SolveLimits::default(), &[], 0, &mut proof).unwrap();

        assert_eq!(result.status, SatStatus::Unsatisfiable);
        assert!(result.proof_record_count >= 2);
        let proof_text = std::str::from_utf8(&proof).unwrap();
        assert_eq!(proof_text.lines().count() as u64, result.proof_record_count);
        assert_eq!(proof_text.lines().last(), Some("0"));
        let checked = verify_drat(source, &proof, DratLimits::default());
        assert!(checked.accepted, "{}", checked.message);
        assert_eq!(checked.proof_records, result.proof_record_count);

        let model_tir = b"{\"schema_version\":\"0.5\",\"top_module\":\"tiny\"}\n";
        let metadata = artifact_metadata_for_inputs(
            "bounded-query",
            Cursor::new(model_tir),
            Cursor::new(source),
        )
        .unwrap();
        let mut artifact = Vec::new();
        let written = write_drat_artifact_stream(
            Cursor::new(&proof),
            result.proof_record_count,
            &metadata,
            &mut artifact,
        );
        assert!(written.accepted, "{}", written.message);
        let artifact_check = verify_drat_artifact_for_inputs(
            "bounded-query",
            Cursor::new(model_tir),
            source,
            &artifact,
            DratLimits::default(),
        )
        .unwrap();
        assert!(artifact_check.accepted, "{}", artifact_check.message);
        assert_eq!(artifact_check.proof_records, result.proof_record_count);

        let changed_model = b"{\"schema_version\":\"0.5\",\"top_module\":\"other\"}\n";
        let wrong_model = verify_drat_artifact_for_inputs(
            "bounded-query",
            Cursor::new(changed_model),
            source,
            &artifact,
            DratLimits::default(),
        )
        .unwrap();
        assert_eq!(
            wrong_model.message,
            "proof model hash does not match the expected model"
        );

        let changed_query = [
            b"c identity changes with the exact query bytes\n".as_slice(),
            source,
        ]
        .concat();
        let wrong_query = verify_drat_artifact_for_inputs(
            "bounded-query",
            Cursor::new(model_tir),
            &changed_query,
            &artifact,
            DratLimits::default(),
        )
        .unwrap();
        assert_eq!(
            wrong_query.message,
            "proof query hash does not match the exact CNF query"
        );
    }

    #[test]
    fn explicit_empty_input_clause_emits_the_terminal_empty_record() {
        let source = b"p cnf 1 1\n0\n";
        let cnf = read_dimacs(source).unwrap();
        let mut proof = Vec::new();
        let result = solve_cnf_with_drat(&cnf, SolveLimits::default(), &[], 0, &mut proof).unwrap();

        assert_eq!(result.status, SatStatus::Unsatisfiable);
        assert_eq!(result.proof_record_count, 1);
        assert_eq!(proof, b"0\n");
        let checked = verify_drat(source, &proof, DratLimits::default());
        assert!(checked.accepted, "{}", checked.message);
    }

    #[test]
    fn satisfiable_search_discards_any_staged_conflict_clauses_as_a_proof() {
        let source = b"p cnf 3 3\n-1 2 0\n-1 -2 0\n1 3 0\n";
        let cnf = read_dimacs(source).unwrap();
        let mut proof = Vec::new();
        let result = solve_cnf_with_drat(&cnf, SolveLimits::default(), &[], 0, &mut proof).unwrap();

        assert_eq!(result.status, SatStatus::Satisfiable);
        assert_eq!(result.proof_record_count, 0);
        assert!(!proof.is_empty(), "this case should stage a learned clause");
        assert!(
            !verify_drat(source, &proof, DratLimits::default()).accepted,
            "a SAT query cannot publish its partial learning trace as a proof"
        );
    }

    #[test]
    fn every_unsatisfiable_two_variable_formula_has_a_checkable_refutation() {
        let candidate_clauses = [
            vec![1],
            vec![-1],
            vec![2],
            vec![-2],
            vec![1, 2],
            vec![1, -2],
            vec![-1, 2],
            vec![-1, -2],
        ];
        for mask in 0_u16..256 {
            let clauses: Vec<Vec<i32>> = candidate_clauses
                .iter()
                .enumerate()
                .filter(|(bit, _)| mask & (1 << bit) != 0)
                .map(|(_, clause)| clause.clone())
                .collect();
            if brute_force_satisfiable(2, &clauses) {
                continue;
            }

            let mut source = format!("p cnf 2 {}\n", clauses.len());
            for clause in &clauses {
                for literal in clause {
                    source.push_str(&format!("{literal} "));
                }
                source.push_str("0\n");
            }
            let cnf = read_dimacs(source.as_bytes()).unwrap();
            let mut proof = Vec::new();
            let result =
                solve_cnf_with_drat(&cnf, SolveLimits::default(), &[], 0, &mut proof).unwrap();
            assert_eq!(result.status, SatStatus::Unsatisfiable, "mask {mask:#010b}");
            let checked = verify_drat(source.as_bytes(), &proof, DratLimits::default());
            assert!(checked.accepted, "mask {mask:#010b}: {}", checked.message);
            assert_eq!(checked.proof_records, result.proof_record_count);
        }
    }

    #[test]
    fn incomplete_or_limited_proofs_are_never_reported_as_complete() {
        let source = b"p cnf 3 4\n-1 2 0\n-1 -2 0\n1 3 0\n1 -3 0\n";
        let cnf = read_dimacs(source).unwrap();
        let mut proof = Vec::new();
        let result = solve_cnf_with_drat(&cnf, SolveLimits::default(), &[], 1, &mut proof).unwrap();
        assert_eq!(result.status, SatStatus::Unknown);
        assert_eq!(result.limit_reason, Some("sat_proof_records"));
        assert_eq!(result.proof_record_count, 0);
        assert!(
            !proof.is_empty(),
            "the staging sink should contain partial data"
        );
        assert!(
            !verify_drat(source, &proof, DratLimits::default()).accepted,
            "a partial proof must not pass independent validation"
        );

        let source = b"p cnf 5 3\n-1 5 0\n-3 -4 0\n-3 -5 4 0\n";
        let cnf = read_dimacs(source).unwrap();
        let mut partial = Vec::new();
        let result = solve_cnf_with_drat(
            &cnf,
            SolveLimits {
                decisions: 3,
                ..SolveLimits::default()
            },
            &[],
            0,
            &mut partial,
        )
        .unwrap();
        assert_eq!(result.status, SatStatus::Unknown);
        assert_eq!(result.limit_reason, Some("sat_decisions"));
        assert_eq!(result.proof_record_count, 0);
    }

    #[test]
    fn rejects_assumptions_and_propagates_proof_sink_errors() {
        let cnf = read_dimacs(b"p cnf 1 2\n1 0\n-1 0\n").unwrap();
        let mut proof = Vec::new();
        assert_eq!(
            solve_cnf_with_drat(&cnf, SolveLimits::default(), &[1], 0, &mut proof),
            Err(SolverError::ProofAssumptionsUnsupported)
        );

        struct BrokenWriter;
        impl Write for BrokenWriter {
            fn write(&mut self, _buffer: &[u8]) -> io::Result<usize> {
                Err(io::Error::other("injected write failure"))
            }

            fn flush(&mut self) -> io::Result<()> {
                Ok(())
            }
        }

        assert!(matches!(
            solve_cnf_with_drat(&cnf, SolveLimits::default(), &[], 0, &mut BrokenWriter),
            Err(SolverError::ProofOutputFailed(message))
                if message.contains("injected write failure")
        ));
    }
}
