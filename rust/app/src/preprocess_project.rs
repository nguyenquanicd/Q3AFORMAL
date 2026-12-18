use std::ffi::OsStr;
use std::io::Write;
use std::path::Path;
use std::process::ExitCode;

/// Native Rust path for project preprocessing when parsing also confirms the
/// accepted frontend subset. Unsupported inputs remain on the reference path.
pub fn run(manifest: &OsStr) -> Option<ExitCode> {
    let output = q3aformal_source_manager::preprocess_project_json(Path::new(manifest))?;
    #[cfg(windows)]
    let output = output.replace('\n', "\r\n");
    let _ = std::io::stdout().lock().write_all(output.as_bytes());
    Some(ExitCode::SUCCESS)
}
