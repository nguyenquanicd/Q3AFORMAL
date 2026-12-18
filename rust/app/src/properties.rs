use std::ffi::OsStr;
use std::io::Write;
use std::path::Path;
use std::process::ExitCode;

/// Native Rust path for the direct-signal `properties ... --json` subset.
/// Unsupported projects are delegated to the reference executable.
pub fn run(manifest: &OsStr) -> Option<ExitCode> {
    let output = q3aformal_source_manager::inspect_properties_json(Path::new(manifest))?;
    #[cfg(windows)]
    let output = output.replace('\n', "\r\n");
    let _ = std::io::stdout().lock().write_all(output.as_bytes());
    Some(ExitCode::SUCCESS)
}

/// Native Rust path for the legacy `properties MANIFEST` output shape.
pub fn run_text(manifest: &OsStr) -> Option<ExitCode> {
    let output = q3aformal_source_manager::inspect_properties_legacy_json(Path::new(manifest))?;
    #[cfg(windows)]
    let output = output.replace('\n', "\r\n");
    let _ = std::io::stdout().lock().write_all(output.as_bytes());
    Some(ExitCode::SUCCESS)
}
