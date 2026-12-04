# Q3AFORMAL Rust Port Handoff

**Branch:** `codex/rust-port-q3aformal`
**Checkpoint:** standalone Rust DIMACS/CDCL core plus partial SystemVerilog frontend slices
**Product status:** Not a Rust replacement; three of seven recorded CLI cases are native (`--help`, valid `--lex`, missing-file `--lex`), and four still fall back to C++.

## Completed at this checkpoint

- `rust/four-state`: owned packed/four-state value foundation; 10 tests and 14 focused C++ oracle output lines pass.
- `rust/json`: dependency-free bounded integer JSON parser; 5 tests pass.
- `rust/model`: owned T-IR data types, canonical writer, and reader for the replay fields in T-IR 0.3, 0.4, and 0.5; 19 tests pass. Two C++ T-IR 0.5 fixtures round-trip byte-for-byte.
- `rust/frontend`: byte-oriented SystemVerilog lexer; exact differential output matches the C++ lexer across 224 checked-in `.sv` files. The partial preprocessor supports macros, conditional branches, includes, continuations, source locations, timescale validation, and `default_nettype`. The expression grammar handles profile-aware operators, concatenation/replication, selectors, and selected system functions. Module headers preserve parameter/port/source spans. The module-body parser handles localparams, scalar/alias declarations, continuous assignments, instances, `always_ff`/`always_comb`, selected edge/reset controls, `if/else`, `case` variants, procedural assignments, `for` syntax, block-local scalar/scoped-alias declarations, and scalar/enum/packed struct/profile-gated union typedef syntax. It has 48 tests, including the checked-in sequential counter and typedef fixtures; tests, Clippy with warnings denied, and formatting pass. Generate constructs, declaration initializers/unpacked arrays, inline aggregate forms, full type resolution, full SVA grammar, semantic elaboration, CLI integration, and full C++ frontend equivalence remain open; no Rust-Anything gate has passed.
- Rust implements exact `--help` and `--lex FILE` command forms; help matches the C++ Windows output byte-for-byte including CRLF, and lex matches baseline stdout, stderr, and exit codes for its recorded cases.
- Formatting, Clippy with warnings denied, and offline tests pass for JSON, model, four-state, and CLI crates.
- Rust Anything CLI replay passes 7/7 cases. Three (`--help`, valid `--lex`, and missing-file `--lex`) are native Rust; four still use C++ (57.1% fallback), so this is not broad product parity evidence.
- `rust/sat` parses and normalizes the existing DIMACS CNF profile into flat literal storage. Its standalone CDCL core has compact watched-literal links, 1-UIP learning, assumptions, decision/propagation limits, and optional geometric restarts. Watch positions use byte storage with a sparse overflow map. All 16 unit tests and Clippy with warnings denied pass, including exhaustive 2-variable and 4,096 deterministic 3-variable truth-table comparisons, a 300-literal clause, and five fixed CNF scenarios matching C++ status and core counters. The Rust solver is not wired into the product CLI and cannot emit DRAT proofs; incremental learning, C++ memory callbacks, compression, and scratch-file spilling remain open.

## Limits to preserve

- The T-IR reader is intentionally the C++ replay-reader field subset, not a full T-IR schema reader or bundle verifier.
- Rust rejects malformed raw UTF-8 JSON strings; the current C++ parser copies raw string bytes without validating UTF-8. Resolve or explicitly exclude this compatibility difference before integrating the Rust reader into product bundle verification.
- The preprocessor is not integrated with the Rust CLI and has not yet been differentially checked against the complete C++ preprocessor suite. No syntax parser/AST, elaboration, RTL/SVA lowering, bit-blasting, BMC, induction, PDR, independent DRAT checking, bundle verification, trace replay, GUI, packaging, or platform cutover has been ported. The current CDCL core is not an approved product proof engine until DRAT generation/checking and resource behavior are ported and gated.
- No speed, memory, or binary-size improvement has been measured.

## Next work

Continue Wave 3 by resolving typedef scopes, parsing inline aggregate forms and generate syntax, and completing statement/property constructs while differentially checking accepted and rejected inputs against the C++ frontend. Integrate the Rust frontend stages into the Rust CLI only after semantic and diagnostic behavior is covered. Preserve profile gating and macro/include source provenance. Keep the C++ frontend as oracle and expand app replay with corpus-driven cases. For SAT, port proof recording and the independent checker as separate units, then incremental learning and memory policies; do not expose the current solver as a product proof command until those gates and larger reference workloads pass.

Read [MAP.md](MAP.md), [PORT_PLAN.md](PORT_PLAN.md), [DECISIONS.md](DECISIONS.md), [GLOSSARY.md](GLOSSARY.md), and [T-IR model research](research/tir-model.md) before continuing.
