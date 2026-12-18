use q3aformal_sat::{
    ARTIFACT_SCHEMA, ArtifactMetadata, CHECKER_ID, DratLimits, SatStatus, SolveLimits, SolverError,
    artifact_checker_limits, read_dimacs_reader_with_memory, sha256_reader,
    solve_cnf_with_drat_memory, verify_drat_artifact_with_cnf_reader_memory,
    write_drat_artifact_stream,
};
use std::ffi::OsString;
use std::fs::{self, File, OpenOptions};
use std::io::{BufReader, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::process::ExitCode;

mod memory_budget;

const MAX_PROOF_RECORDS: u64 = 1_000_000;
const MAX_SEARCH_NODES: u64 = 1_000_000;

fn main() -> ExitCode {
    let arguments: Vec<OsString> = std::env::args_os().skip(1).collect();
    ExitCode::from(run(&arguments))
}

fn run(arguments: &[OsString]) -> u8 {
    if arguments.len() == 1 && arguments[0] == "--version" {
        println!("Q3A_PROOF_CHECKER_ID {CHECKER_ID}");
        println!("Q3A_PROOF_ARTIFACT_SCHEMA {ARTIFACT_SCHEMA}");
        return 0;
    }
    let creating = arguments.first().is_some_and(|arg| arg == "--create-drat");
    let checking = arguments.first().is_some_and(|arg| arg == "--check-drat");
    if !creating && !checking {
        usage();
        return 2;
    }
    if arguments.len() != 7 || arguments[3] != "--model-sha256" || arguments[5] != "--query-kind" {
        usage();
        return 2;
    }

    match execute(creating, arguments) {
        Ok(code) => code,
        Err((code, message, stdout)) => {
            match stdout {
                Some(ErrorPrefix::Stdout(prefix)) => {
                    println!("{prefix}");
                    println!("Q3A_PROOF_DIAGNOSTIC {message}");
                }
                Some(ErrorPrefix::Stderr(prefix)) => {
                    eprintln!("{prefix}");
                    eprintln!("Q3A_PROOF_DIAGNOSTIC {message}");
                }
                None => eprintln!("Q3A_PROOF_ERROR {message}"),
            }
            code
        }
    }
}

fn usage() {
    eprintln!(
        "usage:\n  q3aformal-proofcheck --create-drat <input.cnf> <output.q3adrat> --model-sha256 <hash> --query-kind <kind>\n  q3aformal-proofcheck --check-drat <input.cnf> <proof.q3adrat> --model-sha256 <hash> --query-kind <kind>"
    );
}

#[derive(Clone, Copy)]
enum ErrorPrefix {
    Stdout(&'static str),
    Stderr(&'static str),
}

type CliError = (u8, String, Option<ErrorPrefix>);

fn execute(creating: bool, arguments: &[OsString]) -> Result<u8, CliError> {
    let memory_budget = memory_budget::MemoryBudget::new().map_err(|message| (1, message, None))?;
    if let Err(message) = memory_budget.check(0) {
        return Err(memory_error(creating, message));
    }
    let cnf_path = PathBuf::from(&arguments[1]);
    let artifact_path = PathBuf::from(&arguments[2]);
    let model_hash =
        arguments[4]
            .to_str()
            .ok_or((1, "model hash is not valid UTF-8".to_owned(), None))?;
    let query_kind =
        arguments[6]
            .to_str()
            .ok_or((1, "query kind is not valid UTF-8".to_owned(), None))?;

    if creating && same_existing_file(&cnf_path, &artifact_path).map_err(io_error)? {
        return Err((
            1,
            "output path must not overwrite the CNF input".to_owned(),
            None,
        ));
    }

    let mut cnf_file = open_write_locked(&cnf_path).map_err(io_error)?;
    let query_hash = sha256_reader(&mut cnf_file).map_err(|error| (1, error.to_string(), None))?;
    cnf_file.seek(SeekFrom::Start(0)).map_err(io_error)?;

    let mut limits = artifact_checker_limits(query_kind);
    limits.maximum_memory_bytes = memory_budget
        .remaining()
        .map_err(|message| (1, message, None))?;
    limits.reported_memory_limit_bytes = memory_budget.reported_limit();
    if creating {
        let cnf = read_dimacs_reader_with_memory(BufReader::new(&mut cnf_file), |pending| {
            memory_budget.check(pending)
        })
        .map_err(|error| {
            if error.resource_limited() {
                memory_error(creating, error.to_string())
            } else {
                (1, format!("invalid CNF: {error}"), None)
            }
        })?;
        if let Some(message) = input_limit_error(&cnf, limits) {
            return Err((
                3,
                message,
                Some(ErrorPrefix::Stdout("Q3A_PROOF_STATUS UNKNOWN")),
            ));
        }
        limits.maximum_memory_bytes = memory_budget
            .remaining()
            .map_err(|message| (1, message, None))?;
        limits.reported_memory_limit_bytes = memory_budget.reported_limit();
        let staging = StagedArtifact::new(&artifact_path).map_err(io_error)?;
        let mut proof_body = OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(staging.body_path())
            .map_err(io_error)?;
        let result = solve_cnf_with_drat_memory(
            &cnf,
            SolveLimits {
                decisions: MAX_SEARCH_NODES,
                ..SolveLimits::default()
            },
            &[],
            MAX_PROOF_RECORDS,
            &mut proof_body,
            |pending| memory_budget.check(pending),
        )
        .map_err(|error| match error {
            SolverError::MemoryBudget(message) => memory_error(creating, message),
            other => (1, other.to_string(), None),
        })?;
        proof_body.flush().map_err(io_error)?;
        drop(proof_body);
        match result.status {
            SatStatus::Satisfiable => {
                println!("Q3A_PROOF_STATUS SAT_NO_REFUTATION");
                println!("Q3A_PROOF_SEARCH_NODES {}", result.decisions);
                return Ok(0);
            }
            SatStatus::Unknown => {
                println!("Q3A_PROOF_STATUS UNKNOWN");
                println!(
                    "Q3A_PROOF_DIAGNOSTIC {}",
                    result.limit_reason.unwrap_or("proof search limit reached")
                );
                return Ok(3);
            }
            SatStatus::Unsatisfiable => {}
        }
        if result.proof_record_count == 0 {
            return Err((
                1,
                "UNSAT result did not contain a complete DRAT proof".to_owned(),
                None,
            ));
        }

        let metadata = ArtifactMetadata {
            query_kind: query_kind.to_owned(),
            checker_id: CHECKER_ID.to_owned(),
            model_sha256: model_hash.to_owned(),
            query_sha256: query_hash,
        };
        {
            let output = OpenOptions::new()
                .write(true)
                .create_new(true)
                .open(staging.path())
                .map_err(io_error)?;
            let proof_body = File::open(staging.body_path()).map_err(io_error)?;
            let written = write_drat_artifact_stream(
                proof_body,
                result.proof_record_count,
                &metadata,
                output,
            );
            if !written.accepted {
                return Err((1, written.message, None));
            }
        }
        let records = result.proof_record_count;
        let search_nodes = result.decisions;
        cnf_file.seek(SeekFrom::Start(0)).map_err(io_error)?;
        limits.maximum_memory_bytes = memory_budget
            .remaining()
            .map_err(|message| (1, message, None))?;
        limits.reported_memory_limit_bytes = memory_budget.reported_limit();
        let checked = {
            let artifact_input = open_write_locked(staging.path()).map_err(io_error)?;
            verify_drat_artifact_with_cnf_reader_memory(
                BufReader::new(&mut cnf_file),
                artifact_input,
                &metadata,
                limits,
                |pending| memory_budget.check(pending),
            )
        };
        if !checked.accepted {
            if checked.resource_limited {
                println!("Q3A_PROOF_STATUS UNKNOWN");
                println!("Q3A_PROOF_DIAGNOSTIC {}", checked.message);
                return Ok(3);
            }
            return Err((
                1,
                format!(
                    "generated artifact failed independent checking: {}",
                    checked.message
                ),
                None,
            ));
        }
        if same_existing_file(&cnf_path, &artifact_path).map_err(io_error)? {
            return Err((
                1,
                "output path must not overwrite the CNF input".to_owned(),
                None,
            ));
        }
        staging.publish(&artifact_path).map_err(io_error)?;
        println!("Q3A_PROOF_STATUS DRAT_WRITTEN_AND_CHECKED");
        println!("Q3A_PROOF_RECORDS {records}");
        println!("Q3A_PROOF_SEARCH_NODES {search_nodes}");
        println!("Q3A_PROOF_CHECKER_ID {}", metadata.checker_id);
        println!("Q3A_PROOF_MODEL_SHA256 {}", metadata.model_sha256);
        println!("Q3A_PROOF_QUERY_SHA256 {}", metadata.query_sha256);
        Ok(0)
    } else {
        let metadata = ArtifactMetadata {
            query_kind: query_kind.to_owned(),
            checker_id: CHECKER_ID.to_owned(),
            model_sha256: model_hash.to_owned(),
            query_sha256: query_hash,
        };
        limits.maximum_memory_bytes = memory_budget
            .remaining()
            .map_err(|message| (1, message, None))?;
        limits.reported_memory_limit_bytes = memory_budget.reported_limit();
        let artifact_input = open_write_locked(&artifact_path).map_err(io_error)?;
        let checked = verify_drat_artifact_with_cnf_reader_memory(
            BufReader::new(&mut cnf_file),
            artifact_input,
            &metadata,
            limits,
            |pending| memory_budget.check(pending),
        );
        if !checked.accepted {
            let diagnostic = if checked.resource_limited {
                "Q3A_PROOF_CHECK RESOURCE_LIMIT"
            } else {
                return Err((
                    1,
                    checked.message,
                    Some(ErrorPrefix::Stderr("Q3A_PROOF_CHECK REJECTED")),
                ));
            };
            println!("{diagnostic}");
            println!("Q3A_PROOF_DIAGNOSTIC {}", checked.message);
            return Ok(3);
        }
        println!("Q3A_PROOF_CHECK ACCEPTED");
        println!("Q3A_PROOF_RECORDS {}", checked.proof_records);
        println!("Q3A_PROOF_CHECKER_ID {}", metadata.checker_id);
        println!("Q3A_PROOF_MODEL_SHA256 {}", metadata.model_sha256);
        println!("Q3A_PROOF_QUERY_SHA256 {}", metadata.query_sha256);
        Ok(0)
    }
}

fn input_limit_error(cnf: &q3aformal_sat::Cnf, limits: DratLimits) -> Option<String> {
    if cnf.variable_count() > limits.maximum_variables {
        return Some("DRAT checker variable limit exceeded".to_owned());
    }
    if cnf.clause_count() as u64 > limits.maximum_cnf_clauses {
        return Some("DRAT checker clause limit exceeded".to_owned());
    }
    let literals = (0..cnf.clause_count()).try_fold(0_u64, |total, index| {
        total.checked_add(cnf.clause(index)?.len() as u64)
    });
    if literals.is_none_or(|count| count > limits.maximum_cnf_literals) {
        return Some("DRAT checker CNF literal limit exceeded".to_owned());
    }
    None
}

fn memory_error(creating: bool, message: String) -> CliError {
    (
        3,
        message,
        Some(ErrorPrefix::Stdout(if creating {
            "Q3A_PROOF_STATUS UNKNOWN"
        } else {
            "Q3A_PROOF_CHECK RESOURCE_LIMIT"
        })),
    )
}

fn same_existing_file(left: &Path, right: &Path) -> std::io::Result<bool> {
    if !left.exists() || !right.exists() {
        return Ok(false);
    }
    let left = fs::canonicalize(left)?;
    let right = fs::canonicalize(right)?;
    Ok(left == right)
}

fn io_error(error: std::io::Error) -> CliError {
    (1, error.to_string(), None)
}

fn open_write_locked(path: &Path) -> std::io::Result<File> {
    let mut options = OpenOptions::new();
    options.read(true);
    #[cfg(windows)]
    {
        use std::os::windows::fs::OpenOptionsExt;
        const FILE_SHARE_READ: u32 = 0x0000_0001;
        options.share_mode(FILE_SHARE_READ);
    }
    let file = options.open(path).map_err(|error| {
        std::io::Error::new(
            error.kind(),
            format!(
                "cannot open input for reading with writes denied: {}",
                path.display()
            ),
        )
    })?;
    if !file.metadata()?.is_file() {
        return Err(std::io::Error::other(format!(
            "cannot open input for reading with writes denied: {}",
            path.display()
        )));
    }
    #[cfg(unix)]
    file.try_lock_shared().map_err(|error| {
        std::io::Error::new(
            std::io::Error::from(error).kind(),
            format!(
                "cannot open input for reading with writes denied: {}",
                path.display()
            ),
        )
    })?;
    Ok(file)
}

struct StagedArtifact {
    directory: PathBuf,
    path: PathBuf,
    body_path: PathBuf,
    published: bool,
}

impl StagedArtifact {
    fn new(destination: &Path) -> std::io::Result<Self> {
        let nonce = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap_or_default()
            .as_nanos();
        for attempt in 0..8 {
            let mut directory = destination.as_os_str().to_os_string();
            directory.push(format!(".stage-{nonce}-{attempt}"));
            let directory = PathBuf::from(directory);
            match fs::create_dir(&directory) {
                Ok(()) => {
                    let path = directory.join("artifact");
                    let body_path = directory.join("proof-body.drat");
                    return Ok(Self {
                        directory,
                        path,
                        body_path,
                        published: false,
                    });
                }
                Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
                Err(error) => return Err(std::io::Error::new(error.kind(), error.to_string())),
            }
        }
        Err(std::io::Error::other(
            "cannot reserve a directory for staged proof output",
        ))
    }

    fn path(&self) -> &Path {
        &self.path
    }

    fn body_path(&self) -> &Path {
        &self.body_path
    }

    fn publish(mut self, destination: &Path) -> std::io::Result<()> {
        fs::remove_file(&self.body_path)?;
        fs::rename(&self.path, destination)?;
        self.published = true;
        fs::remove_dir(&self.directory)?;
        Ok(())
    }
}

impl Drop for StagedArtifact {
    fn drop(&mut self) {
        if !self.published {
            let _ = fs::remove_file(&self.body_path);
            let _ = fs::remove_file(&self.path);
            let _ = fs::remove_dir(&self.directory);
        }
    }
}
