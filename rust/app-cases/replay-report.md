# Q3AFORMAL Rust front-door replay

## Current saved app replay

- Build: `rust/app/target/debug/q3aformal-sourcecheck.exe`.
- Rust Anything replay: **18/18 passed** on 2026-12-05.
- Fallback: **1/18 (5.6%)**, only `elaborate-pdr-pipeline` delegates to the C++ reference.
- Saved product CLI cases: **7/8 native Rust**. Ten additional cases exercise the Rust-only `--sat-dimacs` diagnostic and do not count as shipped product functionality.

## Source-manager comparisons

- Project-local nested filelists match frozen C++ output for source order, `-f`/`-F`, `+incdir+`, `+define+`, active includes, and the `Q3A_INPUT_ID 1` digest.
- Local library lookup matches C++ with a `.sv` candidate preferred over a competing `.v` candidate; output digest `2b5731e07ddc5e9220ee2f31e255663217aae758ff3cefec4e9c471074205f57`.
- External-root nested filelists and library lookup match C++ for `-F`, `+incdir+`, `-y`, custom `+libext+.sv`, active includes, and external virtual paths; output digest `9314e8192a60c4de3d4f8b65945ac9459a0b95e5b0905a2d26224b9afaa9d136`.
- `rust/source-manager`: **16/16 tests passed**. `rust/frontend`: **50/50 tests passed**. `rust/app`: **1/1 test passed**.

## Bundle integrity reader

- `rust/bundle`: **5/5 tests passed**; Clippy with warnings denied and formatting passed.
- The reader checks the sidecar, schema marker, artifact path containment, file type, size, and SHA-256, and rechecks artifact bytes when read.
- This crate is not connected to `rust/app`; no frozen-C++ bundle fixture was used in this checkpoint. It does not check proof, query, trace, or project/model semantics.

## Limits

The Rust source manager retains exact filelist snapshots and resolves library sources only for module dependencies represented by the supported module-body parser. Product RTL elaboration/lowering, BMC, induction, PDR, semantic bundle verification, trace replay, GUI, packaging, and platform parity remain unported. No resource, speed, or package-size improvement is claimed.
