//! SAT input foundations ported from Q3AFORMAL's C++17 implementation.
//!
//! The parser preserves the product's DIMACS CNF validation order and does
//! not yet solve the parsed formula. The native CDCL engine is a separate port
//! unit so its result and proof semantics can be gated independently.

use std::fmt;

pub type Literal = i32;

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct Cnf {
    pub variable_count: u32,
    pub clauses: Vec<Vec<Literal>>,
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

fn row_tokens(row: &[u8]) -> Vec<&[u8]> {
    let mut result = Vec::new();
    let mut index = 0;
    while index < row.len() {
        while index < row.len() && is_ascii_space(row[index]) {
            index += 1;
        }
        let start = index;
        while index < row.len() && !is_ascii_space(row[index]) {
            index += 1;
        }
        if start != index {
            result.push(&row[start..index]);
        }
    }
    result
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
    let mut clauses = Vec::new();
    let mut pending_clause = Vec::new();

    for (line_index, row) in input.split(|byte| *byte == b'\n').enumerate() {
        let line = line_index + 1;
        let tokens = row_tokens(row);
        let Some(first) = tokens.first().copied() else {
            continue;
        };
        if first == b"c" {
            continue;
        }

        if first == b"p" {
            if header_seen || !clauses.is_empty() || !pending_clause.is_empty() {
                return Err(DimacsError(format!(
                    "line {line}: DIMACS header must appear once before clauses"
                )));
            }
            if tokens.len() != 4 {
                return Err(DimacsError(format!(
                    "line {line}: expected 'p cnf <variables> <clauses>'"
                )));
            }
            if tokens[1] != b"cnf" {
                return Err(DimacsError(format!(
                    "line {line}: only DIMACS 'cnf' format is supported"
                )));
            }
            declared_variables = parse_unsigned(tokens[2], "variable count", line)?;
            declared_clauses = parse_unsigned(tokens[3], "clause count", line)?;
            if declared_variables > i32::MAX as u64 {
                return Err(DimacsError(format!(
                    "line {line}: variable count exceeds the supported literal range"
                )));
            }
            header_seen = true;
            continue;
        }

        if !header_seen {
            return Err(DimacsError(format!(
                "line {line}: clause data appears before the DIMACS header"
            )));
        }

        for token in tokens {
            let value = parse_integer(token, line)?;
            if value == 0 {
                clauses.push(std::mem::take(&mut pending_clause));
                if clauses.len() as u64 > declared_clauses {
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
    if clauses.len() as u64 != declared_clauses {
        return Err(DimacsError(
            "DIMACS clause count does not match the problem header".to_owned(),
        ));
    }

    Ok(Cnf {
        variable_count: declared_variables as u32,
        clauses,
    })
}

#[cfg(test)]
mod tests {
    use super::{Cnf, read_dimacs};

    #[test]
    fn parses_comments_and_clauses_split_across_lines() {
        assert_eq!(
            read_dimacs(b"c sample\np cnf 3 2\n1 -2\n3 0\n-1 0\n").unwrap(),
            Cnf {
                variable_count: 3,
                clauses: vec![vec![1, -2, 3], vec![-1]],
            }
        );
    }

    #[test]
    fn preserves_empty_clauses_and_zero_variable_formulas() {
        assert_eq!(
            read_dimacs(b"p cnf 0 1\n0\n").unwrap(),
            Cnf {
                variable_count: 0,
                clauses: vec![vec![]],
            }
        );
    }

    #[test]
    fn accepts_crlf_and_ascii_whitespace_like_the_cpp_stream_parser() {
        assert_eq!(
            read_dimacs(b"\tc\tcomment\r\np\tcnf\t1\t1\r\n 1\t0\r\n").unwrap(),
            Cnf {
                variable_count: 1,
                clauses: vec![vec![1]],
            }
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
}
