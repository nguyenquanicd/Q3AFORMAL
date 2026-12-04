# Q3AFORMAL Rust Port Handoff

**Branch:** `codex/rust-port-q3aformal`
**Checkpoint:** JSON/T-IR replay-reader foundation
**Product status:** Not a Rust replacement; every recorded CLI case still falls back to C++.

## Completed at this checkpoint

- `rust/four-state`: owned packed/four-state value foundation; 10 tests and 14 focused C++ oracle output lines pass.
- `rust/json`: dependency-free bounded integer JSON parser; 5 tests pass.
- `rust/model`: owned T-IR data types, canonical writer, and reader for the replay fields in T-IR 0.3, 0.4, and 0.5; 19 tests pass. Two C++ T-IR 0.5 fixtures round-trip byte-for-byte.
- Rust implements the exact `--help` invocation from the product CLI; its output matches the C++ Windows baseline byte-for-byte, including CRLF. Other command forms still use the fallback.
- Formatting, Clippy with warnings denied, and offline tests pass for JSON, model, four-state, and CLI crates.
- Rust Anything CLI replay passes 5/5 bootstrap cases. One case (`--help`) is native Rust; four still use C++ (80% fallback rate), so this is not broad product parity evidence.

## Limits to preserve

- The T-IR reader is intentionally the C++ replay-reader field subset, not a full T-IR schema reader or bundle verifier.
- Rust rejects malformed raw UTF-8 JSON strings; the current C++ parser copies raw string bytes without validating UTF-8. Resolve or explicitly exclude this compatibility difference before integrating the Rust reader into product bundle verification.
- No RTL/SVA parsing, elaboration, lowering, SAT/CDCL, BMC, induction, PDR, independent DRAT checking, bundle verification, trace replay, GUI, packaging, or platform cutover has been ported.
- No speed, memory, or binary-size improvement has been measured.

## Next work

Continue Wave 2 by adding a differential corpus for the JSON/T-IR reader and integrating it into a Rust bundle-validation unit without changing proof acceptance rules. Keep the C++ validator as the oracle; exercise valid and malformed manifests/bundles, historical T-IR schemas, witness and proof artifacts, and exact diagnostics. Do not claim product bundle verification until the independent proof and witness checks are also ported and tested.

Read [MAP.md](MAP.md), [PORT_PLAN.md](PORT_PLAN.md), [DECISIONS.md](DECISIONS.md), [GLOSSARY.md](GLOSSARY.md), and [T-IR model research](research/tir-model.md) before continuing.
