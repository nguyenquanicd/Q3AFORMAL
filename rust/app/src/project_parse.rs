use std::ffi::OsStr;
use std::io::Write;
use std::path::Path;
use std::process::ExitCode;

/// Native Rust path for the supported `--parse-project ... --json` subset.
/// `None` asks the front door to use the reference executable.
pub fn run(manifest: &OsStr) -> Option<ExitCode> {
    let output = q3aformal_source_manager::inspect_project_json(Path::new(manifest))?;
    #[cfg(windows)]
    let output = output.replace('\n', "\r\n");
    let _ = std::io::stdout().lock().write_all(output.as_bytes());
    Some(ExitCode::SUCCESS)
}
