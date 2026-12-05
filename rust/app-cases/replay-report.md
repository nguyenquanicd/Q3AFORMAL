# App replay

Build: `rust/app/target/debug/q3aformal-sourcecheck.exe`

Saved Rust Anything replay: **17/17 passed**.

Fallback rate: 11.8% (2/17 saved cases answered by the C++ reference).

The saved set contains seven product CLI cases and ten Rust-only `--sat-dimacs` diagnostic cases. Five product cases execute natively (no-argument usage, `--help`, both saved `--lex` cases, and restricted `--parse-project --json`); `properties` on the `$past` fixture and `elaborate-project` use the reference. The ten SAT diagnostic cases are not shipped product-interface coverage.

Additional direct-property parity: a one-source/one-module fixture with labeled `assert`, `assume`, and `cover` properties returned the same JSON and exit code from Rust and the frozen C++ reference (1/1). This manual comparison is not included in the 17 saved replay cases. The native no-argument usage case matches C++ stderr and exit code 2. No RTL/SVA proof is produced by the direct-property inventory path.
