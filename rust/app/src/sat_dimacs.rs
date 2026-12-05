use q3aformal_sat::{SatStatus, SolveLimits, SolverError, read_dimacs_reader, solve_cnf};
use std::ffi::OsString;
use std::fs::File;
use std::io::{BufReader, Write};
use std::path::Path;
use std::process::ExitCode;

pub fn run(arguments: &[OsString]) -> ExitCode {
    if arguments.is_empty() {
        return error("Q3A_SAT_ERROR --sat-dimacs requires an input file\n", 2);
    }

    let mut limits = SolveLimits::default();
    let mut assumptions = Vec::new();
    let mut index = 1;
    while index < arguments.len() {
        let option = arguments[index].to_string_lossy();
        index += 1;
        if option == "--assume" {
            let Some(raw_literal) = arguments.get(index) else {
                return error("Q3A_SAT_ERROR --assume requires a signed literal\n", 2);
            };
            index += 1;
            let literal_text = raw_literal.to_string_lossy();
            let Some(literal) = parse_signed(&literal_text) else {
                return error(
                    &format!("Q3A_SAT_ERROR invalid signed assumption literal '{literal_text}'\n"),
                    2,
                );
            };
            if literal == 0 || i32::try_from(literal).is_err() {
                return error(
                    &format!("Q3A_SAT_ERROR invalid signed assumption literal '{literal_text}'\n"),
                    2,
                );
            }
            assumptions.push(literal as i32);
            continue;
        }

        let Some(raw_value) = arguments.get(index) else {
            return error(
                &format!("Q3A_SAT_ERROR option '{option}' is missing its value\n"),
                2,
            );
        };
        index += 1;
        let value_text = raw_value.to_string_lossy();
        let Some(value) = parse_unsigned(&value_text) else {
            return error(
                &format!("Q3A_SAT_ERROR invalid non-negative limit '{value_text}'\n"),
                2,
            );
        };
        match option.as_ref() {
            "--decision-limit" => limits.decisions = value,
            "--propagation-limit" => limits.propagations = value,
            _ => {
                return error(&format!("Q3A_SAT_ERROR unknown SAT option '{option}'\n"), 2);
            }
        }
    }

    let input_path = Path::new(&arguments[0]);
    let input = match File::open(input_path) {
        Ok(input) => input,
        Err(_) => return error("Q3A_SAT_ERROR cannot open DIMACS input\n", 1),
    };
    let cnf = match read_dimacs_reader(BufReader::new(input)) {
        Ok(cnf) => cnf,
        Err(error_message) => {
            return error(&format!("Q3A_SAT_INPUT_ERROR {error_message}\n"), 1);
        }
    };
    let result = match solve_cnf(&cnf, limits, &assumptions) {
        Ok(result) => result,
        Err(error_message) => {
            let message = match error_message {
                SolverError::InvalidAssumption(_) => {
                    "SAT assumption references an invalid variable".to_owned()
                }
                other => other.to_string(),
            };
            return error(&format!("Q3A_SAT_ERROR {message}\n"), 1);
        }
    };

    let mut output = format!(
        "Q3A_SAT_STATUS {}\nQ3A_SAT_STATS variables={} clauses={} assumptions={} decisions={} propagations={} conflicts={} learned={} backjumps={} nonchrono_backjumps={}\n",
        status_name(result.status),
        cnf.variable_count(),
        cnf.clause_count(),
        assumptions.len(),
        result.decisions,
        result.propagations,
        result.conflicts,
        result.learned_clauses,
        result.backjumps,
        result.nonchronological_backjumps,
    );
    if result.status == SatStatus::Satisfiable {
        output.push_str("Q3A_SAT_MODEL v");
        for variable in 1..=cnf.variable_count() {
            let value = result.assignment[variable as usize];
            let literal = if value == 0 {
                -i64::from(variable)
            } else {
                i64::from(variable)
            };
            output.push_str(&format!(" {literal}"));
        }
        output.push_str(" 0\n");
    }
    write_stdout(&output);
    if result.status == SatStatus::Unknown {
        ExitCode::from(3)
    } else {
        ExitCode::SUCCESS
    }
}

fn status_name(status: SatStatus) -> &'static str {
    match status {
        SatStatus::Satisfiable => "SAT",
        SatStatus::Unsatisfiable => "UNSAT",
        SatStatus::Unknown => "UNKNOWN",
    }
}

fn parse_unsigned(text: &str) -> Option<u64> {
    if text.is_empty() || !text.bytes().all(|byte| byte.is_ascii_digit()) {
        return None;
    }
    text.parse().ok()
}

fn parse_signed(text: &str) -> Option<i64> {
    let digits = text.strip_prefix('-').unwrap_or(text);
    if digits.is_empty() || !digits.bytes().all(|byte| byte.is_ascii_digit()) {
        return None;
    }
    text.parse().ok()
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
