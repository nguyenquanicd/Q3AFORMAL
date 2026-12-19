mod bundle_create;
mod bundle_verify;
mod cli;
mod debug_page;
#[cfg(windows)]
mod debug_session_context;
mod elaborate_project;
mod four_state_dev;
mod help;
mod lexer;
mod lower_project;
mod memory_budget;
mod no_args;
mod original;
mod preprocess_project;
mod project_parse;
mod properties;
mod prove_bmc;
mod prove_induction;
mod prove_pdr;
mod rust_bmc_tir;
mod rust_pdr_candidate;
mod sat_dimacs;
mod trace_display;
mod trace_window;
mod transition_export;
mod units;
mod verify_pdr;
mod version;

use std::ffi::OsString;
use std::io::Write;
use std::process::ExitCode;

const PRODUCT_VERSION: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/product-version.json"));

fn main() -> ExitCode {
    original::report_fallbacks();
    let argv: Vec<OsString> = std::env::args_os().collect();
    let rust_enabled = std::env::var_os("RUST_ANYTHING_MODE").is_none_or(|mode| mode != "old");
    if rust_enabled && argv.len() == 1 {
        eprint!("{}", no_args::rendered_usage());
        return ExitCode::from(2);
    }
    #[cfg(windows)]
    if rust_enabled && argv.len() == 2 && argv[1] == "gui" {
        return match q3aformal_native_debug::launch_empty_product(
            debug_session_context::resolve,
            original::open_gui_bundle,
        ) {
            Ok(()) => ExitCode::SUCCESS,
            Err(message) => {
                eprintln!("Q3A_NATIVE_DEBUG_EMPTY {message}");
                ExitCode::from(1)
            }
        };
    }
    #[cfg(windows)]
    if rust_enabled
        && let [_, command, directory] = argv.as_slice()
        && command == "gui"
        && let Ok(Some(witness)) = q3aformal_native_debug::PreparedWitness::open(
            std::path::Path::new(directory),
            debug_session_context::resolve,
        )
    {
        return match witness.launch() {
            Ok(()) => ExitCode::SUCCESS,
            Err(message) => {
                eprintln!("Q3A_NATIVE_DEBUG {message}");
                ExitCode::from(1)
            }
        };
    }
    #[cfg(windows)]
    if rust_enabled
        && argv
            .get(1)
            .is_some_and(|argument| argument == "dev-gui-rust")
    {
        use std::path::Path;
        let result = match &argv[2..] {
            [] => {
                q3aformal_native_debug::launch_with_sessions(None, debug_session_context::resolve)
            }
            [flag] if flag == "--smoke" => q3aformal_native_debug::smoke(None),
            [flag, path] if flag == "--smoke" => {
                q3aformal_native_debug::smoke(Some(Path::new(path)))
            }
            [flag, bundle, session] if flag == "--smoke-empty-session" => {
                q3aformal_native_debug::smoke_empty_product(
                    debug_session_context::resolve,
                    original::open_gui_bundle,
                    Path::new(bundle),
                    Path::new(session),
                )
            }
            [flag, bundle, session] if flag == "--smoke-session" => {
                q3aformal_native_debug::smoke_with_sessions(
                    Path::new(bundle),
                    debug_session_context::resolve,
                    Path::new(session),
                )
            }
            [path] => q3aformal_native_debug::launch_with_sessions(
                Some(Path::new(path)),
                debug_session_context::resolve,
            ),
            _ => {
                eprintln!(
                    "Usage: dev-gui-rust [file-or-bundle] | dev-gui-rust --smoke [file-or-bundle] | dev-gui-rust --smoke-session <bundle> <session-file> | dev-gui-rust --smoke-empty-session <bundle> <session-file>"
                );
                return ExitCode::from(2);
            }
        };
        return match result {
            Ok(()) => ExitCode::SUCCESS,
            Err(message) => {
                eprintln!("Q3A_GUI_ERROR {message}");
                ExitCode::from(1)
            }
        };
    }
    if rust_enabled
        && argv.get(1).is_some_and(|argument| {
            argument == "dev-lower-four-state" || argument == "dev-eval-four-state"
        })
        && let Some(code) = four_state_dev::try_run(&argv[1..])
    {
        return code;
    }
    if rust_enabled
        && (argv.len() == 4
            || (argv.len() == 5 && argv[2] == "import-vcd" && argv[4] == "--q3a-roundtrip"))
        && argv[1] == "trace"
        && let Some(code) = trace_display::try_run(&argv[2], &argv[3], argv.len() == 5)
    {
        return code;
    }
    if rust_enabled
        && argv.len() >= 8
        && argv[1] == "trace"
        && argv[2] == "window"
        && let Some(code) = trace_window::try_run(&argv[3..])
    {
        return code;
    }
    if rust_enabled
        && argv.len() == 3
        && argv[1] == "--parse"
        && let Some(code) = project_parse::run_source(&argv[2])
    {
        return code;
    }
    if rust_enabled
        && let [_, command, path, flag, count] = argv.as_slice()
        && command == "--transition-cnf"
        && flag == "--frames"
        && let Some(code) = transition_export::try_run(path, count)
    {
        return code;
    }
    if rust_enabled
        && argv.len() == 3
        && argv[1] == "debug"
        && let Some(code) = debug_page::try_run(&argv[2])
    {
        return code;
    }
    if rust_enabled
        && argv.len() == 4
        && argv[1] == "--verify-bundle"
        && argv[3] == "--require-source-model"
        && let Some(code) = bundle_verify::try_run_induction(&argv[2])
    {
        return code;
    }
    if rust_enabled
        && argv.len() == 3
        && argv[1] == "--verify-bundle"
        && let Some(code) = bundle_verify::try_run(&argv[2])
    {
        return code;
    }
    if rust_enabled
        && argv.len() == 4
        && argv[1] == "--elaborate-project"
        && argv[3] == "--json"
        && let Some(code) = elaborate_project::run(&argv[2])
    {
        return code;
    }
    if rust_enabled
        && argv.len() == 3
        && argv[1] == "--elaborate-project"
        && let Some(code) = elaborate_project::run_text(&argv[2])
    {
        return code;
    }
    if rust_enabled
        && argv.len() == 3
        && argv[1] == "--lower-project"
        && let Some(code) = lower_project::run(&argv[2])
    {
        return code;
    }
    if rust_enabled
        && argv
            .get(1)
            .is_some_and(|argument| argument == "--rust-bmc-tir")
    {
        return rust_bmc_tir::run(&argv[2..]);
    }
    if rust_enabled
        && argv
            .get(1)
            .is_some_and(|argument| argument == "--rust-bmc-project")
    {
        return rust_bmc_tir::run_project(&argv[2..]);
    }
    if rust_enabled
        && argv
            .get(1)
            .is_some_and(|argument| argument == "--rust-induction-project")
    {
        return rust_bmc_tir::run_induction_project(&argv[2..]);
    }
    if rust_enabled
        && argv
            .get(1)
            .is_some_and(|argument| argument == "--rust-pdr-candidate-project")
    {
        return rust_pdr_candidate::run_project(&argv[2..]);
    }
    if rust_enabled
        && argv.get(1).is_some_and(|argument| argument == "verify-pdr")
        && let Some(code) = verify_pdr::try_run(&argv[1..])
    {
        return code;
    }
    if rust_enabled
        && argv.get(1).is_some_and(|argument| argument == "prove")
        && let Some(code) = prove_pdr::try_run(&argv[1..])
    {
        return code;
    }
    if rust_enabled
        && argv.get(1).is_some_and(|argument| argument == "prove")
        && let Some(code) = prove_bmc::try_run(&argv[1..])
    {
        return code;
    }
    if rust_enabled
        && argv.get(1).is_some_and(|argument| argument == "prove")
        && let Some(code) = prove_induction::try_run(&argv[1..])
    {
        return code;
    }
    if rust_enabled
        && argv.get(1).is_some_and(|argument| argument == "--bmc")
        && let Some(code) = rust_bmc_tir::try_run_legacy_bmc(&argv[2..])
    {
        return code;
    }
    if rust_enabled
        && argv.len() == 4
        && argv[1] == "--parse-project"
        && argv[3] == "--json"
        && let Some(code) = project_parse::run(&argv[2])
    {
        return code;
    }
    if rust_enabled
        && argv.len() == 3
        && argv[1] == "--parse-project"
        && let Some(code) = project_parse::run_text(&argv[2])
    {
        return code;
    }
    if rust_enabled
        && argv.len() == 3
        && argv[1] == "--preprocess-project"
        && let Some(code) = preprocess_project::run(&argv[2])
    {
        return code;
    }
    if rust_enabled
        && argv.len() == 4
        && argv[1] == "properties"
        && argv[3] == "--json"
        && let Some(code) = properties::run(&argv[2])
    {
        return code;
    }
    if rust_enabled
        && argv.len() == 3
        && argv[1] == "properties"
        && let Some(code) = properties::run_text(&argv[2])
    {
        return code;
    }
    if rust_enabled && argv.len() == 2 && argv[1] == "--help" {
        print!("{}", help::rendered_product_help());
        return ExitCode::SUCCESS;
    }
    if rust_enabled
        && argv.len() == 2
        && argv[1] == "--version"
        && !PRODUCT_VERSION.is_empty()
        && !original::has_reference_override()
    {
        return match std::io::stdout().lock().write_all(PRODUCT_VERSION) {
            Ok(()) => ExitCode::SUCCESS,
            Err(_) => ExitCode::FAILURE,
        };
    }
    if rust_enabled
        && argv.len() == 2
        && argv[1] == "--version"
        && !original::has_reference_override()
        && !original::has_packaged_reference()
    {
        return version::run();
    }
    if rust_enabled && argv.len() == 3 && argv[1] == "--lex" {
        return lexer::run(&argv[2]);
    }
    if rust_enabled
        && argv
            .get(1)
            .is_some_and(|argument| argument == "--sat-dimacs")
    {
        return sat_dimacs::run(&argv[2..]);
    }
    if rust_enabled
        && let [_, manifest] = argv.as_slice()
        && let Some(code) = project_parse::run_inventory(manifest)
    {
        return code;
    }
    if rust_enabled && let Ok(matches) = cli::command().try_get_matches_from(&argv) {
        let (command, sub) = matches.subcommand().unwrap_or((cli::ROOT, &matches));
        if let Some(code) = units::dispatch(command, sub) {
            return code;
        }
    }
    original::run(&argv[1..])
}
