const NO_ARGUMENT_USAGE: &str = "usage: q3aformal-sourcecheck <project.q3a> | gui | gui <bundle-directory> | debug <bundle-directory> [--obligation base|step] [--reset SIGNAL high|low] [--group LABEL SIGNAL] ... | --lex <source.sv> | --parse <source.sv> | --preprocess-project <project.q3a> | --parse-project <project.q3a> | --elaborate-project <project.q3a> | --lower-project <project.q3a> | properties <project.q3a> [--parameter NAME VALUE ...] | --transition-cnf <project.q3a> --frames <transition-count> | --prove-inductive <project.q3a> --property <scalar-assertion> [--k <positive-depth>] --output-prefix <path-prefix> [--bundle-dir <directory>] [--cache-dir <directory>] [--trace-all] [--trace-signal <name> ...] | prove-batch <project.q3a> --plan <file> --output-dir <directory> [--cancel-file <path>] | --verify-bundle <directory-or-interruption-record> [--require-source-model] | --bmc <project.q3a> --property <property-name> --frames <transition-count> [--vcd <output.vcd>] [--bundle-dir <directory>] [--trace-all] [--trace-signal <name> ...] | --sat-dimacs <input.cnf> [--decision-limit N] [--propagation-limit N] [--assume LIT ...]";

pub fn rendered_usage() -> String {
    #[cfg(windows)]
    {
        format!("{NO_ARGUMENT_USAGE}\r\n")
    }
    #[cfg(not(windows))]
    {
        format!("{NO_ARGUMENT_USAGE}\n")
    }
}
