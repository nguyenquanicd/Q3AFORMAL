# Q3AFORMAL Rust Port Map

**Goal:** Convert the complete shipped Q3AFORMAL application to Rust on the new GitHub branch.  
**Branch:** `codex/rust-port-q3aformal`  
**State:** Rust CLI front door builds but still falls back for every product command. The four-state value library and the T-IR model/writer library pass local migration checks.  
**Current wave:** Wave 2 — model types and four-state values.  
**Latest completed units:** `PackedValue` and `four_state::Word` (C++ oracle vectors, source review, formatting, Clippy, and tests passed), plus `q3aformal-model` data types and T-IR writer (15 offline tests, formatting, and Clippy passed). Two representative T-IR outputs match the C++ writer byte-for-byte. The model crate still has no parser, lowering algorithms, or proof behavior.  
**Latest verified reference:** clean C++ source commit `623b4769b870d5d82ab74eb618432b6236d8d107`; see `PORT_PLAN.md`.

## Progress

| Wave | State | Notes |
|---|---|---|
| 0 — Baseline and contract | Complete | Fresh sourcecheck build, five deterministic CLI cases replayed 5/5, one PDR safety proof independently checked with three DRAT obligations |
| 1 — Rust CLI front door | Complete | Rust entry point builds; the five recorded cases match 5/5. Fallback remains 100%, so no product command is ported yet. |
| 2 — Model types and four-state values | In progress | `rust/four-state` ports `PackedValue` and `Word` with no external dependencies. 10 Rust tests pass and 14 C++ oracle output lines match. `rust/model` ports source metadata, T-IR 0.5 data types, and byte-stable JSON writing; 15 offline tests and two exact C++ T-IR golden matches pass. Full-profile T-IR coverage and the parser/lowering algorithms remain open. |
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
