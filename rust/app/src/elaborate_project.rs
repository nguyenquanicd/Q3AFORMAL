use std::ffi::OsStr;
use std::io::Write;
use std::path::Path;
use std::process::ExitCode;

/// Native Rust path for projects whose complete T-IR fits the current bounded
/// source-manager subset. Unsupported projects use the C++ reference path.
pub fn run(manifest: &OsStr) -> Option<ExitCode> {
    let output = q3aformal_source_manager::inspect_elaborated_project_json(Path::new(manifest))?;
    #[cfg(windows)]
    let output = output.replace('\n', "\r\n");
    let _ = std::io::stdout().lock().write_all(output.as_bytes());
    Some(ExitCode::SUCCESS)
}

/// Native Rust path for the supported human-readable elaboration report.
pub fn run_text(manifest: &OsStr) -> Option<ExitCode> {
    let output = q3aformal_source_manager::inspect_elaborated_project_report(Path::new(manifest))?;
    #[cfg(windows)]
    let output = output.replace('\n', "\r\n");
    let _ = std::io::stdout().lock().write_all(output.as_bytes());
    Some(ExitCode::SUCCESS)
}
