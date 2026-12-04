# Q3AFORMAL Rust Port Map

**Goal:** Convert the complete shipped Q3AFORMAL application to Rust on the new GitHub branch.  
**Branch:** `codex/rust-port-q3aformal`  
**State:** The Rust CLI front door implements the exact `--help` invocation natively; the other four recorded app cases still fall back to C++. Four-state values, the bounded JSON parser, and T-IR model/writer/replay-reader crates pass local migration checks.
**Current wave:** Wave 2 — model types and four-state values.  
**Latest completed units:** native product `--help` output (Windows replay matches the C++ baseline byte-for-byte), `PackedValue` and `four_state::Word` (C++ oracle vectors, source review, formatting, Clippy, and tests passed), plus `q3aformal-json` and `q3aformal-model` data types, T-IR writer, and replay reader (5 JSON tests and 19 model tests pass). Two representative T-IR outputs parse and serialize back byte-for-byte. The model reader covers replay fields only; RTL parsing, lowering algorithms, and proof behavior remain unported.
**Latest verified reference:** clean C++ source commit `623b4769b870d5d82ab74eb618432b6236d8d107`; see `PORT_PLAN.md`.

## Progress

| Wave | State | Notes |
|---|---|---|
| 0 — Baseline and contract | Complete | Fresh sourcecheck build, five deterministic CLI cases replayed 5/5, one PDR safety proof independently checked with three DRAT obligations |
| 1 — Rust CLI front door | In progress | Rust entry point builds; five recorded cases match 5/5 and exact `--help` is native Rust. Four cases still fall back (80% fallback). |
| 2 — Model types and four-state values | In progress | `rust/four-state` ports `PackedValue` and `Word`; 10 Rust tests pass and 14 C++ oracle output lines match. `rust/json` ports the bounded integer-only JSON profile (depth 128, duplicate-key rejection, Unicode escapes); 5 tests pass. `rust/model` ports T-IR 0.3–0.5 replay fields and the writer; 19 tests pass, including two exact C++ golden round-trips. These crates are not connected to the product CLI/bundle verifier; development-profile and historical bundle corpus coverage remain open. |
| 3 — Frontend and elaboration | Open | Preprocessing, lexical/syntax analysis, parameters, hierarchy, elaboration |
| 4 — RTL/SVA lowering | Open | Transition semantics, reset/history, memory, event masks, model identity |
| 5 — SAT and proof engines | Open | DIMACS, bit-blasting, CDCL, BMC, induction, PDR |
| 6 — Proof/evidence and source management | Open | Independent DRAT checker, replay, bundles, VCD, cache, resource policies, workers |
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

`rust-anything map` currently returns no ports and does not inventory the C++ core, so its map is not authoritative for this repository. The manually source-grounded table above is the migration map; Rust Anything remains useful for app-level record/replay.

## Open decisions

Proposed architecture decisions are in `DECISIONS.md`. The owner explicitly requested a complete Rust replacement on this branch. Preserve the existing product scope and compatibility as the working assumptions; report each wave's evidence before moving its dependent units forward. The C++ implementation remains the reference until cutover.
