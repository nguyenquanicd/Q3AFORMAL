//! Product help text transcribed from `write_product_help` in the C++ source manager.
//! Keep this output synchronized with the C++ oracle until the Rust CLI owns all commands.

pub const PRODUCT_HELP: &str = r#"Q3AFormal: block-level RTL formal verification
Usage: q3aformal-sourcecheck COMMAND [options]

  --help
  --version
  --preprocess-project PROJECT
  properties PROJECT [--parameter NAME VALUE ...] [--json]
  --parse-project PROJECT [--json]
  --elaborate-project PROJECT [--json]
  bmc-sweep PROJECT --property NAME --frames N [--model cone] [--bundle-dir DIR] [--timeout-ms N] [--memory-mib N]
  prove PROJECT [--parameter NAME VALUE ...] [--timeout-ms N]
        [--cancel-file PATH] [--run-record PATH]
        [--engine bmc|induction|pdr|auto --property NAME] ENGINE_OPTIONS
  prove-batch PROJECT --plan FILE --output-dir DIR [--cancel-file PATH] [--checkpoint|--resume] [--workers N]
  prove-composition PROJECT --plan FILE --output-dir DIR [--timeout-ms N] [--memory-mib N] [--cancel-file PATH]
  verify-composition PROJECT --plan FILE --evidence-dir DIR [--timeout-ms N] [--memory-mib N] [--cancel-file PATH]
  check-equivalence REFERENCE IMPLEMENTATION --plan FILE --output-dir DIR [--max-depth N]
                    [--timeout-ms N] [--memory-mib N] [--cancel-file PATH]
  verify-equivalence REFERENCE IMPLEMENTATION --plan FILE --evidence-dir DIR
                     [--timeout-ms N] [--memory-mib N] [--cancel-file PATH]
  verify-pdr PROJECT [--parameter NAME VALUE ...] --property NAME
             --evidence-dir DIR [--check-activation]
  --verify-bundle DIR_OR_INTERRUPTION_RECORD [--require-source-model]
  gui BUNDLE [--obligation base|step] [--reset SIGNAL high|low]
      [--group LABEL SIGNAL] ...
  debug BUNDLE [--obligation base|step] [--reset SIGNAL high|low]
        [--group LABEL SIGNAL] ...
  trace import-vcd FILE [--q3a-roundtrip]
  trace view-vcd FILE
  trace window FILE --first N --last N [--signal NAME ...]

Engine options
  bmc        --frames N [--vcd FILE] [--html FILE] [--bundle-dir DIR]
  induction  --k N --output-prefix PREFIX [--bundle-dir DIR] [--cache-dir DIR]
  pdr        --evidence-dir DIR [--max-depth N] [--max-queries N] [--bundle-dir DIR]
             [--feasibility-frames N] [--check-activation]
  auto       --frames selects BMC; --k or --output-prefix selects induction;
             other proof requests use PDR. Use the selected engine's evidence options.

Version 2 project manifests can supply engine, property and depth defaults.
Version 2 batch plans accept optional max_queries N and feasibility_frames N on PDR jobs.
BMC and induction accept --trace-all and repeatable --trace-signal NAME
with waveform or bundle output. PDR trace selection requires --bundle-dir. PDR defaults to 10,000 search SAT queries.
The prove and prove-batch commands write JSON to standard output.
Their exit codes are 0 conclusive, 1 incomplete, 2 invalid input or setup,
and 3 engine or evidence error. See the User Guide for legacy commands.
"#;

/// Reproduces C++ text-mode newline translation on Windows while keeping LF on Unix.
pub fn rendered_product_help() -> String {
    #[cfg(windows)]
    {
        PRODUCT_HELP.replace('\n', "\r\n")
    }
    #[cfg(not(windows))]
    {
        PRODUCT_HELP.to_owned()
    }
}

#[cfg(test)]
mod tests {
    use super::{PRODUCT_HELP, rendered_product_help};

    #[test]
    fn product_help_lists_the_shipped_command_groups() {
        assert!(PRODUCT_HELP.starts_with("Q3AFormal: block-level RTL formal verification\n"));
        for command in [
            "  --preprocess-project PROJECT\n",
            "  properties PROJECT",
            "  prove PROJECT",
            "  verify-pdr PROJECT",
            "  --verify-bundle DIR_OR_INTERRUPTION_RECORD",
            "  trace import-vcd FILE",
            "Engine options\n",
        ] {
            assert!(
                PRODUCT_HELP.contains(command),
                "missing help entry: {command}"
            );
        }
        assert!(PRODUCT_HELP.ends_with("\n"));
        #[cfg(windows)]
        assert!(rendered_product_help().contains("\r\n"));
        #[cfg(not(windows))]
        assert!(!rendered_product_help().contains("\r\n"));
    }
}
