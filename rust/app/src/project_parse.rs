use std::ffi::OsStr;
use std::io::Write;
use std::path::Path;
use std::process::ExitCode;

/// Native Rust path for the supported `--parse-project ... --json` subset.
/// `None` asks the front door to use the reference executable.
pub fn run(manifest: &OsStr) -> Option<ExitCode> {
    let output = q3aformal_source_manager::inspect_project_json(Path::new(manifest))?;
    let output = host_text(output);
    let _ = std::io::stdout().lock().write_all(output.as_bytes());
    Some(ExitCode::SUCCESS)
}

/// Native Rust path for the supported human-readable `--parse-project` subset.
pub fn run_text(manifest: &OsStr) -> Option<ExitCode> {
    let output = q3aformal_source_manager::inspect_project_report(Path::new(manifest))?;
    let output = host_text(output);
    let _ = std::io::stdout().lock().write_all(output.as_bytes());
    Some(ExitCode::SUCCESS)
}

/// Native lexical diagnostics and complete module-only standalone reports.
pub fn run_source(source: &OsStr) -> Option<ExitCode> {
    let path = Path::new(source);
    let name = path.file_name()?.to_str()?;
    match std::fs::metadata(path) {
        Ok(metadata) if metadata.is_file() && metadata.len() <= 16 * 1024 * 1024 => {}
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => {
            return Some(source_error(
                "Q3A_PARSE_ERROR cannot open input source\n".to_owned(),
            ));
        }
        _ => return None,
    }
    let bytes = std::fs::read(path).ok()?;
    let tokens = match q3aformal_frontend::tokenize(&bytes, name) {
        Ok(tokens) => tokens,
        Err(error) => return Some(source_error(format!("Q3A_LEX_ERROR {error}\n"))),
    };
    let output = host_text(q3aformal_source_manager::inspect_source_report(
        name, &tokens,
    )?);
    let _ = std::io::stdout().lock().write_all(output.as_bytes());
    Some(ExitCode::SUCCESS)
}

fn source_error(message: String) -> ExitCode {
    let _ = std::io::stderr()
        .lock()
        .write_all(host_text(message).as_bytes());
    ExitCode::from(1)
}

fn host_text(message: String) -> String {
    if cfg!(windows) {
        message.replace('\n', "\r\n")
    } else {
        message
    }
}
