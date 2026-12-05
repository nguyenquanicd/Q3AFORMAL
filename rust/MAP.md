# Q3AFORMAL Rust Port Map

**Goal:** Convert the complete shipped Q3AFORMAL application to Rust on the new GitHub branch.  
**Branch:** `codex/rust-port-q3aformal`  
**State:** Rust implements exact `--help` and `--lex FILE` command forms; four of seven recorded app cases still fall back to C++. Lexer output matches the C++ reference on 224 checked-in SystemVerilog files. The SAT crate includes a standalone CDCL solver with streamed DRAT output, an independent DRAT checker, schema-2 artifact framing/identity validation, and a dependency-free SHA-256 utility, but no Rust formal result is exposed by the product CLI.
**Current wave:** Wave 3 — frontend and elaboration, with isolated SAT/proof-core ports progressing independently.
**Current session claim (2026-12-05):** Wave 3 frontend slices in `rust/frontend`: preprocessing, an RTL expression grammar, module headers, structural module items, and selected procedural processes/statements. The crate has 48 tests. It parses `always_ff`, `always_comb`, selected event controls, `if/else`, `case/casez/casex`, assignments, procedural `for` syntax, block-local scalar/scoped-alias declarations, and scalar/enum/packed aggregate typedef syntax. A separate Wave 6 claim ports the direct RUP/RAT checker and schema-2 proof-artifact wrapper into `rust/sat`; these library slices are not product commands. Generate constructs, declaration initializers/unpacked arrays, inline aggregate types, full type resolution, full SVA, semantic elaboration, and product proof integration remain open.
**Latest completed units:** native product `--help` and `--lex FILE` command forms (current app replay 7/7; 4/7 cases still fall back), `q3aformal-frontend` lexer (5 Rust tests and exact differential output across 224 SystemVerilog files), `PackedValue` and `four_state::Word`, plus `q3aformal-json` and `q3aformal-model` data types, T-IR writer, and replay reader (5 JSON tests and 19 model tests pass). Two representative T-IR outputs parse and serialize back byte-for-byte. `q3aformal-sat` parses and normalizes DIMACS into flat storage and has watched-literal propagation, 1-UIP learning, assumptions, decision/propagation limits, optional restarts, and a streamed standalone DRAT API. Its 22 solver tests pass, including 256 exhaustive two-variable formulas, 4,096 generated three-variable formulas checked against truth tables, a 300-literal clause, C++ counter matches on five CNF scenarios, and independent checker validation of every UNSAT two-variable formula. The direct DRAT checker, schema-2 artifact wrapper, and SHA-256 utility bring the crate to 40 tests; 4,608 two-variable RUP/RAT pairs match an independent full-scan oracle. Artifact writing and verification accept `Read`/`Write` streams; verification reuses a single bounded line buffer, while the existing byte-slice API remains compatible. Hash-bound helpers derive model/query digests from exact inputs and verify streamed artifacts against model/CNF bytes. Product CLI/PDR integration, canonical query generation, incremental solving, adaptive memory/spill policy, and large-query runtime/memory measurements remain open. Parser/AST, elaboration, lowering, and product proof workflows remain unported.
**Latest verified reference:** clean C++ source commit `623b4769b870d5d82ab74eb618432b6236d8d107`; see `PORT_PLAN.md`.

## Progress

| Wave | State | Notes |
|---|---|---|
| 0 — Baseline and contract | Complete | Fresh sourcecheck build, five deterministic CLI cases replayed 5/5, one PDR safety proof independently checked with three DRAT obligations |
| 1 — Rust CLI front door | In progress | Seven recorded cases match 7/7. Exact `--help` and `--lex FILE` forms are native Rust; four cases still fall back (57.1% fallback). |
| 2 — Model types and four-state values | In progress | `rust/four-state` ports `PackedValue` and `Word`; 10 Rust tests pass and 14 C++ oracle output lines match. `rust/json` ports the bounded integer-only JSON profile (depth 128, duplicate-key rejection, Unicode escapes); 5 tests pass. `rust/model` ports T-IR 0.3–0.5 replay fields and the writer; 19 tests pass, including two exact C++ golden round-trips. These crates are not connected to the product CLI/bundle verifier; development-profile and historical bundle corpus coverage remain open. |
| 3 — Frontend and elaboration | Partial: expression grammar, module headers, selected structural and procedural syntax | Byte-oriented lexer matches 224 checked-in SystemVerilog files. Rust preprocessing covers object/function macros and defaults, nested arguments, token paste/stringification, source and macro-body conditionals, location macros, resolved includes, LF/CRLF continuations, timescale validation, and persistent `default_nettype`. The module-body parser handles localparams, scalar/alias declarations, continuous assignments, instances, `always_ff`/`always_comb`, selected edge/reset controls, `if/else`, `case` variants, assignments, procedural `for` loops, block-local scalar/scoped-alias declarations, and scalar/enum/packed struct/profile-gated union typedefs. The frontend has 48 passing tests and clean Clippy. Generate constructs, declaration initializers/unpacked arrays, inline aggregate forms, full type resolution, full SVA/property grammar, semantic elaboration, full C++ differential coverage, and CLI integration remain open. |
| 4 — RTL/SVA lowering | Open | Transition semantics, reset/history, memory, event masks, model identity |
| 5 — SAT and proof engines | Initial core | DIMACS parser/normalizer and standalone watched-literal CDCL core (22 solver tests), with streamed DRAT recording and separate RUP/RAT checker. Incremental solving, adaptive memory/spill compatibility, C++ proof-corpus differential, CLI integration, bit-blasting, BMC, k-induction, and PDR remain open. |
| 6 — Proof/evidence and source management | Partial: DRAT checker, schema-2 artifact and identity helpers, SHA-256 | Direct RUP/RAT checking, schema-2 metadata/framing, streamed proof writing and verification, and exact T-IR/CNF input hashing are in `rust/sat` (40 crate tests; 4,608 two-variable RUP/RAT pairs). Artifact verification uses a reusable buffer bounded by the configured maximum line length. The library helpers are not connected to canonical model/query generation or product commands; C++ artifact corpus differential, replay, bundles, VCD, cache, process memory polling, and workers remain open. |
| 7 — GUI and delivery tooling | Open | Native Windows GUI, offline HTML debug, build/install/package tooling, benchmark harness |
| 8 — Cutover | Open | Requires every preceding gate and supported-platform acceptance |

## Invariants

- The original C++ implementation remains the reference until the Rust replacement passes its gates.
- Preserve existing supported RTL/SVA semantics and rejection behavior; do not add features during the translation waves.
- Do not modify user RTL or weaken test/proof outcomes to make a port pass.
- Keep the proof checker algorithmically independent from the prover.
- Preserve evidence revalidation, resource ceilings, cancellation, and platform behavior.
- Run the same performance workloads on the same host before accepting an optimization. The current CAN FD target of 42 transitions in 95 seconds remains a named gate.

## Background risk research

- [Frontend and SVA semantics](research/frontend-semantics.md)
- [Formal core and proof soundness](research/formal-core.md)
- [Platforms, GUI, and delivery](research/platform-and-gui.md)
- [T-IR model dependencies and type boundaries](research/tir-model.md)

`rust-anything map --write` reports 0 registered unit ports and inventories scripts/specification folders rather than the C++ core. Its obligations scan reports 160 uncovered export candidates and 147 uncovered error-path candidates, but no CLI command/flag candidates; its source detector is incomplete for the C++ product. The manually source-grounded table above is authoritative for C++ scope. Rust Anything remains useful for the seven saved CLI replays: the current Rust front door passes 7/7 with four cases still falling back. The active frontend slices have not passed a Rust-Anything gate; their 48 Rust tests are implementation evidence only.

## Open decisions

Proposed architecture decisions are in `DECISIONS.md`. The owner explicitly requested a complete Rust replacement on this branch. Preserve the existing product scope and compatibility as the working assumptions; report each wave's evidence before moving its dependent units forward. The C++ implementation remains the reference until cutover.
