//! Independent Reverse Unit Propagation (RUP) and Resolution Asymmetric
//! Tautology (RAT) checker for textual DRAT proofs.
//!
//! This checker does not call the Rust CDCL solver. It keeps the active CNF
//! clause database and builds fresh two-watched-literal propagation lists for
//! each RUP query, matching the product checker's proof semantics.

use crate::{Cnf, Literal};
use std::collections::VecDeque;
use std::mem::size_of;

const NO_WATCH: u32 = u32::MAX;
const DEFAULT_MAX_LINE_BYTES: usize = 64 * 1024 * 1024;

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct DratLimits {
    pub maximum_variables: u32,
    pub maximum_cnf_clauses: u64,
    pub maximum_proof_records: u64,
    pub maximum_cnf_literals: u64,
    pub maximum_proof_literals: u64,
    pub maximum_line_bytes: usize,
    /// Cap on checker-owned working storage; zero means no fixed cap.
    /// Caller-owned input slices are not included in this estimate.
    pub maximum_memory_bytes: u64,
    /// Preserve the externally configured budget in diagnostics when the
    /// checker temporarily reserves part of it for its current proof line.
    pub reported_memory_limit_bytes: u64,
}

impl Default for DratLimits {
    fn default() -> Self {
        Self {
            maximum_variables: 1_000_000,
            maximum_cnf_clauses: 1_000_000,
            maximum_proof_records: 1_000_000,
            maximum_cnf_literals: 10_000_000,
            maximum_proof_literals: 10_000_000,
            maximum_line_bytes: DEFAULT_MAX_LINE_BYTES,
            maximum_memory_bytes: 0,
            reported_memory_limit_bytes: 0,
        }
    }
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct DratCheckResult {
    pub accepted: bool,
    pub proof_records: u64,
    pub message: String,
    pub resource_limited: bool,
}

#[derive(Debug)]
struct CheckError {
    message: String,
    resource_limited: bool,
}

impl CheckError {
    fn invalid(message: impl Into<String>) -> Self {
        Self {
            message: message.into(),
            resource_limited: false,
        }
    }

    fn limit(message: impl Into<String>) -> Self {
        Self {
            message: message.into(),
            resource_limited: true,
        }
    }
}

#[derive(Debug, Default)]
struct Formula {
    variables: u32,
    clauses: Vec<Vec<Literal>>,
    literal_storage_bytes: u64,
}

impl Formula {
    fn push_clause(&mut self, clause: Vec<Literal>) -> Result<(), CheckError> {
        let bytes = literal_capacity_bytes(clause.capacity())?;
        self.literal_storage_bytes = checked_sum(self.literal_storage_bytes, bytes)?;
        self.clauses.push(clause);
        Ok(())
    }

    fn remove_clause(&mut self, index: usize) -> Result<(), CheckError> {
        let bytes = literal_capacity_bytes(self.clauses[index].capacity())?;
        self.literal_storage_bytes = self
            .literal_storage_bytes
            .checked_sub(bytes)
            .ok_or_else(|| CheckError::limit("DRAT checker clause storage accounting underflow"))?;
        self.clauses.remove(index);
        Ok(())
    }

    fn storage_bytes(&self) -> Result<u64, CheckError> {
        let headers = capacity_bytes(self.clauses.capacity(), size_of::<Vec<Literal>>())
            .ok_or_else(|| CheckError::limit("DRAT checker memory size overflow"))?;
        checked_sum(headers, self.literal_storage_bytes)
    }
}

#[derive(Clone, Copy)]
struct AsciiTokens<'a> {
    line: &'a [u8],
    offset: usize,
}

impl<'a> AsciiTokens<'a> {
    fn new(line: &'a [u8]) -> Self {
        Self { line, offset: 0 }
    }
}

impl<'a> Iterator for AsciiTokens<'a> {
    type Item = &'a [u8];

    fn next(&mut self) -> Option<Self::Item> {
        while self.offset < self.line.len() && is_ascii_space(self.line[self.offset]) {
            self.offset += 1;
        }
        if self.offset == self.line.len() {
            return None;
        }
        let start = self.offset;
        while self.offset < self.line.len() && !is_ascii_space(self.line[self.offset]) {
            self.offset += 1;
        }
        Some(&self.line[start..self.offset])
    }
}

const fn is_ascii_space(byte: u8) -> bool {
    matches!(byte, b' ' | b'\t' | b'\r' | 0x0b | 0x0c)
}

fn token_text(token: &[u8]) -> String {
    String::from_utf8_lossy(token).into_owned()
}

fn parse_integer(token: &[u8], context: &str) -> Result<i64, CheckError> {
    let malformed = || {
        CheckError::invalid(format!(
            "{context}: malformed integer '{}'",
            token_text(token)
        ))
    };
    if token.is_empty() {
        return Err(malformed());
    }
    let (negative, digits) = if token[0] == b'-' {
        (true, &token[1..])
    } else {
        (false, token)
    };
    if digits.is_empty() || !digits.iter().all(u8::is_ascii_digit) {
        return Err(malformed());
    }
    let magnitude = digits.iter().try_fold(0_u64, |value, byte| {
        value
            .checked_mul(10)
            .and_then(|value| value.checked_add(u64::from(byte - b'0')))
            .ok_or_else(malformed)
    })?;
    if negative {
        if magnitude > (i64::MAX as u64) + 1 {
            return Err(malformed());
        }
        if magnitude == (i64::MAX as u64) + 1 {
            Ok(i64::MIN)
        } else {
            Ok(-(magnitude as i64))
        }
    } else if magnitude > i64::MAX as u64 {
        Err(malformed())
    } else {
        Ok(magnitude as i64)
    }
}

fn normalized_line(line: &[u8]) -> &[u8] {
    line.strip_suffix(b"\r").unwrap_or(line)
}

fn checked_memory(limits: DratLimits, required: u64) -> Result<(), CheckError> {
    if limits.maximum_memory_bytes != 0 && required > limits.maximum_memory_bytes {
        let reported_limit = if limits.reported_memory_limit_bytes == 0 {
            limits.maximum_memory_bytes
        } else {
            limits.reported_memory_limit_bytes
        };
        return Err(CheckError::limit(format!(
            "DRAT checker memory limit exceeded: DRAT checker memory budget: pending={required} limit={} bytes",
            reported_limit
        )));
    }
    Ok(())
}

type MemoryCheck<'a> = Option<&'a mut dyn FnMut(u64) -> Result<(), String>>;

fn check_pending_memory(
    memory_check: &mut MemoryCheck<'_>,
    pending: u64,
) -> Result<(), CheckError> {
    if pending == 0 {
        return Ok(());
    }
    if let Some(check) = memory_check.as_deref_mut() {
        check(pending).map_err(|message| {
            CheckError::limit(format!("DRAT checker memory budget: {message}"))
        })?;
    }
    Ok(())
}

fn limits_with_line_buffer(
    limits: DratLimits,
    line_capacity: usize,
) -> Result<DratLimits, CheckError> {
    if limits.maximum_memory_bytes == 0 {
        return Ok(limits);
    }
    let line_bytes = u64::try_from(line_capacity)
        .map_err(|_| CheckError::limit("DRAT checker memory size overflow"))?;
    let remaining = limits
        .maximum_memory_bytes
        .checked_sub(line_bytes)
        .filter(|remaining| *remaining > 0)
        .ok_or_else(|| CheckError::limit("DRAT checker memory limit exceeded"))?;
    Ok(DratLimits {
        maximum_memory_bytes: remaining,
        ..limits
    })
}

fn capacity_bytes(capacity: usize, element_size: usize) -> Option<u64> {
    (capacity as u64).checked_mul(element_size as u64)
}

fn literal_capacity_bytes(capacity: usize) -> Result<u64, CheckError> {
    capacity_bytes(capacity, size_of::<Literal>())
        .ok_or_else(|| CheckError::limit("DRAT checker memory size overflow"))
}

fn projected_growth<T>(
    length: usize,
    capacity: usize,
    additional: usize,
) -> Result<(u64, u64), CheckError> {
    let needed = length
        .checked_add(additional)
        .ok_or_else(|| CheckError::limit("DRAT checker memory size overflow"))?;
    let projected = needed.max(capacity);
    let current_bytes = capacity_bytes(capacity, size_of::<T>())
        .ok_or_else(|| CheckError::limit("DRAT checker memory size overflow"))?;
    let projected_bytes = capacity_bytes(projected, size_of::<T>())
        .ok_or_else(|| CheckError::limit("DRAT checker memory size overflow"))?;
    Ok((
        projected_bytes,
        projected_bytes.saturating_sub(current_bytes),
    ))
}

fn checked_sum(left: u64, right: u64) -> Result<u64, CheckError> {
    left.checked_add(right)
        .ok_or_else(|| CheckError::limit("DRAT checker memory size overflow"))
}

fn try_reserve<T>(values: &mut Vec<T>, additional: usize) -> Result<(), CheckError> {
    values
        .try_reserve_exact(additional)
        .map_err(|_| CheckError::limit("DRAT checker memory allocation failed"))
}

fn try_filled_vec<T: Clone>(length: usize, value: T) -> Result<Vec<T>, CheckError> {
    let mut values = Vec::new();
    try_reserve(&mut values, length)?;
    values.resize(length, value);
    Ok(values)
}

fn try_reserve_queue<T>(values: &mut VecDeque<T>, additional: usize) -> Result<(), CheckError> {
    values
        .try_reserve(additional)
        .map_err(|_| CheckError::limit("DRAT checker memory allocation failed"))
}

fn parse_dimacs(input: &[u8], limits: DratLimits) -> Result<Formula, CheckError> {
    let mut formula = Formula::default();
    let mut pending = Vec::new();
    let mut header_seen = false;
    let mut declared_clauses = 0_u64;
    let mut total_literals = 0_u64;

    for (line_index, raw_line) in input.split(|byte| *byte == b'\n').enumerate() {
        let line_number = line_index + 1;
        if raw_line.len() > limits.maximum_line_bytes {
            return Err(CheckError::limit(
                "DRAT checker line byte limit exceeded in checker DIMACS input",
            ));
        }
        let line = normalized_line(raw_line);
        let mut tokens = AsciiTokens::new(line);
        let Some(first) = tokens.next() else {
            continue;
        };
        if first == b"c" {
            continue;
        }
        if first == b"p" {
            if header_seen || !formula.clauses.is_empty() || !pending.is_empty() {
                return Err(CheckError::invalid(format!(
                    "DIMACS line {line_number}: duplicate or misplaced problem header"
                )));
            }
            let (Some(format), Some(variable_token), Some(clause_token)) =
                (tokens.next(), tokens.next(), tokens.next())
            else {
                return Err(CheckError::invalid(format!(
                    "DIMACS line {line_number}: expected 'p cnf <variables> <clauses>'"
                )));
            };
            if tokens.next().is_some() || format != b"cnf" {
                return Err(CheckError::invalid(format!(
                    "DIMACS line {line_number}: expected 'p cnf <variables> <clauses>'"
                )));
            }
            let variable_count = parse_integer(variable_token, "DIMACS header")?;
            let clause_count = parse_integer(clause_token, "DIMACS header")?;
            if variable_count < 0 || variable_count > i64::from(i32::MAX) || clause_count < 0 {
                return Err(CheckError::invalid(
                    "DIMACS header count is outside the supported range",
                ));
            }
            if variable_count as u64 > u64::from(limits.maximum_variables) {
                return Err(CheckError::limit("DRAT checker variable limit exceeded"));
            }
            if clause_count as u64 > limits.maximum_cnf_clauses {
                return Err(CheckError::limit("DRAT checker CNF clause limit exceeded"));
            }
            formula.variables = variable_count as u32;
            declared_clauses = clause_count as u64;
            header_seen = true;
            continue;
        }
        if !header_seen {
            return Err(CheckError::invalid(
                "DIMACS data appears before the problem header",
            ));
        }

        for token in std::iter::once(first).chain(tokens) {
            if formula.clauses.len() as u64 == declared_clauses {
                return Err(CheckError::invalid(
                    "DIMACS clause count disagrees with the problem header",
                ));
            }
            let value = parse_integer(token, &format!("DIMACS line {line_number}"))?;
            if value == 0 {
                normalize_clause(&mut pending);
                let mut clause = Vec::new();
                std::mem::swap(&mut clause, &mut pending);
                try_reserve(&mut formula.clauses, 1)?;
                formula.push_clause(clause)?;
                checked_memory(
                    limits,
                    checked_sum(
                        formula.storage_bytes()?,
                        literal_capacity_bytes(pending.capacity())?,
                    )?,
                )?;
                continue;
            }
            if value < i64::from(i32::MIN) || value > i64::from(i32::MAX) {
                return Err(CheckError::invalid(
                    "DIMACS literal is outside the supported range",
                ));
            }
            if value.unsigned_abs() > u64::from(formula.variables) {
                return Err(CheckError::invalid(
                    "DIMACS literal references an undeclared variable",
                ));
            }
            if total_literals >= limits.maximum_cnf_literals {
                return Err(CheckError::limit("DRAT checker CNF literal limit exceeded"));
            }
            total_literals += 1;
            try_reserve(&mut pending, 1)?;
            pending.push(value as Literal);
            checked_memory(
                limits,
                checked_sum(
                    formula.storage_bytes()?,
                    literal_capacity_bytes(pending.capacity())?,
                )?,
            )?;
        }
    }
    if !header_seen {
        return Err(CheckError::invalid("DIMACS input has no problem header"));
    }
    if !pending.is_empty() {
        return Err(CheckError::invalid(
            "DIMACS input ends before a clause terminator 0",
        ));
    }
    if formula.clauses.len() as u64 != declared_clauses {
        return Err(CheckError::invalid(
            "DIMACS clause count disagrees with the problem header",
        ));
    }
    checked_memory(limits, formula.storage_bytes()?)?;
    Ok(formula)
}

fn literal_order(left: Literal, right: Literal) -> std::cmp::Ordering {
    left.unsigned_abs()
        .cmp(&right.unsigned_abs())
        .then_with(|| left.cmp(&right))
}

fn normalize_clause(clause: &mut Vec<Literal>) {
    clause.sort_unstable_by(|left, right| literal_order(*left, *right));
    clause.dedup();
}

fn is_tautological(clause: &[Literal]) -> bool {
    clause.windows(2).any(|pair| pair[0] == -pair[1])
}

fn literal_index(literal: Literal) -> usize {
    (literal.unsigned_abs() as usize) * 2 + usize::from(literal < 0)
}

fn literal_true(assignment: &[i8], literal: Literal) -> bool {
    let value = assignment[literal.unsigned_abs() as usize];
    value >= 0 && ((literal > 0) == (value != 0))
}

fn literal_false(assignment: &[i8], literal: Literal) -> bool {
    let value = assignment[literal.unsigned_abs() as usize];
    value >= 0 && ((literal > 0) != (value != 0))
}

fn enqueue(assignment: &mut [i8], queue: &mut VecDeque<Literal>, literal: Literal) -> bool {
    let value = &mut assignment[literal.unsigned_abs() as usize];
    let wanted = i8::from(literal > 0);
    if *value < 0 {
        *value = wanted;
        queue.push_back(literal);
        true
    } else {
        *value == wanted
    }
}

#[derive(Clone, Copy, Default)]
struct Watch {
    next: u32,
    position: u32,
}

fn rup(
    formula: &Formula,
    candidate: &[Literal],
    active_candidate_bytes: u64,
    limits: DratLimits,
    memory_check: &mut MemoryCheck<'_>,
) -> Result<bool, CheckError> {
    if formula.clauses.len() > (NO_WATCH as usize) / 2 {
        return Err(CheckError::limit("DRAT checker watch index limit exceeded"));
    }
    let slots = u64::from(formula.variables) + 1;
    let watch_count = (formula.clauses.len() as u64)
        .checked_mul(2)
        .ok_or_else(|| CheckError::limit("DRAT checker watch index limit exceeded"))?;
    let watch_bytes = watch_count
        .checked_mul(size_of::<Watch>() as u64)
        .ok_or_else(|| CheckError::limit("DRAT checker memory size overflow"))?;
    let workspace = slots
        .checked_mul((size_of::<i8>() + 2 * size_of::<u32>() + size_of::<Literal>()) as u64)
        .and_then(|value| value.checked_add(watch_bytes))
        .ok_or_else(|| CheckError::limit("DRAT checker memory size overflow"))?;
    let variable_slots = usize::try_from(slots)
        .map_err(|_| CheckError::limit("DRAT checker watch table size overflow"))?;
    let head_count = variable_slots
        .checked_mul(2)
        .ok_or_else(|| CheckError::limit("DRAT checker watch table size overflow"))?;
    let watch_slots = usize::try_from(watch_count)
        .map_err(|_| CheckError::limit("DRAT checker watch index limit exceeded"))?;
    let required = formula
        .storage_bytes()?
        .checked_add(workspace)
        .and_then(|value| value.checked_add(active_candidate_bytes))
        .ok_or_else(|| CheckError::limit("DRAT checker memory size overflow"))?;
    checked_memory(limits, required)?;
    check_pending_memory(memory_check, workspace)?;

    let mut assignment = try_filled_vec(variable_slots, -1_i8)?;
    let mut queue = VecDeque::new();
    try_reserve_queue(&mut queue, variable_slots)?;
    for literal in candidate {
        if !enqueue(&mut assignment, &mut queue, -*literal) {
            return Ok(true);
        }
    }

    let mut heads = try_filled_vec(head_count, NO_WATCH)?;
    let mut watches = try_filled_vec(watch_slots, Watch::default())?;
    let actual_workspace = (assignment.capacity() as u64)
        .checked_mul(size_of::<i8>() as u64)
        .and_then(|value| {
            value.checked_add(capacity_bytes(queue.capacity(), size_of::<Literal>())?)
        })
        .and_then(|value| value.checked_add(capacity_bytes(heads.capacity(), size_of::<u32>())?))
        .and_then(|value| {
            value.checked_add(capacity_bytes(watches.capacity(), size_of::<Watch>())?)
        })
        .ok_or_else(|| CheckError::limit("DRAT checker memory size overflow"))?;
    let actual_required = formula
        .storage_bytes()?
        .checked_add(active_candidate_bytes)
        .and_then(|value| value.checked_add(actual_workspace))
        .ok_or_else(|| CheckError::limit("DRAT checker memory size overflow"))?;
    checked_memory(limits, actual_required)?;
    for (clause_index, clause) in formula.clauses.iter().enumerate() {
        if clause.is_empty() {
            return Ok(true);
        }
        if clause.len() == 1 {
            if !enqueue(&mut assignment, &mut queue, clause[0]) {
                return Ok(true);
            }
            continue;
        }
        for (position, literal) in clause.iter().take(2).enumerate() {
            let id = (2 * clause_index + position) as u32;
            let bucket = literal_index(*literal);
            watches[id as usize] = Watch {
                next: heads[bucket],
                position: position as u32,
            };
            heads[bucket] = id;
        }
    }

    while let Some(assigned_literal) = queue.pop_front() {
        let falsified_literal = -assigned_literal;
        let bucket = literal_index(falsified_literal);
        let mut previous = None;
        let mut watch_id = heads[bucket];
        while watch_id != NO_WATCH {
            let index = watch_id as usize;
            let next = watches[index].next;
            let clause_index = index / 2;
            let clause = &formula.clauses[clause_index];
            let position = watches[index].position as usize;
            let other_position = watches[index ^ 1].position as usize;
            if clause[position] != falsified_literal {
                return Err(CheckError::invalid(
                    "internal DRAT checker watch-list invariant failed",
                ));
            }
            let other_literal = clause[other_position];
            if literal_true(&assignment, other_literal) {
                previous = Some(watch_id);
                watch_id = next;
                continue;
            }
            let replacement = (0..clause.len()).find(|candidate| {
                *candidate != other_position
                    && *candidate != position
                    && !literal_false(&assignment, clause[*candidate])
            });
            if let Some(replacement) = replacement {
                if let Some(previous_id) = previous {
                    watches[previous_id as usize].next = next;
                } else {
                    heads[bucket] = next;
                }
                let destination = literal_index(clause[replacement]);
                watches[index] = Watch {
                    next: heads[destination],
                    position: replacement as u32,
                };
                heads[destination] = watch_id;
                watch_id = next;
                continue;
            }
            if literal_false(&assignment, other_literal)
                || !enqueue(&mut assignment, &mut queue, other_literal)
            {
                return Ok(true);
            }
            previous = Some(watch_id);
            watch_id = next;
        }
    }
    Ok(false)
}

fn rat(
    formula: &Formula,
    candidate: &[Literal],
    candidate_storage_bytes: u64,
    limits: DratLimits,
    memory_check: &mut MemoryCheck<'_>,
) -> Result<bool, CheckError> {
    if candidate.is_empty() {
        return Ok(false);
    }
    for pivot in candidate {
        let mut pivot_valid = true;
        for existing in &formula.clauses {
            if existing
                .binary_search_by(|literal| literal_order(*literal, -*pivot))
                .is_err()
            {
                continue;
            }
            let resolvent_capacity = candidate
                .len()
                .checked_add(existing.len())
                .ok_or_else(|| CheckError::limit("DRAT checker memory size overflow"))?;
            let resolvent_bytes = literal_capacity_bytes(resolvent_capacity)?;
            let required = formula
                .storage_bytes()?
                .checked_add(candidate_storage_bytes)
                .and_then(|value| value.checked_add(resolvent_bytes))
                .ok_or_else(|| CheckError::limit("DRAT checker memory size overflow"))?;
            checked_memory(limits, required)?;
            check_pending_memory(memory_check, resolvent_bytes)?;
            let mut resolvent = Vec::new();
            try_reserve(&mut resolvent, resolvent_capacity)?;
            resolvent.extend(candidate.iter().copied().filter(|literal| literal != pivot));
            resolvent.extend(
                existing
                    .iter()
                    .copied()
                    .filter(|literal| literal != &(-pivot)),
            );
            normalize_clause(&mut resolvent);
            let active_bytes = candidate_storage_bytes
                .checked_add(literal_capacity_bytes(resolvent.capacity())?)
                .ok_or_else(|| CheckError::limit("DRAT checker memory size overflow"))?;
            if !is_tautological(&resolvent)
                && !rup(formula, &resolvent, active_bytes, limits, memory_check)?
            {
                pivot_valid = false;
                break;
            }
        }
        if pivot_valid {
            return Ok(true);
        }
    }
    Ok(false)
}

fn parse_proof_record(
    line: &[u8],
    line_number: usize,
    variables: u32,
    total_literals: &mut u64,
    base_storage_bytes: u64,
    limits: DratLimits,
    memory_check: &mut MemoryCheck<'_>,
) -> Result<(bool, Vec<Literal>), CheckError> {
    let mut tokens = AsciiTokens::new(line);
    let Some(mut token) = tokens.next() else {
        return Err(CheckError::invalid("empty DRAT record"));
    };
    let deletion = token == b"d";
    if deletion {
        token = tokens.next().ok_or_else(|| {
            CheckError::invalid(format!(
                "DRAT line {line_number}: deletion record has no clause"
            ))
        })?;
    }
    let mut clause = Vec::new();
    let mut terminated = false;
    loop {
        let value = parse_integer(token, &format!("DRAT line {line_number}"))?;
        if value == 0 {
            terminated = true;
            if tokens.next().is_some() {
                return Err(CheckError::invalid(format!(
                    "DRAT line {line_number}: tokens appear after clause terminator 0"
                )));
            }
            break;
        }
        if value < i64::from(i32::MIN) || value > i64::from(i32::MAX) {
            return Err(CheckError::invalid(
                "DRAT literal is outside the supported range",
            ));
        }
        if value.unsigned_abs() > u64::from(variables) {
            return Err(CheckError::invalid(
                "DRAT literal references an undeclared variable",
            ));
        }
        if *total_literals >= limits.maximum_proof_literals {
            return Err(CheckError::limit(
                "DRAT checker proof literal limit exceeded",
            ));
        }
        *total_literals += 1;
        let (projected_clause_bytes, pending_clause_bytes) =
            projected_growth::<Literal>(clause.len(), clause.capacity(), 1)?;
        check_pending_memory(memory_check, pending_clause_bytes)?;
        checked_memory(
            limits,
            checked_sum(base_storage_bytes, projected_clause_bytes)?,
        )?;
        try_reserve(&mut clause, 1)?;
        clause.push(value as Literal);
        checked_memory(
            limits,
            checked_sum(
                base_storage_bytes,
                literal_capacity_bytes(clause.capacity())?,
            )?,
        )?;
        let Some(next) = tokens.next() else {
            break;
        };
        token = next;
    }
    if !terminated {
        return Err(CheckError::invalid(format!(
            "DRAT line {line_number}: clause has no terminating 0"
        )));
    }
    normalize_clause(&mut clause);
    Ok((deletion, clause))
}

fn verify<F>(
    input: &[u8],
    limits: DratLimits,
    declared_records: Option<u64>,
    next_line: F,
) -> Result<u64, CheckError>
where
    F: FnMut(&mut Vec<u8>) -> Result<bool, CheckError>,
{
    if declared_records == Some(0) {
        return Err(CheckError::invalid(
            "artifact requires at least one proof record",
        ));
    }
    let formula = parse_dimacs(input, limits)?;
    let mut memory_check = None;
    verify_formula(
        formula,
        limits,
        declared_records,
        next_line,
        &mut memory_check,
    )
}

fn verify_formula<F>(
    mut formula: Formula,
    limits: DratLimits,
    declared_records: Option<u64>,
    mut next_line: F,
    memory_check: &mut MemoryCheck<'_>,
) -> Result<u64, CheckError>
where
    F: FnMut(&mut Vec<u8>) -> Result<bool, CheckError>,
{
    if declared_records == Some(0) {
        return Err(CheckError::invalid(
            "artifact requires at least one proof record",
        ));
    }
    checked_memory(limits, formula.storage_bytes()?)?;
    let mut checked_records = 0_u64;
    let mut proof_literals = 0_u64;
    let mut derived_empty = false;

    let mut line_number = 0;
    let mut line_buffer = Vec::new();
    loop {
        line_buffer.clear();
        if !next_line(&mut line_buffer)? {
            break;
        }
        let raw_line = line_buffer.as_slice();
        line_number += 1;
        if raw_line.len() > limits.maximum_line_bytes {
            return Err(CheckError::limit(
                "DRAT checker line byte limit exceeded in DRAT proof",
            ));
        }
        let line_bytes = u64::try_from(line_buffer.capacity())
            .map_err(|_| CheckError::limit("DRAT checker memory size overflow"))?;
        checked_memory(limits, checked_sum(formula.storage_bytes()?, line_bytes)?)?;
        let proof_limits = limits_with_line_buffer(limits, line_buffer.capacity())?;
        let line = normalized_line(raw_line);
        let mut first = AsciiTokens::new(line);
        let Some(token) = first.next() else {
            continue;
        };
        if token == b"c" {
            continue;
        }
        if declared_records == Some(checked_records) {
            return Err(CheckError::invalid(
                "proof_records does not match the artifact body",
            ));
        }
        if checked_records >= limits.maximum_proof_records {
            return Err(CheckError::limit(
                "DRAT checker proof record limit exceeded",
            ));
        }
        if derived_empty {
            return Err(CheckError::invalid(
                "proof contains a record after the empty clause",
            ));
        }
        let (deletion, clause) = parse_proof_record(
            line,
            line_number,
            formula.variables,
            &mut proof_literals,
            formula.storage_bytes()?,
            proof_limits,
            memory_check,
        )?;
        checked_records += 1;
        if deletion {
            let Some(index) = formula
                .clauses
                .iter()
                .position(|existing| existing == &clause)
            else {
                return Err(CheckError::invalid(
                    "deletion record names a clause not in the database",
                ));
            };
            formula.remove_clause(index)?;
            continue;
        }
        let clause_storage_bytes = literal_capacity_bytes(clause.capacity())?;
        if !rup(
            &formula,
            &clause,
            clause_storage_bytes,
            proof_limits,
            memory_check,
        )? && !rat(
            &formula,
            &clause,
            clause_storage_bytes,
            proof_limits,
            memory_check,
        )? {
            return Err(CheckError::invalid("added clause is neither RUP nor RAT"));
        }
        derived_empty = clause.is_empty();
        let (_, pending_headers) =
            projected_growth::<Vec<Literal>>(formula.clauses.len(), formula.clauses.capacity(), 1)?;
        let preflight = formula
            .storage_bytes()?
            .checked_add(literal_capacity_bytes(clause.capacity())?)
            .and_then(|bytes| bytes.checked_add(pending_headers))
            .ok_or_else(|| CheckError::limit("DRAT checker memory size overflow"))?;
        checked_memory(proof_limits, preflight)?;
        check_pending_memory(memory_check, pending_headers)?;
        try_reserve(&mut formula.clauses, 1)?;
        formula.push_clause(clause)?;
        checked_memory(
            limits,
            checked_sum(
                formula.storage_bytes()?,
                u64::try_from(line_buffer.capacity())
                    .map_err(|_| CheckError::limit("DRAT checker memory size overflow"))?,
            )?,
        )?;
    }
    if declared_records.is_some_and(|expected| checked_records != expected) {
        return Err(CheckError::invalid(
            "proof_records does not match the artifact body",
        ));
    }
    if !derived_empty {
        return Err(CheckError::invalid(
            "incomplete DRAT proof: empty clause was not derived",
        ));
    }
    checked_memory(
        limits,
        checked_sum(
            formula.storage_bytes()?,
            u64::try_from(line_buffer.capacity())
                .map_err(|_| CheckError::limit("DRAT checker memory size overflow"))?,
        )?,
    )?;
    Ok(checked_records)
}

/// Verify a DIMACS CNF and its textual DRAT proof without invoking the solver.
pub fn verify_drat(cnf: &[u8], proof: &[u8], limits: DratLimits) -> DratCheckResult {
    let mut lines = proof.split(|byte| *byte == b'\n');
    verify_drat_with_lines(cnf, limits, None, || Ok(lines.next()))
}

/// Verify a textual DRAT proof directly against the solver's normalized CNF.
/// The checker copies clauses into its own database and does not invoke CDCL.
pub fn verify_drat_cnf(cnf: &Cnf, proof: &[u8], limits: DratLimits) -> DratCheckResult {
    let mut lines = proof.split(|byte| *byte == b'\n');
    verify_drat_cnf_with_line_buffer(cnf, limits, None, |buffer| {
        let Some(line) = lines.next() else {
            return Ok(false);
        };
        buffer.extend_from_slice(line);
        Ok(true)
    })
}

fn formula_from_cnf(
    cnf: &Cnf,
    limits: DratLimits,
    memory_check: &mut MemoryCheck<'_>,
) -> Result<Formula, CheckError> {
    if cnf.variable_count() > limits.maximum_variables {
        return Err(CheckError::limit(
            "DRAT checker variable limit exceeded in CNF",
        ));
    }
    if cnf.clause_count() as u64 > limits.maximum_cnf_clauses {
        return Err(CheckError::limit(
            "DRAT checker clause limit exceeded in CNF",
        ));
    }
    let mut formula = Formula {
        variables: cnf.variable_count(),
        ..Formula::default()
    };
    let (projected_headers, pending_headers) =
        projected_growth::<Vec<Literal>>(0, formula.clauses.capacity(), cnf.clause_count())?;
    check_pending_memory(memory_check, pending_headers)?;
    checked_memory(limits, projected_headers)?;
    try_reserve(&mut formula.clauses, cnf.clause_count())?;
    const COPY_BATCH_CLAUSES: usize = 256;
    let mut total_literals = 0_u64;
    for first in (0..cnf.clause_count()).step_by(COPY_BATCH_CLAUSES) {
        let end = first
            .saturating_add(COPY_BATCH_CLAUSES)
            .min(cnf.clause_count());
        let clause_at = |index| {
            cnf.clause(index)
                .ok_or_else(|| CheckError::invalid("normalized CNF clause disappeared"))
        };
        let batch_literals = (first..end).try_fold(0_u64, |total, index| {
            checked_sum(total, clause_at(index)?.len() as u64)
        })?;
        total_literals = checked_sum(total_literals, batch_literals)?;
        if total_literals > limits.maximum_cnf_literals {
            return Err(CheckError::limit(
                "DRAT checker literal limit exceeded in CNF",
            ));
        }
        let pending = batch_literals
            .checked_mul(size_of::<Literal>() as u64)
            .ok_or_else(|| CheckError::limit("DRAT checker memory size overflow"))?;
        checked_memory(limits, checked_sum(formula.storage_bytes()?, pending)?)?;
        check_pending_memory(memory_check, pending)?;
        for index in first..end {
            let clause = clause_at(index)?;
            let mut owned = Vec::new();
            try_reserve(&mut owned, clause.len())?;
            let requested_bytes = literal_capacity_bytes(clause.len())?;
            let actual_bytes = literal_capacity_bytes(owned.capacity())?;
            if actual_bytes > requested_bytes {
                check_pending_memory(memory_check, actual_bytes - requested_bytes)?;
            }
            owned.extend_from_slice(clause);
            formula.push_clause(owned)?;
            checked_memory(limits, formula.storage_bytes()?)?;
        }
    }
    Ok(formula)
}

pub(crate) fn verify_drat_with_lines<'a, F>(
    cnf: &[u8],
    limits: DratLimits,
    declared_records: Option<u64>,
    mut next_line: F,
) -> DratCheckResult
where
    F: FnMut() -> Result<Option<&'a [u8]>, (String, bool)>,
{
    verify_drat_with_line_buffer(cnf, limits, declared_records, |buffer| {
        let Some(line) = next_line()? else {
            return Ok(false);
        };
        buffer.extend_from_slice(line);
        Ok(true)
    })
}

pub(crate) fn verify_drat_with_line_buffer<F>(
    cnf: &[u8],
    limits: DratLimits,
    declared_records: Option<u64>,
    mut next_line: F,
) -> DratCheckResult
where
    F: FnMut(&mut Vec<u8>) -> Result<bool, (String, bool)>,
{
    let mut read = |buffer: &mut Vec<u8>| {
        next_line(buffer).map_err(|(message, resource_limited)| CheckError {
            message,
            resource_limited,
        })
    };
    match verify(cnf, limits, declared_records, &mut read) {
        Ok(proof_records) => DratCheckResult {
            accepted: true,
            proof_records,
            message: "DRAT proof accepted".to_owned(),
            resource_limited: false,
        },
        Err(error) => DratCheckResult {
            accepted: false,
            proof_records: 0,
            message: error.message,
            resource_limited: error.resource_limited,
        },
    }
}

pub(crate) fn verify_drat_cnf_with_line_buffer<F>(
    cnf: &Cnf,
    limits: DratLimits,
    declared_records: Option<u64>,
    next_line: F,
) -> DratCheckResult
where
    F: FnMut(&mut Vec<u8>) -> Result<bool, (String, bool)>,
{
    let mut memory_check = None;
    verify_drat_cnf_with_line_buffer_inner(
        cnf,
        limits,
        declared_records,
        next_line,
        &mut memory_check,
    )
}

pub(crate) fn verify_drat_cnf_with_line_buffer_memory<F, M>(
    cnf: &Cnf,
    limits: DratLimits,
    declared_records: Option<u64>,
    next_line: F,
    mut check_memory: M,
) -> DratCheckResult
where
    F: FnMut(&mut Vec<u8>) -> Result<bool, (String, bool)>,
    M: FnMut(u64) -> Result<(), String>,
{
    let mut memory_check = Some(&mut check_memory as &mut dyn FnMut(u64) -> Result<(), String>);
    verify_drat_cnf_with_line_buffer_inner(
        cnf,
        limits,
        declared_records,
        next_line,
        &mut memory_check,
    )
}

fn verify_drat_cnf_with_line_buffer_inner<F>(
    cnf: &Cnf,
    limits: DratLimits,
    declared_records: Option<u64>,
    mut next_line: F,
    memory_check: &mut MemoryCheck<'_>,
) -> DratCheckResult
where
    F: FnMut(&mut Vec<u8>) -> Result<bool, (String, bool)>,
{
    let mut read = |buffer: &mut Vec<u8>| {
        next_line(buffer).map_err(|(message, resource_limited)| CheckError {
            message,
            resource_limited,
        })
    };
    let result = formula_from_cnf(cnf, limits, memory_check).and_then(|formula| {
        verify_formula(formula, limits, declared_records, &mut read, memory_check)
    });
    match result {
        Ok(proof_records) => DratCheckResult {
            accepted: true,
            proof_records,
            message: "DRAT proof accepted".to_owned(),
            resource_limited: false,
        },
        Err(error) => DratCheckResult {
            accepted: false,
            proof_records: 0,
            message: error.message,
            resource_limited: error.resource_limited,
        },
    }
}

#[cfg(test)]
mod tests {
    use super::{DratLimits, Formula, rat, rup, verify_drat, verify_drat_cnf};
    use crate::{CnfBuilder, SatStatus, SolveLimits, solve_cnf_with_drat};

    fn check(cnf: &[u8], proof: &[u8]) -> super::DratCheckResult {
        verify_drat(cnf, proof, DratLimits::default())
    }

    #[test]
    fn formula_storage_counts_actual_capacity_across_insertions_and_deletions() {
        fn assert_exact(formula: &Formula) {
            let stored_literals = formula.clauses.iter().map(Vec::capacity).sum::<usize>();
            let expected = stored_literals * size_of::<super::Literal>()
                + formula.clauses.capacity() * size_of::<Vec<super::Literal>>();
            assert_eq!(formula.storage_bytes().unwrap(), expected as u64);
        }

        let mut formula = Formula::default();
        for capacity in [5, 17, 0, 145] {
            let mut clause = Vec::with_capacity(capacity);
            if capacity != 0 {
                clause.push(1);
            }
            formula.push_clause(clause).unwrap();
            assert_exact(&formula);
        }
        for index in [1, 2, 0, 0] {
            formula.remove_clause(index).unwrap();
            assert_exact(&formula);
        }
    }

    #[test]
    fn cnf_copy_checks_each_batch_before_allocating_and_preserves_memory_rejection() {
        let mut builder = CnfBuilder::new();
        let variable = builder.new_variable().unwrap();
        for _ in 0..300 {
            builder.add_clause(&[variable]).unwrap();
        }
        let cnf = builder.finish();
        let mut checkpoints = Vec::new();
        let mut sample = |pending| {
            checkpoints.push(pending);
            Ok(())
        };
        let mut monitor: super::MemoryCheck<'_> = Some(&mut sample);
        let formula = super::formula_from_cnf(&cnf, DratLimits::default(), &mut monitor).unwrap();
        assert_eq!(formula.clauses.len(), 300);
        assert_eq!(&checkpoints[1..], &[256 * 4, 44 * 4]);
        let mut restrict = |pending| {
            if pending == 256 * 4 {
                return Err("reserve threshold reached".to_owned());
            }
            Ok(())
        };
        let mut monitor: super::MemoryCheck<'_> = Some(&mut restrict);
        let failure =
            super::formula_from_cnf(&cnf, DratLimits::default(), &mut monitor).unwrap_err();
        assert!(failure.resource_limited);
        assert!(failure.message.contains("reserve threshold"));
    }

    #[test]
    fn independently_checks_a_proof_against_native_flat_cnf() {
        let mut builder = CnfBuilder::new();
        let variable = builder.new_variable().unwrap();
        builder.add_clause(&[variable]).unwrap();
        builder.add_clause(&[-variable]).unwrap();
        let cnf = builder.finish();
        let mut proof = Vec::new();
        let solve =
            solve_cnf_with_drat(&cnf, SolveLimits::default(), &[], 100, &mut proof).unwrap();
        assert_eq!(solve.status, SatStatus::Unsatisfiable);
        let checked = verify_drat_cnf(&cnf, &proof, DratLimits::default());
        assert!(checked.accepted, "{}", checked.message);
        assert_eq!(checked.proof_records, solve.proof_record_count);
        let rejected = verify_drat_cnf(&cnf, b"1 0\n", DratLimits::default());
        assert!(!rejected.accepted);
    }

    fn naive_rup(formula: &[Vec<i32>], variables: usize, candidate: &[i32]) -> bool {
        fn enqueue(values: &mut [i8], literal: i32) -> i8 {
            let index = literal.unsigned_abs() as usize;
            let value = i8::from(literal > 0);
            if values[index] < 0 {
                values[index] = value;
                1
            } else if values[index] == value {
                0
            } else {
                -1
            }
        }

        let mut values = vec![-1_i8; variables + 1];
        for literal in candidate {
            if enqueue(&mut values, -literal) < 0 {
                return true;
            }
        }
        loop {
            let mut changed = false;
            for clause in formula {
                let mut satisfied = false;
                let mut unassigned = 0;
                let mut unit = 0;
                for literal in clause {
                    let value = values[literal.unsigned_abs() as usize];
                    if value < 0 {
                        unassigned += 1;
                        unit = *literal;
                    } else if (*literal > 0) == (value != 0) {
                        satisfied = true;
                        break;
                    }
                }
                if satisfied {
                    continue;
                }
                if unassigned == 0 {
                    return true;
                }
                if unassigned == 1 {
                    match enqueue(&mut values, unit) {
                        -1 => return true,
                        1 => changed = true,
                        _ => {}
                    }
                }
            }
            if !changed {
                return false;
            }
        }
    }

    fn naive_rat(formula: &[Vec<i32>], variables: usize, candidate: &[i32]) -> bool {
        if candidate.is_empty() {
            return false;
        }
        for pivot in candidate {
            let mut valid = true;
            for clause in formula {
                if !clause.contains(&(-pivot)) {
                    continue;
                }
                let mut resolvent: Vec<_> = candidate
                    .iter()
                    .copied()
                    .filter(|literal| literal != pivot)
                    .chain(
                        clause
                            .iter()
                            .copied()
                            .filter(|literal| literal != &(-pivot)),
                    )
                    .collect();
                resolvent.sort_unstable_by(|left, right| {
                    left.unsigned_abs()
                        .cmp(&right.unsigned_abs())
                        .then_with(|| left.cmp(right))
                });
                resolvent.dedup();
                let tautological = resolvent.windows(2).any(|pair| pair[0] == -pair[1]);
                if !tautological && !naive_rup(formula, variables, &resolvent) {
                    valid = false;
                    break;
                }
            }
            if valid {
                return true;
            }
        }
        false
    }

    fn all_two_variable_clauses() -> Vec<Vec<i32>> {
        let mut clauses = Vec::new();
        for encoded in 0..9 {
            let mut remaining = encoded;
            let mut clause = Vec::new();
            for variable in 1..=2 {
                match remaining % 3 {
                    1 => clause.push(variable),
                    2 => clause.push(-variable),
                    _ => {}
                }
                remaining /= 3;
            }
            clauses.push(clause);
        }
        clauses
    }

    #[test]
    fn matches_independent_full_scan_rup_and_rat_oracles_for_every_two_variable_formula() {
        let candidates = all_two_variable_clauses();
        let mut checked = 0;
        for mask in 0_u16..(1 << candidates.len()) {
            let clauses: Vec<_> = candidates
                .iter()
                .enumerate()
                .filter(|(index, _)| mask & (1 << index) != 0)
                .map(|(_, clause)| clause.clone())
                .collect();
            let mut formula = Formula {
                variables: 2,
                ..Formula::default()
            };
            for clause in &clauses {
                formula.push_clause(clause.clone()).unwrap();
            }
            for candidate in &candidates {
                let mut no_memory_check = None;
                assert_eq!(
                    rup(
                        &formula,
                        candidate,
                        0,
                        DratLimits::default(),
                        &mut no_memory_check,
                    )
                    .unwrap(),
                    naive_rup(&clauses, 2, candidate),
                    "RUP mismatch: formula={clauses:?}, candidate={candidate:?}"
                );
                assert_eq!(
                    rat(
                        &formula,
                        candidate,
                        0,
                        DratLimits::default(),
                        &mut no_memory_check,
                    )
                    .unwrap(),
                    naive_rat(&clauses, 2, candidate),
                    "RAT mismatch: formula={clauses:?}, candidate={candidate:?}"
                );
                checked += 1;
            }
        }
        assert_eq!(checked, 512 * 9);
    }

    #[test]
    fn accepts_rup_refutation_and_normalized_deletion() {
        let cnf = b"p cnf 1 3\n1 0\n-1 0\n1 1 0\n";
        let result = check(cnf, b"d 1 1 0\n0\n");
        assert!(result.accepted, "{}", result.message);
        assert_eq!(result.proof_records, 2);
    }

    #[test]
    fn accepts_a_rat_only_addition_then_rup_refutation() {
        let cnf = b"p cnf 3 4\n1 2 0\n1 -2 0\n-1 2 0\n-1 -2 0\n";
        let formula = super::parse_dimacs(cnf, DratLimits::default()).unwrap();
        let mut no_memory_check = None;
        assert!(
            !rup(
                &formula,
                &[3],
                0,
                DratLimits::default(),
                &mut no_memory_check,
            )
            .unwrap()
        );
        assert!(
            rat(
                &formula,
                &[3],
                0,
                DratLimits::default(),
                &mut no_memory_check,
            )
            .unwrap()
        );
        let result = check(cnf, b"3 0\n1 0\n-1 0\n0\n");
        assert!(result.accepted, "{}", result.message);
        assert_eq!(result.proof_records, 4);
    }

    #[test]
    fn rejects_false_empty_clause_missing_deletion_and_records_after_empty() {
        let satisfiable = b"p cnf 1 1\n1 0\n";
        assert_eq!(
            check(satisfiable, b"0\n").message,
            "added clause is neither RUP nor RAT"
        );
        assert_eq!(
            check(b"p cnf 1 0\n", b"d 1 0\n0\n").message,
            "deletion record names a clause not in the database"
        );
        assert_eq!(
            check(b"p cnf 1 2\n1 0\n-1 0\n", b"0\n1 0\n").message,
            "proof contains a record after the empty clause"
        );
    }

    #[test]
    fn rejects_bad_framing_and_classifies_resource_limits() {
        assert_eq!(
            check(b"p cnf 1 1\n1 0\n", b"d\n").message,
            "DRAT line 1: deletion record has no clause"
        );
        let memory_limited = DratLimits {
            maximum_memory_bytes: 1,
            ..DratLimits::default()
        };
        let stopped = verify_drat(b"p cnf 1 2\n1 0\n-1 0\n", b"0\n", memory_limited);
        assert!(stopped.resource_limited);
        assert!(!stopped.accepted);

        let line_limited = DratLimits {
            maximum_line_bytes: 4,
            ..DratLimits::default()
        };
        let stopped = verify_drat(b"p cnf 1 0\n", b"0\n", line_limited);
        assert!(stopped.resource_limited);
        assert!(!stopped.accepted);
    }

    #[test]
    fn watches_relocate_across_a_multi_step_proof_and_deletion() {
        let cnf = b"p cnf 5 5\n1 2 3 0\n-1 4 0\n4 -2 0\n2 -3 0\n5 -4 0\n";
        let result = check(cnf, b"5 0\n4 0\nd 5 0\n0\n");
        assert_eq!(result.message, "added clause is neither RUP nor RAT");
    }
}
