# App replay

Build: `rust/app/target/debug/q3aformal-sourcecheck.exe`

Saved Rust Anything replay: **17/17 passed**.

Fallback rate: 17.6% (3/17 saved cases answered by the C++ reference).

The saved set contains seven product CLI cases and ten Rust-only `--sat-dimacs` diagnostic cases. On the seven product cases, four execute natively (`--help`, both saved `--lex` cases, and restricted `--parse-project --json`); three use the reference (`no-args`, `elaborate-project`, and `$past`-based `properties`). The ten SAT diagnostic cases are not shipped product-interface coverage.

Additional direct-property parity: a one-source/one-module fixture with labeled `assert`, `assume`, and `cover` properties returned the same JSON and exit code from Rust and the frozen C++ reference (1/1). This manual comparison is not included in the 17 saved replay cases. A negedge property was checked against the reference; because C++ currently rejects it, the Rust path falls back instead of reporting native success. Vector-valued property expressions also remain on fallback until semantic type resolution is implemented.

Validation for this checkpoint: frontend 50/50 tests; source-manager 5/5; app 1/1; source-manager/app Clippy with warnings denied; formatting checks passed. The parse-project command still processes one source at a time. No RTL/SVA proof is produced by the new property-list path.
