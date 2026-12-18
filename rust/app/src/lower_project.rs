use std::ffi::OsStr;
use std::io::Write;
use std::path::Path;
use std::process::ExitCode;

/// Native Rust developer path for a bounded single-module lowering subset:
/// scalar logic, selected unsigned packed updates, and experimental static
/// parameter evaluation for packed widths. Unsupported projects fall back.
pub fn run(manifest: &OsStr) -> Option<ExitCode> {
    let manifest = Path::new(manifest);
    let mut output = q3aformal_source_manager::lower_static_parameter_widths_json(manifest)
        .or_else(|| {
            q3aformal_source_manager::lower_bmc_project_model(manifest)
                .map(|model| q3aformal_model::serialize_tir(&model))
        })?;
    output.push('\n');
    #[cfg(windows)]
    let output = output.replace('\n', "\r\n");
    let _ = std::io::stdout().lock().write_all(output.as_bytes());
    Some(ExitCode::SUCCESS)
}
