# Rust app replay checkpoint — 2026-12-05

## Result

- Rust Anything replay: **17/17 saved cases passed**.
- Fallback rate: **5.9% (1/17)**, answered by the frozen C++ reference.
- The seven recorded product CLI cases are **6/7 native Rust**. The sole fallback is `elaborate-project`.
- The other ten cases exercise the Rust-only `--sat-dimacs` development diagnostic. They are not shipped Q3AFORMAL product-interface coverage.
- Build used: `rust/app/target/debug/q3aformal-sourcecheck.exe`.

## Native product paths exercised

Native Rust handles no-argument usage, `--help`, both saved `--lex` invocations, the restricted `--parse-project MANIFEST --json` path, and the restricted `properties MANIFEST --json` path. The PDR-pipeline property-inventory case includes bounded scalar `$past` history and matches the frozen C++ JSON fixture byte-for-byte. The `elaborate-project` case is still forwarded to C++.

A separate direct-property fixture containing labeled `assert`, `assume`, and `cover` items was previously compared against the frozen C++ executable and matched **1/1**. It is a manual parity check and is not counted in the saved 17-case replay.

## Checks for this checkpoint

- `rust/frontend`: **50/50** tests passed.
- `rust/source-manager`: **6/6** tests passed, including exact parse-project and `$past` property-inventory fixture comparisons and unsupported-input fallback guards.
- `rust/app`: **1/1** test passed.
- Clippy with warnings denied and `cargo fmt --check` passed for frontend, source-manager, and app.
- `cargo build --manifest-path rust/app/Cargo.toml` passed.

## Scope limits

`properties --json` returns a property inventory; it does **not** lower RTL/SVA into a transition model or prove properties. The Rust product path remains a partial front door with one C++ fallback. The aggregate 17/17 result is a small bootstrap replay corpus, not broad Q3AFORMAL parity. No speed, memory, binary-size, or proof-soundness improvement is claimed by this checkpoint.
