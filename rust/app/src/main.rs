mod cli;
mod elaborate_project;
mod help;
mod lexer;
mod lower_project;
mod no_args;
mod original;
mod project_parse;
mod properties;
mod sat_dimacs;
mod units;

use std::ffi::OsString;
use std::process::ExitCode;

fn main() -> ExitCode {
    original::report_fallbacks();
    let argv: Vec<OsString> = std::env::args_os().collect();
    let rust_enabled = std::env::var_os("RUST_ANYTHING_MODE").is_none_or(|mode| mode != "old");
    if rust_enabled && argv.len() == 1 {
        eprint!("{}", no_args::rendered_usage());
        return ExitCode::from(2);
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
        && argv[1] == "--lower-project"
        && let Some(code) = lower_project::run(&argv[2])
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
        && argv.len() == 4
        && argv[1] == "properties"
        && argv[3] == "--json"
        && let Some(code) = properties::run(&argv[2])
    {
        return code;
    }
    if rust_enabled && argv.len() == 2 && argv[1] == "--help" {
        print!("{}", help::rendered_product_help());
        return ExitCode::SUCCESS;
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
    if rust_enabled && let Ok(matches) = cli::command().try_get_matches_from(&argv) {
        let (command, sub) = matches.subcommand().unwrap_or((cli::ROOT, &matches));
        if let Some(code) = units::dispatch(command, sub) {
            return code;
        }
    }
    original::run(&argv[1..])
}
