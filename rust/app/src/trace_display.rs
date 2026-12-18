use std::ffi::OsStr;
use std::io::{self, Write};
use std::process::ExitCode;

pub fn try_run(operation: &OsStr, path: &OsStr, roundtrip: bool) -> Option<ExitCode> {
    let html = match operation.to_str()? {
        "import-vcd" => false,
        "view-vcd" => true,
        _ => return None,
    };
    let mut output = NativeLineEndings(io::BufWriter::new(io::stdout().lock()));
    let written = if roundtrip {
        if html
            || std::env::var_os("Q3A_MEMORY_LIMIT_MIB").is_some()
            || std::env::var_os("Q3A_MEMORY_RESERVE_MIB").is_some()
        {
            return None;
        }
        let trace = q3aformal_waveform::Q3aRoundtripVcd::load(path).ok()?;
        trace
            .write_json(&mut output)
            .and_then(|()| output.write_all(b"\n"))
    } else {
        let trace = q3aformal_waveform::load_vcd(path).ok()?;
        if html {
            q3aformal_waveform::write_vcd_viewer(&mut output, &trace)
        } else {
            q3aformal_waveform::write_import_json(&mut output, &trace)
                .and_then(|()| output.write_all(b"\n"))
        }
    };
    Some(match written.and_then(|()| output.flush()) {
        Ok(()) => ExitCode::SUCCESS,
        Err(error) => {
            eprintln!("Q3A_TRACE_ERROR {error}");
            ExitCode::from(3)
        }
    })
}

struct NativeLineEndings<T>(T);

impl<T: Write> Write for NativeLineEndings<T> {
    fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
        if !cfg!(windows) {
            return self.0.write(bytes);
        }
        for part in bytes.split_inclusive(|byte| *byte == b'\n') {
            if let Some(line) = part.strip_suffix(b"\n") {
                self.0.write_all(line)?;
                self.0.write_all(b"\r\n")?;
            } else {
                self.0.write_all(part)?;
            }
        }
        Ok(bytes.len())
    }

    fn flush(&mut self) -> io::Result<()> {
        self.0.flush()
    }
}
