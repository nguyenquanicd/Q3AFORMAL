use q3aformal_frontend::{format_cli_tokens, tokenize};
use std::ffi::OsStr;
use std::io::Write;
use std::path::Path;
use std::process::ExitCode;

pub fn run(source_path: &OsStr) -> ExitCode {
    let path = Path::new(source_path);
    let source = match std::fs::read(path) {
        Ok(source) => source,
        Err(_) => {
            write_error("Q3A_LEX_ERROR cannot open input source\n");
            return ExitCode::from(1);
        }
    };
    let display_name = path
        .file_name()
        .map(|name| name.to_string_lossy().into_owned())
        .unwrap_or_default();
    match tokenize(&source, &display_name) {
        Ok(tokens) => {
            let output = format_cli_tokens(&tokens);
            let _ = std::io::stdout().lock().write_all(&output);
            ExitCode::SUCCESS
        }
        Err(error) => {
            write_error(&format!("Q3A_LEX_ERROR {error}\n"));
            ExitCode::from(1)
        }
    }
}

fn write_error(message: &str) {
    #[cfg(windows)]
    let output = message.replace('\n', "\r\n");
    #[cfg(not(windows))]
    let output = message.to_owned();
    let _ = std::io::stderr().lock().write_all(output.as_bytes());
}
