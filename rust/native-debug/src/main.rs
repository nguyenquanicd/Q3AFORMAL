use std::ffi::OsString;
use std::path::Path;
use std::process::ExitCode;

fn main() -> ExitCode {
    let args: Vec<OsString> = std::env::args_os().skip(1).collect();
    let result = match args.as_slice() {
        [] => q3aformal_native_debug::launch(None),
        [help] if help == "--help" => {
            println!("Usage: q3aformal-native-debug [<trace-file>|<bundle-directory>]");
            return ExitCode::SUCCESS;
        }
        #[cfg(windows)]
        [option] if option == "--smoke" => q3aformal_native_debug::smoke(None),
        #[cfg(windows)]
        [option, path] if option == "--smoke" => {
            q3aformal_native_debug::smoke(Some(Path::new(path)))
        }
        [path] => q3aformal_native_debug::launch(Some(Path::new(path))),
        _ => {
            eprintln!("Usage: q3aformal-native-debug [<trace-file>|<bundle-directory>]");
            return ExitCode::from(2);
        }
    };
    match result {
        Ok(()) => ExitCode::SUCCESS,
        Err(message) => {
            eprintln!("{message}");
            ExitCode::FAILURE
        }
    }
}
