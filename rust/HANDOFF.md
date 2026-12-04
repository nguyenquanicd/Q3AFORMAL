# Q3AFORMAL Rust Port Handoff

**Branch:** `codex/rust-port-q3aformal`
**Checkpoint:** standalone Rust DIMACS reader foundation
**Product status:** Not a Rust replacement; three of seven recorded CLI cases are native (`--help`, valid `--lex`, missing-file `--lex`), and four still fall back to C++.

## Completed at this checkpoint

- `rust/four-state`: owned packed/four-state value foundation; 10 tests and 14 focused C++ oracle output lines pass.
- `rust/json`: dependency-free bounded integer JSON parser; 5 tests pass.
- `rust/model`: owned T-IR data types, canonical writer, and reader for the replay fields in T-IR 0.3, 0.4, and 0.5; 19 tests pass. Two C++ T-IR 0.5 fixtures round-trip byte-for-byte.
- `rust/frontend`: byte-oriented SystemVerilog lexer; 5 lexer tests pass, and exact differential output matches the C++ lexer across 224 checked-in `.sv` files.
- Rust implements exact `--help` and `--lex FILE` command forms; help matches the C++ Windows output byte-for-byte including CRLF, and lex matches baseline stdout, stderr, and exit codes for its recorded cases.
- Formatting, Clippy with warnings denied, and offline tests pass for JSON, model, four-state, and CLI crates.
- Rust Anything CLI replay passes 7/7 cases. Three (`--help`, valid `--lex`, and missing-file `--lex`) are native Rust; four still use C++ (57.1% fallback), so this is not broad product parity evidence.
- `rust/sat` parses and normalizes the existing DIMACS CNF profile, using a flat literal arena and no per-line token vector. It matches clause ordering, duplicate removal, tautology elimination, and single-empty-clause behavior from the C++ solver. Its 9 unit tests and Clippy with warnings denied pass. It is not wired into the CLI and does not contain the CDCL solver, assumptions, resource limits, incremental learning, or DRAT generation.

## Limits to preserve

- The T-IR reader is intentionally the C++ replay-reader field subset, not a full T-IR schema reader or bundle verifier.
- Rust rejects malformed raw UTF-8 JSON strings; the current C++ parser copies raw string bytes without validating UTF-8. Resolve or explicitly exclude this compatibility difference before integrating the Rust reader into product bundle verification.
- No preprocessing, syntax parser/AST, elaboration, RTL/SVA lowering, SAT/CDCL, BMC, induction, PDR, independent DRAT checking, bundle verification, trace replay, GUI, packaging, or platform cutover has been ported. The DIMACS parser is only an input decoder, not a proof capability.
- No speed, memory, or binary-size improvement has been measured.

## Next work

Continue Wave 3 with preprocessing and syntax parsing, preserving semantic-profile accept/reject behavior and macro/include source provenance. Keep the C++ frontend as the oracle and expand app replay with corpus-driven cases. The SAT foundation must later grow into a native solver that preserves limits, assumptions, incremental learning, models, and proof-record behavior; do not expose the DIMACS parser as a user-facing SAT command until that solver is gated.

Read [MAP.md](MAP.md), [PORT_PLAN.md](PORT_PLAN.md), [DECISIONS.md](DECISIONS.md), [GLOSSARY.md](GLOSSARY.md), and [T-IR model research](research/tir-model.md) before continuing.
