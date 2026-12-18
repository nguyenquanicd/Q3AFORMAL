use q3aformal_sat::{ARTIFACT_SCHEMA, CHECKER_ID, sha256_reader};
use std::fs::File;
use std::io::{self, Write};
use std::process::ExitCode;

use crate::prove_bmc::json_string;

pub(super) fn run() -> ExitCode {
    match version_json().and_then(|version| io::stdout().lock().write_all(version.as_bytes())) {
        Ok(()) => ExitCode::SUCCESS,
        Err(error) => {
            eprintln!("Q3A_VERSION_ERROR {error}");
            ExitCode::FAILURE
        }
    }
}

fn version_json() -> io::Result<String> {
    // Use the same executable digest as native proof run records.
    let binary = File::open(std::env::current_exe()?)?;
    let build_id = sha256_reader(binary).map_err(io::Error::other)?;
    Ok(format!(
        concat!(
            "{{\"schema_version\":1,\"tool\":\"q3aformal-sourcecheck\",",
            "\"build_id\":\"{}\",\"version\":{},\"source_commit\":{},\"source_dirty\":{},",
            "\"compiler\":{},\"build_configuration\":{},\"checker_id\":\"{}\",",
            "\"proof_artifact_schema\":{},\"pdr_invariant_schema\":3}}\n"
        ),
        build_id,
        json_string(env!("CARGO_PKG_VERSION")),
        json_string(env!("Q3A_RUST_SOURCE_COMMIT")),
        env!("Q3A_RUST_SOURCE_DIRTY"),
        json_string(env!("Q3A_RUST_COMPILER")),
        json_string(env!("Q3A_RUST_CONFIGURATION")),
        CHECKER_ID,
        ARTIFACT_SCHEMA,
    ))
}
