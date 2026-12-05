use std::ffi::OsStr;
use std::io::Write;
use std::path::Path;
use std::process::ExitCode;

/// Native Rust path for a bounded single-module lowering subset: scalar
/// combinational logic and limited unsigned packed-state updates. Unsupported
/// projects remain on the C++ reference path.
pub fn run(manifest: &OsStr) -> Option<ExitCode> {
    let mut output = q3aformal_source_manager::lower_scalar_assignments_json(Path::new(manifest))?;
    output.push('\n');
    #[cfg(windows)]
    let output = output.replace('\n', "\r\n");
    let _ = std::io::stdout().lock().write_all(output.as_bytes());
    Some(ExitCode::SUCCESS)
}
