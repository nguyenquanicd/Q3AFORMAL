# Q3AFORMAL Rust Port Map

**Goal:** Convert the complete shipped Q3AFORMAL application to Rust on the new GitHub branch.  
**Branch:** `codex/rust-port-q3aformal`  
**State:** The Rust front door natively handles product `--help` and `--lex FILE`. `--sat-dimacs` is a Rust-only diagnostic command added to exercise the SAT core; it is not a shipped Q3AFORMAL interface. All 17 replay cases pass, but the honest product-interface baseline is 3/7 native and 4/7 C++ fallback (57.1% fallback); the other 10 cases exercise the diagnostic command. Lexer output matches the C++ reference on 224 checked-in SystemVerilog files. The SAT crate includes an incrementally read DIMACS diagnostic path, standalone CDCL solver, streamed DRAT output, independent DRAT checker, schema-2 artifact framing/identity validation, and dependency-free SHA-256 utility.
**Current wave:** Wave 3 — frontend and elaboration, with isolated SAT/proof-core ports progressing independently.
**Current session claim (2026-12-05):** Wave 3 frontend slices in `rust/frontend`: preprocessing, an RTL expression grammar, module headers, structural module items, and selected procedural processes/statements. The crate has 48 tests. It parses `always_ff`, `always_comb`, selected event controls, `if/else`, `case/casez/casex`, assignments, procedural `for` syntax, block-local scalar/scoped-alias declarations, and scalar/enum/packed aggregate typedef syntax. A separate Wave 6 claim ports the direct RUP/RAT checker and schema-2 proof-artifact wrapper into `rust/sat`; these library slices are not product commands. Generate constructs, declaration initializers/unpacked arrays, inline aggregate types, full type resolution, full SVA, semantic elaboration, and product proof integration remain open.
**Latest completed product paths:** native `--help` and `--lex FILE`; among the seven original CLI cases, three run natively and four still fall back to C++ (`no-args`, `properties`, `parse-project`, `elaborate-project`). The 17/17 aggregate replay also contains ten supplemental Rust-only `--sat-dimacs` diagnostics and must not be read as 13/17 product-command parity. The Rust lexer matches the C++ reference across 224 SystemVerilog files. `q3aformal-frontend` includes preprocessing, expression, module-header, structural and procedural syntax slices. `q3aformal-json` and `q3aformal-model` provide typed JSON/T-IR data, writer, and replay reader with byte-identical representative round trips. `q3aformal-sat` incrementally parses DIMACS from `BufRead` into flat literal storage, solves the internal SAT diagnostic with watched-literal propagation, 1-UIP learning, assumptions and decision/propagation limits, and supports standalone streamed DRAT generation/checking. Its 41 tests include exhaustive two-variable and 4,096 generated three-variable truth-table comparisons, C++ counters on fixed CNFs, independent RUP/RAT oracles, chunked DIMACS reading, and bounded streamed artifact verification. Product RTL elaboration/lowering, BMC, induction, PDR, proof/bundle wiring, adaptive memory/spill behavior, and performance measurements remain open.
**Latest verified reference:** clean C++ source commit `623b4769b870d5d82ab74eb618432b6236d8d107`; see `PORT_PLAN.md`.

## Progress

| Wave | State | Notes |
|---|---|---|
| 0 — Baseline and contract | Complete | Fresh sourcecheck build, five deterministic CLI cases replayed 5/5, one PDR safety proof independently checked with three DRAT obligations |
| 1 — Rust CLI front door | In progress | Original product baseline: 3/7 native, 4/7 fallback. Aggregate replay: 17/17, including ten supplemental Rust-only SAT diagnostic cases; these do not count as product parity. |
| 2 — Model types and four-state values | In progress | `rust/four-state` ports `PackedValue` and `Word`; 10 Rust tests pass and 14 C++ oracle output lines match. `rust/json` ports the bounded integer-only JSON profile (depth 128, duplicate-key rejection, Unicode escapes); 5 tests pass. `rust/model` ports T-IR 0.3–0.5 replay fields and the writer; 19 tests pass, including two exact C++ golden round-trips. These crates are not connected to the product CLI/bundle verifier; development-profile and historical bundle corpus coverage remain open. |
| 3 — Frontend and elaboration | Partial: expression grammar, module headers, selected structural and procedural syntax | Byte-oriented lexer matches 224 checked-in SystemVerilog files. Rust preprocessing covers object/function macros and defaults, nested arguments, token paste/stringification, source and macro-body conditionals, location macros, resolved includes, LF/CRLF continuations, timescale validation, and persistent `default_nettype`. The module-body parser handles localparams, scalar/alias declarations, continuous assignments, instances, `always_ff`/`always_comb`, selected edge/reset controls, `if/else`, `case` variants, assignments, procedural `for` loops, block-local scalar/scoped-alias declarations, and scalar/enum/packed struct/profile-gated union typedefs. The frontend has 48 passing tests and clean Clippy. Generate constructs, declaration initializers/unpacked arrays, inline aggregate forms, full type resolution, full SVA/property grammar, semantic elaboration, full C++ differential coverage, and CLI integration remain open. |
| 4 — RTL/SVA lowering | Open | Transition semantics, reset/history, memory, event masks, model identity |
| 5 — SAT and proof engines | Initial standalone core; diagnostic CLI only | DIMACS input is streamed from `BufRead`; the Rust CDCL core is exercised by an internal diagnostic command, not yet connected to product RTL/SVA runs. Incremental solving, adaptive memory/spill compatibility, C++ proof-corpus differential, DRAT product output, bit-blasting, BMC, k-induction, and PDR remain open. |
| 6 — Proof/evidence and source management | Partial: DRAT checker, schema-2 artifact and identity helpers, SHA-256 | Direct RUP/RAT checking, schema-2 metadata/framing, streamed proof writing and verification, and exact T-IR/CNF input hashing are in `rust/sat` (41 crate tests; 4,608 two-variable RUP/RAT pairs). Artifact verification uses a reusable buffer bounded by the configured maximum line length. The library helpers are not connected to canonical model/query generation or product proof commands; C++ artifact-corpus differential, replay, bundles, VCD, cache, process memory polling, and workers remain open. |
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
