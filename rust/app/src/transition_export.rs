use std::ffi::OsStr;
use std::io::{self, Write};
use std::path::Path;
use std::process::ExitCode;

pub(super) fn try_run(path: &OsStr, count: &OsStr) -> Option<ExitCode> {
    if std::env::var_os("Q3A_MEMORY_LIMIT_MIB").is_some()
        || std::env::var_os("Q3A_MEMORY_RESERVE_MIB").is_some()
    {
        return None;
    }
    let count = count.to_str()?;
    if !count.bytes().all(|byte| byte.is_ascii_digit()) {
        return None;
    }
    let count = count.parse().ok()?;
    let model = q3aformal_source_manager::lower_bounded_project_model(Path::new(path))?;
    let output = q3aformal_transition::export_transition_cnf(&model, count).ok()?;
    let output = if cfg!(windows) {
        output.replace('\n', "\r\n")
    } else {
        output
    };
    Some(match io::stdout().lock().write_all(output.as_bytes()) {
        Ok(()) => ExitCode::SUCCESS,
        Err(_) => ExitCode::FAILURE,
    })
}
