use std::ffi::OsString;
use std::io::{self, Write};
use std::process::ExitCode;

pub fn try_run(arguments: &[OsString]) -> Option<ExitCode> {
    let [path, first_flag, first, last_flag, last, selection @ ..] = arguments else {
        return None;
    };
    if first_flag != "--first" || last_flag != "--last" {
        return None;
    }
    let parse_bound = |argument: &OsString| {
        let text = argument.to_str()?;
        if text.is_empty() || !text.bytes().all(|byte| byte.is_ascii_digit()) {
            return None;
        }
        text.parse::<u64>().ok()
    };
    let (first, last) = (parse_bound(first)?, parse_bound(last)?);
    let mut names = Vec::with_capacity(selection.len() / 2);
    for pair in selection.chunks(2) {
        let [flag, name] = pair else {
            return None;
        };
        if flag != "--signal" {
            return None;
        }
        names.push(name.to_str()?);
    }

    let mut output = io::BufWriter::new(io::stdout().lock());
    let ending = if cfg!(windows) { "\r\n" } else { "\n" };
    let result = q3aformal_waveform::open_indexed_trace(path)
        .and_then(|mut trace| trace.write_window_json(&mut output, first, last, &names))
        .and_then(|()| output.write_all(ending.as_bytes()))
        .and_then(|()| output.flush());
    Some(match result {
        Ok(()) => ExitCode::SUCCESS,
        Err(error)
            if matches!(
                error.kind(),
                io::ErrorKind::InvalidData | io::ErrorKind::InvalidInput
            ) =>
        {
            let _ = write!(io::stderr().lock(), "Q3A_TRACE_INPUT_ERROR {error}{ending}");
            ExitCode::from(2)
        }
        Err(error) => {
            let _ = write!(io::stderr().lock(), "Q3A_TRACE_ERROR {error}{ending}");
            ExitCode::from(3)
        }
    })
}
