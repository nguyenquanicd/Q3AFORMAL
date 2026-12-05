//! SAT input foundations ported from Q3AFORMAL's C++17 implementation.
//!
//! The parser preserves the product's DIMACS CNF validation order and does
//! not yet solve the parsed formula. The native CDCL engine is a separate port
//! unit so its result and proof semantics can be gated independently.

use std::fmt;

mod solver;
pub use solver::{
    SatStatus, SolveLimits, SolveResult, SolverError, solve_cnf, solve_cnf_with_drat,
};

mod drat;
pub use drat::{DratCheckResult, DratLimits, verify_drat};

mod artifact;
pub use artifact::{
    ARTIFACT_SCHEMA, ArtifactMetadata, ArtifactResult, CHECKER_ID, artifact_checker_limits,
    artifact_metadata_for_inputs, verify_drat_artifact, verify_drat_artifact_for_inputs,
    verify_drat_artifact_from_reader, verify_drat_artifact_stream_for_inputs, write_drat_artifact,
    write_drat_artifact_stream,
};

mod sha256;
pub use sha256::{
    HashError, Sha256, sha256_digest, sha256_hex, sha256_reader, sha256_reader_exact,
};

pub type Literal = i32;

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

    fn add_clause(&mut self, clause: &mut Vec<Literal>) {
        if clause.is_empty() {
            self.contains_empty_clause = true;
            return;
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
            return;
        }
        self.clause_offsets.push(self.literals.len());
        self.literals.extend_from_slice(clause);
    }
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct DimacsError(String);

impl fmt::Display for DimacsError {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(&self.0)
    }
}

impl std::error::Error for DimacsError {}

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

/// Parse the product's supported DIMACS `p cnf` format.
///
/// Input is byte-oriented to match the C++ stream parser. Non-ASCII token text
/// is retained in diagnostics using lossy UTF-8 rendering, while valid CNF
/// tokens remain strict ASCII integers and keywords.
pub fn read_dimacs(input: &[u8]) -> Result<Cnf, DimacsError> {
    let mut header_seen = false;
    let mut declared_variables = 0_u64;
    let mut declared_clauses = 0_u64;
    let mut completed_clauses = 0_u64;
    let mut cnf = Cnf {
        variable_count: 0,
        clause_offsets: Vec::new(),
        literals: Vec::new(),
        contains_empty_clause: false,
    };
    let mut pending_clause = Vec::new();

    for (line_index, row) in input.split(|byte| *byte == b'\n').enumerate() {
        let line = line_index + 1;
        let mut tokens = row_tokens(row);
        let Some(first) = tokens.next() else {
            continue;
        };
        if first == b"c" {
            continue;
        }

        if first == b"p" {
            if header_seen || completed_clauses != 0 || !pending_clause.is_empty() {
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
            declared_variables = parse_unsigned(variables_text, "variable count", line)?;
            declared_clauses = parse_unsigned(clauses_text, "clause count", line)?;
            if declared_variables > i32::MAX as u64 {
                return Err(DimacsError(format!(
                    "line {line}: variable count exceeds the supported literal range"
                )));
            }
            cnf.variable_count = declared_variables as u32;
            header_seen = true;
            continue;
        }

        if !header_seen {
            return Err(DimacsError(format!(
                "line {line}: clause data appears before the DIMACS header"
            )));
        }

        for token in std::iter::once(first).chain(tokens) {
            let value = parse_integer(token, line)?;
            if value == 0 {
                cnf.add_clause(&mut pending_clause);
                pending_clause.clear();
                completed_clauses += 1;
                if completed_clauses > declared_clauses {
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
            if variable > declared_variables {
                return Err(DimacsError(format!(
                    "line {line}: clause literal exceeds the declared variable count"
                )));
            }
            if value < i32::MIN as i64 || value > i32::MAX as i64 {
                return Err(DimacsError(format!(
                    "line {line}: clause literal exceeds the supported range"
                )));
            }
            pending_clause.push(value as Literal);
        }
    }

    if !header_seen {
        return Err(DimacsError("missing DIMACS problem header".to_owned()));
    }
    if !pending_clause.is_empty() {
        return Err(DimacsError(
            "end of file reached before a clause terminator 0".to_owned(),
        ));
    }
    if completed_clauses != declared_clauses {
        return Err(DimacsError(
            "DIMACS clause count does not match the problem header".to_owned(),
        ));
    }

    Ok(cnf)
}

#[cfg(test)]
mod tests {
    use super::read_dimacs;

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
