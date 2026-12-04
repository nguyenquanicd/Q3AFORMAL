# Q3AFORMAL Rust Port Handoff

**Branch:** `codex/rust-port-q3aformal`
**Checkpoint:** JSON/T-IR replay-reader foundation
**Product status:** Not a Rust replacement; every recorded CLI case still falls back to C++.

## Completed at this checkpoint

- `rust/four-state`: owned packed/four-state value foundation; 10 tests and 14 focused C++ oracle output lines pass.
- `rust/json`: dependency-free bounded integer JSON parser; 5 tests pass.
- `rust/model`: owned T-IR data types, canonical writer, and reader for the replay fields in T-IR 0.3, 0.4, and 0.5; 19 tests pass. Two C++ T-IR 0.5 fixtures round-trip byte-for-byte.
- `rust/frontend`: byte-oriented SystemVerilog lexer; 5 lexer tests pass, and exact differential output matches the C++ lexer across 224 checked-in `.sv` files.
- Rust implements exact `--help` and `--lex FILE` command forms; help matches the C++ Windows output byte-for-byte including CRLF, and lex matches baseline stdout, stderr, and exit codes for its recorded cases.
- Formatting, Clippy with warnings denied, and offline tests pass for JSON, model, four-state, and CLI crates.
- Rust Anything CLI replay passes 7/7 cases. Three (`--help`, valid `--lex`, and missing-file `--lex`) are native Rust; four still use C++ (57.1% fallback), so this is not broad product parity evidence.

## Limits to preserve

- The T-IR reader is intentionally the C++ replay-reader field subset, not a full T-IR schema reader or bundle verifier.
- Rust rejects malformed raw UTF-8 JSON strings; the current C++ parser copies raw string bytes without validating UTF-8. Resolve or explicitly exclude this compatibility difference before integrating the Rust reader into product bundle verification.
- No preprocessing, syntax parser/AST, elaboration, RTL/SVA lowering, SAT/CDCL, BMC, induction, PDR, independent DRAT checking, bundle verification, trace replay, GUI, packaging, or platform cutover has been ported.
- No speed, memory, or binary-size improvement has been measured.

## Next work

Continue Wave 3 with preprocessing and syntax parsing, preserving semantic-profile accept/reject behavior and macro/include source provenance. Keep the C++ frontend as the oracle and expand app replay with corpus-driven cases. In parallel, the JSON/T-IR reader still needs bundle-corpus differential coverage and integration into bundle validation; do not claim product bundle verification until independent proof and witness checks are also ported and tested.

Read [MAP.md](MAP.md), [PORT_PLAN.md](PORT_PLAN.md), [DECISIONS.md](DECISIONS.md), [GLOSSARY.md](GLOSSARY.md), and [T-IR model research](research/tir-model.md) before continuing.
