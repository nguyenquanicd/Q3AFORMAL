//! SAT input foundations ported from Q3AFORMAL's C++17 implementation.
//!
//! The parser preserves the product's DIMACS CNF validation order and does
//! not yet solve the parsed formula. The native CDCL engine is a separate port
//! unit so its result and proof semantics can be gated independently.

use std::fmt;
use std::io::BufRead;

mod solver;
pub use solver::{
    SatStatus, SolveLimits, SolveResult, SolverError, solve_cnf, solve_cnf_with_drat,
    solve_cnf_with_drat_memory,
};

mod drat;
pub use drat::{DratCheckResult, DratLimits, verify_drat, verify_drat_cnf};

mod artifact;
pub use artifact::{
    ARTIFACT_SCHEMA, ArtifactMetadata, ArtifactResult, CHECKER_ID, artifact_checker_limits,
    artifact_metadata_for_inputs, verify_drat_artifact, verify_drat_artifact_for_inputs,
    verify_drat_artifact_from_reader, verify_drat_artifact_stream_for_inputs,
    verify_drat_artifact_with_cnf_reader, verify_drat_artifact_with_cnf_reader_memory,
    write_drat_artifact, write_drat_artifact_stream,
};

mod sha256;
pub use sha256::{
    HashError, Sha256, sha256_digest, sha256_hex, sha256_reader, sha256_reader_exact,
};

pub type Literal = i32;

mod cnf_builder;
pub use cnf_builder::{CnfBuildError, CnfBuilder};

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct Cnf {
    variable_count: u32,
    clause_offsets: Vec<usize>,
    literals: Vec<Literal>,
    contains_empty_clause: bool,
}

impl Cnf {
    pub fn variable_count(&self) -> u32 {
        self.variable_count
    }

    /// Clause count after the same duplicate, tautology, and empty-clause
    /// normalization used by the C++ solver.
    pub fn clause_count(&self) -> usize {
        self.clause_offsets.len() + usize::from(self.contains_empty_clause)
    }

    pub fn contains_empty_clause(&self) -> bool {
        self.contains_empty_clause
    }

    /// Checks a complete one-based model against every normalized clause.
    pub fn satisfies_assignment(&self, assignment: &[i8]) -> bool {
        if assignment.len() <= self.variable_count as usize {
            return false;
        }
        if assignment
            .iter()
            .skip(1)
            .take(self.variable_count as usize)
            .any(|value| !matches!(value, 0 | 1))
        {
            return false;
        }
        (0..self.clause_count()).all(|index| {
            self.clause(index).is_some_and(|clause| {
                clause.iter().any(|literal| {
                    let variable = literal.unsigned_abs() as usize;
                    let value = assignment[variable];
                    (value == 1 && *literal > 0) || (value == 0 && *literal < 0)
                })
            })
        })
    }

    /// Read a normalized clause. A single empty clause, when present, follows
    /// all stored nonempty clauses, matching the solver's compact arena view.
    pub fn clause(&self, index: usize) -> Option<&[Literal]> {
        if index >= self.clause_count() {
            return None;
        }
        if index == self.clause_offsets.len() {
            return Some(&[]);
        }
        let begin = self.clause_offsets[index];
        let end = self
            .clause_offsets
            .get(index + 1)
            .copied()
            .unwrap_or(self.literals.len());
        Some(&self.literals[begin..end])
    }

    /// Serialize the normalized permanent query clauses in the same DIMACS
    /// form used by the C++ solver's `write_dimacs` method.
    pub fn to_dimacs(&self) -> String {
        use std::fmt::Write as _;

        let mut output = String::new();
        let estimated = self
            .literals
            .len()
            .saturating_mul(12)
            .saturating_add(self.clause_count().saturating_mul(2))
            .saturating_add(48);
        output.reserve(estimated);
        let _ = writeln!(
            output,
            "p cnf {} {}",
            self.variable_count(),
            self.clause_count()
        );
        for index in 0..self.clause_count() {
            if let Some(clause) = self.clause(index) {
                for literal in clause {
                    let _ = write!(output, "{literal} ");
                }
                output.push_str("0\n");
            }
        }
        output
    }

    fn add_clause(&mut self, clause: &mut Vec<Literal>) -> Result<(), String> {
        self.add_clause_with_memory(clause, &mut None)
    }

    fn add_clause_with_memory(
        &mut self,
        clause: &mut Vec<Literal>,
        memory_check: &mut Option<&mut dyn FnMut(u64) -> Result<(), String>>,
    ) -> Result<(), String> {
        if clause.is_empty() {
            self.contains_empty_clause = true;
            return Ok(());
        }
        clause.sort_unstable_by(|left, right| {
            left.unsigned_abs()
                .cmp(&right.unsigned_abs())
                .then_with(|| left.cmp(right))
        });
        clause.dedup();
        if clause
            .windows(2)
            .any(|pair| i64::from(pair[0]) == -i64::from(pair[1]))
        {
            return Ok(());
        }
        let mut offsets = dimacs_append_reserve(&self.clause_offsets, 1);
        let mut literals = dimacs_append_reserve(&self.literals, clause.len());
        let pending = vector_growth_bytes(&self.clause_offsets, offsets)
            .saturating_add(vector_growth_bytes(&self.literals, literals));
        if pending != 0
            && let Some(check) = memory_check.as_deref_mut()
            && let Err(error) = check(pending)
        {
            // Allow the smallest necessary growth if the budget cannot fit spare capacity.
            offsets = 1;
            literals = clause.len();
            let required = vector_growth_bytes(&self.clause_offsets, offsets)
                .saturating_add(vector_growth_bytes(&self.literals, literals));
            if required == pending {
                return Err(format!("memory budget exceeded: {error}"));
            }
            check(required).map_err(|error| format!("memory budget exceeded: {error}"))?;
        }
        self.clause_offsets
            .try_reserve_exact(offsets)
            .map_err(|_| "DIMACS memory allocation failed for clause offsets".to_owned())?;
        self.literals
            .try_reserve_exact(literals)
            .map_err(|_| "DIMACS memory allocation failed for clause literals".to_owned())?;
        self.clause_offsets.push(self.literals.len());
        self.literals.extend_from_slice(clause);
        Ok(())
    }
}

fn dimacs_append_reserve<T>(values: &Vec<T>, additional: usize) -> usize {
    const MAX_SPARE_BYTES: usize = 256 * 1024;
    let required = values.len().saturating_add(additional);
    if required <= values.capacity() {
        return additional;
    }
    let spare = values
        .capacity()
        .min(MAX_SPARE_BYTES / size_of::<T>().max(1));
    required
        .max(values.capacity().saturating_add(spare))
        .saturating_sub(values.len())
}

fn vector_growth_bytes<T>(values: &Vec<T>, additional: usize) -> u64 {
    values
        .len()
        .saturating_add(additional)
        .saturating_sub(values.capacity())
        .saturating_mul(std::mem::size_of::<T>()) as u64
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct DimacsError(String);

impl fmt::Display for DimacsError {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(&self.0)
    }
}

impl std::error::Error for DimacsError {}

impl DimacsError {
    pub fn resource_limited(&self) -> bool {
        self.0.starts_with("memory budget exceeded:")
            || self.0.starts_with("DIMACS memory allocation failed")
    }
}

fn token_display(token: &[u8]) -> String {
    String::from_utf8_lossy(token).into_owned()
}

struct AsciiTokens<'a> {
    row: &'a [u8],
    offset: usize,
}

impl<'a> Iterator for AsciiTokens<'a> {
    type Item = &'a [u8];

    fn next(&mut self) -> Option<Self::Item> {
        while self.offset < self.row.len() && is_ascii_space(self.row[self.offset]) {
            self.offset += 1;
        }
        if self.offset == self.row.len() {
            return None;
        }
        let start = self.offset;
        while self.offset < self.row.len() && !is_ascii_space(self.row[self.offset]) {
            self.offset += 1;
        }
        Some(&self.row[start..self.offset])
    }
}

fn row_tokens(row: &[u8]) -> AsciiTokens<'_> {
    AsciiTokens { row, offset: 0 }
}

const fn is_ascii_space(byte: u8) -> bool {
    matches!(byte, b' ' | b'\t' | b'\r' | 0x0b | 0x0c)
}

fn parse_unsigned(token: &[u8], field: &str, line: usize) -> Result<u64, DimacsError> {
    if token.is_empty() || !token.iter().all(u8::is_ascii_digit) {
        return Err(DimacsError(format!(
            "line {line}: invalid {field} value '{}'",
            token_display(token)
        )));
    }
    token.iter().try_fold(0_u64, |value, byte| {
        value
            .checked_mul(10)
            .and_then(|value| value.checked_add(u64::from(byte - b'0')))
            .ok_or_else(|| {
                DimacsError(format!(
                    "line {line}: invalid {field} value '{}'",
                    token_display(token)
                ))
            })
    })
}

fn parse_integer(token: &[u8], line: usize) -> Result<i64, DimacsError> {
    let invalid = || {
        DimacsError(format!(
            "line {line}: invalid clause literal '{}'",
            token_display(token)
        ))
    };
    if token.is_empty() {
        return Err(invalid());
    }
    let (negative, digits) = if token[0] == b'-' {
        (true, &token[1..])
    } else {
        (false, token)
    };
    if digits.is_empty() || !digits.iter().all(u8::is_ascii_digit) {
        return Err(invalid());
    }
    let magnitude = digits.iter().try_fold(0_u64, |value, byte| {
        value
            .checked_mul(10)
            .and_then(|value| value.checked_add(u64::from(byte - b'0')))
            .ok_or_else(invalid)
    })?;
    if negative {
        if magnitude > (i64::MAX as u64) + 1 {
            return Err(invalid());
        }
        if magnitude == (i64::MAX as u64) + 1 {
            Ok(i64::MIN)
        } else {
            Ok(-(magnitude as i64))
        }
    } else if magnitude > i64::MAX as u64 {
        Err(invalid())
    } else {
        Ok(magnitude as i64)
    }
}

struct DimacsParser {
    header_seen: bool,
    declared_variables: u64,
    declared_clauses: u64,
    completed_clauses: u64,
    cnf: Cnf,
    pending_clause: Vec<Literal>,
}

impl DimacsParser {
    fn new() -> Self {
        Self {
            header_seen: false,
            declared_variables: 0,
            declared_clauses: 0,
            completed_clauses: 0,
            cnf: Cnf {
                variable_count: 0,
                clause_offsets: Vec::new(),
                literals: Vec::new(),
                contains_empty_clause: false,
            },
            pending_clause: Vec::new(),
        }
    }

    fn parse_line(
        &mut self,
        row: &[u8],
        line: usize,
        memory_check: &mut Option<&mut dyn FnMut(u64) -> Result<(), String>>,
    ) -> Result<(), DimacsError> {
        let mut tokens = row_tokens(row);
        let Some(first) = tokens.next() else {
            return Ok(());
        };
        if first == b"c" {
            return Ok(());
        }

        if first == b"p" {
            if self.header_seen || self.completed_clauses != 0 || !self.pending_clause.is_empty() {
                return Err(DimacsError(format!(
                    "line {line}: DIMACS header must appear once before clauses"
                )));
            }
            let (Some(format), Some(variables_text), Some(clauses_text)) =
                (tokens.next(), tokens.next(), tokens.next())
            else {
                return Err(DimacsError(format!(
                    "line {line}: expected 'p cnf <variables> <clauses>'"
                )));
            };
            if tokens.next().is_some() {
                return Err(DimacsError(format!(
                    "line {line}: expected 'p cnf <variables> <clauses>'"
                )));
            }
            if format != b"cnf" {
                return Err(DimacsError(format!(
                    "line {line}: only DIMACS 'cnf' format is supported"
                )));
            }
            self.declared_variables = parse_unsigned(variables_text, "variable count", line)?;
            self.declared_clauses = parse_unsigned(clauses_text, "clause count", line)?;
            if self.declared_variables > i32::MAX as u64 {
                return Err(DimacsError(format!(
                    "line {line}: variable count exceeds the supported literal range"
                )));
            }
            self.cnf.variable_count = self.declared_variables as u32;
            self.header_seen = true;
            return Ok(());
        }

        if !self.header_seen {
            return Err(DimacsError(format!(
                "line {line}: clause data appears before the DIMACS header"
            )));
        }

        for token in std::iter::once(first).chain(tokens) {
            let value = parse_integer(token, line)?;
            if value == 0 {
                self.cnf
                    .add_clause_with_memory(&mut self.pending_clause, memory_check)
                    .map_err(DimacsError)?;
                self.pending_clause.clear();
                self.completed_clauses += 1;
                if self.completed_clauses > self.declared_clauses {
                    return Err(DimacsError(format!(
                        "line {line}: more clauses than declared in the header"
                    )));
                }
                continue;
            }

            let variable = if value < 0 {
                value.unsigned_abs()
            } else {
                value as u64
            };
            if variable > self.declared_variables {
                return Err(DimacsError(format!(
                    "line {line}: clause literal exceeds the declared variable count"
                )));
            }
            if value < i32::MIN as i64 || value > i32::MAX as i64 {
                return Err(DimacsError(format!(
                    "line {line}: clause literal exceeds the supported range"
                )));
            }
            let pending = vector_growth_bytes(&self.pending_clause, 1);
            if pending != 0 {
                if let Some(check) = memory_check.as_deref_mut() {
                    check(pending)
                        .map_err(|error| DimacsError(format!("memory budget exceeded: {error}")))?;
                }
                self.pending_clause.try_reserve_exact(1).map_err(|_| {
                    DimacsError("DIMACS memory allocation failed for clause input".to_owned())
                })?;
            }
            self.pending_clause.push(value as Literal);
        }
        Ok(())
    }

    fn finish(self) -> Result<Cnf, DimacsError> {
        if !self.header_seen {
            return Err(DimacsError("missing DIMACS problem header".to_owned()));
        }
        if !self.pending_clause.is_empty() {
            return Err(DimacsError(
                "end of file reached before a clause terminator 0".to_owned(),
            ));
        }
        if self.completed_clauses != self.declared_clauses {
            return Err(DimacsError(
                "DIMACS clause count does not match the problem header".to_owned(),
            ));
        }
        Ok(self.cnf)
    }
}

/// Parse the product's supported DIMACS `p cnf` format from a byte slice.
/// This convenience API shares validation behavior with [`read_dimacs_reader`].
pub fn read_dimacs(input: &[u8]) -> Result<Cnf, DimacsError> {
    let mut parser = DimacsParser::new();
    let mut memory_check = None;
    for (line_index, row) in input.split(|byte| *byte == b'\n').enumerate() {
        parser.parse_line(row, line_index + 1, &mut memory_check)?;
    }
    parser.finish()
}

/// Parse DIMACS incrementally from a buffered reader, retaining only the
/// current input line plus the normalized CNF storage.
pub fn read_dimacs_reader<R: BufRead>(input: R) -> Result<Cnf, DimacsError> {
    read_dimacs_reader_internal(input, &mut None)
}

/// Parse DIMACS incrementally while invoking a memory checkpoint before each
/// input-line, pending-clause, or normalized-CNF capacity increase.
pub fn read_dimacs_reader_with_memory<R, F>(
    input: R,
    mut memory_check: F,
) -> Result<Cnf, DimacsError>
where
    R: BufRead,
    F: FnMut(u64) -> Result<(), String>,
{
    let mut checker: Option<&mut dyn FnMut(u64) -> Result<(), String>> = Some(&mut memory_check);
    read_dimacs_reader_internal(input, &mut checker)
}

fn read_dimacs_reader_internal<R: BufRead>(
    mut input: R,
    memory_check: &mut Option<&mut dyn FnMut(u64) -> Result<(), String>>,
) -> Result<Cnf, DimacsError> {
    let mut parser = DimacsParser::new();
    let mut row = Vec::new();
    let mut line_index = 0_usize;
    loop {
        row.clear();
        if !read_dimacs_line(&mut input, &mut row, memory_check)? {
            break;
        }
        line_index = line_index.checked_add(1).ok_or_else(|| {
            DimacsError("DIMACS input line count exceeds the supported range".to_owned())
        })?;
        parser.parse_line(&row, line_index, memory_check)?;
    }
    parser.finish()
}

fn read_dimacs_line<R: BufRead>(
    input: &mut R,
    row: &mut Vec<u8>,
    memory_check: &mut Option<&mut dyn FnMut(u64) -> Result<(), String>>,
) -> Result<bool, DimacsError> {
    loop {
        let available = input
            .fill_buf()
            .map_err(|error| DimacsError(format!("failed to read DIMACS input: {error}")))?;
        if available.is_empty() {
            return Ok(!row.is_empty());
        }
        let newline = available.iter().position(|byte| *byte == b'\n');
        let bytes_to_consume = newline.map_or(available.len(), |index| index + 1);
        let pending = vector_growth_bytes(row, bytes_to_consume);
        if pending != 0
            && let Some(check) = memory_check.as_deref_mut()
        {
            check(pending)
                .map_err(|error| DimacsError(format!("memory budget exceeded: {error}")))?;
        }
        row.try_reserve_exact(bytes_to_consume).map_err(|_| {
            DimacsError("DIMACS memory allocation failed for input line".to_owned())
        })?;
        row.extend_from_slice(&available[..bytes_to_consume]);
        input.consume(bytes_to_consume);
        if newline.is_some() {
            row.pop();
            return Ok(true);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::{read_dimacs, read_dimacs_reader, read_dimacs_reader_with_memory};
    use std::io::{BufReader, Cursor};

    #[test]
    fn streamed_dimacs_memory_checks_follow_buffer_growth() {
        let input = format!("p cnf 3 4096\n{}", "1 -2 3 0\n".repeat(4096));
        let mut checkpoints = 0;
        let parsed = read_dimacs_reader_with_memory(Cursor::new(&input), |_| {
            checkpoints += 1;
            Ok(())
        })
        .unwrap();
        assert_eq!(parsed, read_dimacs(input.as_bytes()).unwrap());
        assert!(checkpoints > 0 && checkpoints < 64, "{checkpoints}");
    }

    #[test]
    fn streamed_dimacs_retries_exact_growth_under_a_tight_budget() {
        let input = format!("p cnf 3 10\n{}", "1 2 3 0\n".repeat(10));
        let mut rejected = 0;
        let parsed = read_dimacs_reader_with_memory(Cursor::new(&input), |pending| {
            if pending > (size_of::<usize>() + 3 * size_of::<i32>()) as u64 {
                rejected += 1;
                return Err("reserve threshold".into());
            }
            Ok(())
        })
        .unwrap();
        assert_eq!(parsed, read_dimacs(input.as_bytes()).unwrap());
        assert!(rejected > 0);
        let error =
            read_dimacs_reader_with_memory(
                Cursor::new(&input),
                |_| Err("reserve threshold".into()),
            )
            .unwrap_err();
        assert!(error.resource_limited());
    }

    #[test]
    fn buffered_reader_matches_slice_parser_across_chunk_boundaries() {
        let samples: [&[u8]; 5] = [
            b"c sample\np cnf 3 2\n1 -2\n3 0\n-1 0\n",
            b"p cnf 2 2\r\n1 2 0\r\n-1 -2 0\r\n",
            b"p cnf 1 1\n0",
            b"p cnf 1 1\n+1 0\n",
            b"p cnf 1 2\n1 0\n",
        ];
        for sample in samples {
            let expected = read_dimacs(sample);
            let actual = read_dimacs_reader(BufReader::with_capacity(2, Cursor::new(sample)));
            assert_eq!(actual, expected, "sample: {:?}", sample);
        }
    }

    #[test]
    fn parses_comments_and_clauses_split_across_lines() {
        assert_eq!(
            read_dimacs(b"c sample\np cnf 3 2\n1 -2\n3 0\n-1 0\n")
                .unwrap()
                .clause(0),
            Some([1, -2, 3].as_slice())
        );
        let cnf = read_dimacs(b"c sample\np cnf 3 2\n1 -2\n3 0\n-1 0\n").unwrap();
        assert_eq!(cnf.variable_count(), 3);
        assert_eq!(cnf.clause_count(), 2);
        assert_eq!(cnf.clause(1), Some([-1].as_slice()));
    }

    #[test]
    fn serializes_normalized_dimacs_like_the_cpp_solver() {
        let cnf = read_dimacs(b"c sample\np cnf 3 3\n1 -2 0\n3 0\n0\n").unwrap();
        assert_eq!(cnf.to_dimacs(), "p cnf 3 3\n1 -2 0\n3 0\n0\n");
    }

    #[test]
    fn preserves_empty_clauses_and_zero_variable_formulas() {
        assert!(
            read_dimacs(b"p cnf 0 1\n0\n")
                .unwrap()
                .contains_empty_clause()
        );
        assert_eq!(read_dimacs(b"p cnf 0 1\n0\n").unwrap().clause_count(), 1);
    }

    #[test]
    fn accepts_crlf_and_ascii_whitespace_like_the_cpp_stream_parser() {
        assert_eq!(
            read_dimacs(b"\tc\tcomment\r\np\tcnf\t1\t1\r\n 1\t0\r\n")
                .unwrap()
                .clause(0),
            Some([1].as_slice())
        );
    }

    #[test]
    fn rejects_plus_signed_integer_like_from_chars() {
        assert_eq!(
            read_dimacs(b"p cnf 1 1\n+1 0\n").unwrap_err().to_string(),
            "line 2: invalid clause literal '+1'"
        );
    }

    #[test]
    fn rejects_duplicate_headers_after_clauses() {
        assert_eq!(
            read_dimacs(b"p cnf 1 1\n1 0\np cnf 1 1\n")
                .unwrap_err()
                .to_string(),
            "line 3: DIMACS header must appear once before clauses"
        );
    }

    #[test]
    fn rejects_an_unterminated_clause() {
        assert_eq!(
            read_dimacs(b"p cnf 1 1\n1\n").unwrap_err().to_string(),
            "end of file reached before a clause terminator 0"
        );
    }

    #[test]
    fn rejects_variable_and_clause_count_mismatches() {
        assert_eq!(
            read_dimacs(b"p cnf 1 1\n2 0\n").unwrap_err().to_string(),
            "line 2: clause literal exceeds the declared variable count"
        );
        assert_eq!(
            read_dimacs(b"p cnf 1 2\n1 0\n").unwrap_err().to_string(),
            "DIMACS clause count does not match the problem header"
        );
    }

    #[test]
    fn rejects_unrecognized_header_shape_and_format() {
        assert_eq!(
            read_dimacs(b"p cnf 1\n").unwrap_err().to_string(),
            "line 1: expected 'p cnf <variables> <clauses>'"
        );
        assert_eq!(
            read_dimacs(b"p dnf 1 0\n").unwrap_err().to_string(),
            "line 1: only DIMACS 'cnf' format is supported"
        );
    }

    #[test]
    fn normalizes_duplicates_drops_tautologies_and_stores_literals_flat() {
        let cnf = read_dimacs(b"p cnf 3 5\n-2 1 1 0\n-3 2 2 0\n1 -1 0\n0\n0\n").unwrap();
        assert_eq!(cnf.variable_count(), 3);
        assert_eq!(cnf.clause_count(), 3);
        assert_eq!(cnf.clause(0), Some([1, -2].as_slice()));
        assert_eq!(cnf.clause(1), Some([2, -3].as_slice()));
        assert_eq!(cnf.clause(2), Some([].as_slice()));
        assert!(cnf.contains_empty_clause());
    }

    #[test]
    fn a_header_after_a_tautology_is_still_rejected() {
        assert_eq!(
            read_dimacs(b"p cnf 1 1\n1 -1 0\np cnf 1 0\n")
                .unwrap_err()
                .to_string(),
            "line 3: DIMACS header must appear once before clauses"
        );
    }
}
