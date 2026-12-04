# Formal Core Rust-Port Research

**Status:** source-grounded research; no formal-engine code has been ported.  
**Branch:** `codex/rust-port-q3aformal`  
**Scope:** SAT/CDCL, bounded model checking (BMC), k-induction, property-directed reachability (PDR), DRAT evidence, and proof-artifact compatibility.

## Assessment

This is the highest correctness-risk part of the migration. It is not a mechanical C++-to-Rust translation: the implementation combines a custom conflict-driven clause-learning solver, memory-aware clause/watch storage, temporal RTL/SVA encoders, PDR search, and separately implemented proof checking. A Rust result is acceptable only when it preserves the current model/query meaning, emits a sound status, and has evidence accepted by an independent checker. A successful build or matching CLI text is insufficient.

The product specification makes soundness the first priority, requires Q3A-owned engines and checking, and explicitly says that a checker validates evidence against the lowered model but does not certify source parsing or RTL-to-model translation. The trusted boundary and conformance requirements are in `q3aformal/docs/Q3AFORMAL_SPECIFICATION.md` §§5, 6, 10.3–10.4, 11, and 15.

## Source map

| Area | Current source and useful landmarks | Porting concern |
|---|---|---|
| SAT API and variable/clauses | `q3aformal/prototype/source/sat/sat_solver.hpp:14–137`; `sat_solver.cpp:570–750` | Signed DIMACS literals are `i32`; variable IDs are `u32`; clause normalization, empty/unit clauses, and serialized order are observable in query/proof identity. |
| CDCL search | `q3aformal/prototype/source/sat/sat_solver.cpp:159–222, 866–1398` | Deterministic phase choice, activity tie breaking, assumptions, restarts, backtracking, limits, and proof logging must remain coherent. Preserve `SAT`/`UNSAT`/`UNKNOWN` distinctions. |
| Watched literals and compact storage | `sat_solver.cpp:82–157, 224–495, 656–744`; `sat_solver.hpp:91–137` | The implementation has compact watch links/positions, overflow handling, paged clause storage, optional compression, and scratch-file spilling. A naïve `Vec<Vec<Literal>>` rewrite risks large memory overhead and can change watch iteration order. |
| Bit-blasting | `q3aformal/prototype/source/sat/tir_bit_blaster.cpp:514–611, 671–795, 862–1122` | Preserve width, signedness, truncation/extension, arithmetic, shifts, indexed reads, conditional expressions, and profile-specific unknown validity. The current internal bit-blaster width cap is 8192 bits (SAT README). |
| Frame and property encoding | `q3aformal/prototype/source/sat/transition_encoder.cpp:276–323, 318–455, 962–1490` | Clock/history guards, temporal sequence matching, assumptions, initial constraints, frame aliases, incremental extension and frame retirement all affect the generated CNF. Keep source-to-signal identity and replay semantics aligned. |
| PDR problem and search cone | `q3aformal/prototype/source/sat/pdr.cpp:35–369, 842–974` | Search may use a dependency-closed reduced cone while certificates remain bound to the full prepared model and original state-bit positions. Cone closure must include property, assumptions, clocks, history, reset, and transition drivers. |
| PDR frame search | `pdr.cpp:983–1185` | Feasibility is checked before reduced search; frames grow, bad cubes are blocked through predecessor queries, cubes are generalized, and convergence requires equal adjacent frames. Search/SAT limits must remain inconclusive, never `PROVEN`. |
| PDR certificate generation/revalidation | `pdr.cpp:35, 1286–1465, 1519–1625, 1687–1755` | The three obligations are initiation, consecution, and safety. Regenerate exact obligations, hash exact CNF bytes, then check each DRAT artifact before publishing or accepting a certificate. |
| Independent DRAT checker | `q3aformal/prototype/checker/drat_checker.cpp:61–146, 171–300, 302–429`; public limits/API in `drat_checker.hpp:12–43` | Independently parses bounded DIMACS/DRAT input, checks RUP and RAT additions, deletion records, the final empty clause, and resource ceilings. Keep it algorithmically separate from the solver. |
| DRAT artifact envelope | `q3aformal/prototype/checker/proof_artifact.cpp:58–100, 106–155`; `proof_artifact.hpp:13–25` | The generic DRAT artifact envelope is schema 2; the PDR certificate schema is a distinct format/version. Do not conflate them or invalidate historic readers accidentally. Metadata binds query kind, checker identity, model digest, and exact query digest. |

The SAT core overview is also documented in `q3aformal/prototype/source/sat/README.md`, particularly §§1–3 and 7–9. It records current deterministic behavior, memory representations, query limits, certificate schema 3, and which bounded-query compact encodings may or may not be used for proof generation.

## Semantic and soundness traps

1. **Status taxonomy:** finite BMC UNSAT is `BOUNDED_PASS`; it is never an unbounded proof. A PDR/k-induction proof is conclusive only after the relevant invariant obligations are checked. Solver timeout, resource limits, cancellation, unsupported semantics, and search caps must stay inconclusive.
2. **Assumptions and proof logging:** the solver's standalone DRAT logger rejects assumption-based calls. Assumptions must be materialized as clauses in the exact proof CNF. Accidentally logging a query while omitting assumptions can produce an unrelated certificate.
3. **Independent checker:** do not share the prover's propagation, watch-list, clause database, or acceptance routine with the checker. Shared code would make the same defect capable of validating its own bad proof. Keep only narrowly reviewed wire-format or digest helpers shared, if any.
4. **PDR fixed point:** `PROVEN` requires initial states to satisfy the invariant, transition consecution under the recorded assumptions, and invariant implication of the property. Cube blocking/generalization and frame equality are proof-critical, not heuristics that may be simplified without independent obligations.
5. **Reduced cone:** the PDR search optimization is sound only with structural dependency closure; its certificate still uses the full model identity and original bit positions. Never hash only the cone or omit a dependency because a small benchmark does not exercise it.
6. **Exact query identity:** certificate checking regenerates obligations. Clause order, variable numbering, profile, assumptions, model, and encoding version can affect CNF bytes and query hashes. A changed encoding needs explicit identity/version behavior and tested historic-bundle policy.
7. **RTL/SVA translation remains trusted:** DRAT confirms a CNF result, not that the SystemVerilog frontend or lowering represented the source correctly. Preserve and extend the independent source-model vectors and frame-by-frame witness replay checks; never use the solver as its own oracle.
8. **Resource behavior is functional behavior:** deterministic decision, propagation, proof-record, memory, scratch-disk, and search-query limits can change a result to `UNKNOWN`/`RESOURCE_LIMIT`. Do not remove ceilings or silently reduce depth to make Rust runs finish.
9. **Four-state/profile split:** the normal two-state path and development four-state path do not have identical encodings. Keep each profile's X/Z/validity semantics explicit; do not collapse X/Z into Boolean values in shared Rust helpers.
10. **Version distinction:** the proof envelope schema and PDR certificate schema are separate. Current source sets `kProofArtifactSchema = 2` in `proof_artifact.hpp`, while SAT documentation records PDR certificate schema 3. Tests and version reporting must name the correct artifact.

## Recommended Rust architecture

- Put the SAT solver, PDR engine, model encoding, and checker in distinct workspace crates or equivalent strongly isolated modules. `q3a-proofcheck` should be a standalone executable and must not depend on the prover crate.
- Use integer newtypes for variable IDs, clause IDs, frame IDs, signal-bit IDs, and literals; validate conversions at parser and serialization boundaries. Preserve DIMACS signed-literal constraints explicitly.
- For the first parity port, preserve the existing data structures and deterministic ordering as closely as possible. Later performance work can use a flat literal arena plus compact clause metadata, integer-indexed watch heads, and reusable assignment/trail buffers. Avoid per-clause heap allocations in hot paths.
- Represent solver state with dense arrays indexed by variable ID where the current implementation does so; reserve hash maps for genuinely sparse keys. Keep memory estimates checked for overflow before allocation and use explicit scratch-file lifecycle/cleanup for spill paths.
- Model result status as an enum carrying limit reason and evidence state; make it impossible for `UNKNOWN`, partial DRAT logs, or finite BMC completion to flow into a `PROVEN` constructor.
- Keep model and query fingerprints versioned. Prefer canonical byte serialization with explicit field ordering and endianness; stream large CNF/proof bodies rather than collecting duplicate full copies in memory.
- Do not optimize the first port at the same time as changing semantics or storage. Establish parity first, then profile the same workloads and record wall time, peak memory, scratch-disk use, and package size.

## Verification gates needed for this area

Before a Rust SAT/PDR unit can be called complete, the migration needs at minimum:

- Exhaustive small-formula truth-table comparisons for SAT assignments and UNSAT results; every emitted proof accepted by the standalone Rust checker.
- Valid, invalid, truncated, malformed, over-limit, deletion, RUP, RAT, and final-empty-clause checker vectors. Mutated proofs must be rejected.
- Exact tests for assumption materialization, deterministic variable/decision order where externally relevant, restart handling, proof-record truncation, memory refusal, scratch spill, and cancellation.
- Model-level BMC and cover witnesses replayed by the independent source-derived evaluator; distinguish `BOUNDED_PASS`, `BOUNDED_FAIL`, cover miss, `PROVEN`, and `UNKNOWN`.
- PDR initiation/consecution/safety obligations regenerated from the current model and independently checked; verify that a changed model, property, assumption, profile, or CNF encoding invalidates the certificate.
- Historic bundle/certificate readers checked against the repository's preserved fixtures, with unsupported or incompatible evidence labeled rather than silently trusted.
- Full frontend/lowering conformance gates remain separate; passing SAT/PDR tests alone does not qualify the complete formal tool.

## Dependency fit

No external solver, SAT/SMT package, proof checker, RTL frontend, or waveform dependency is appropriate: the product specification explicitly requires Q3A-owned implementations. Rust standard-library collections, checked arithmetic, buffered I/O, and direct OS APIs are sufficient for this core. Any crate proposed for hashing, compression, mmap, parallel scheduling, or GUI must be reviewed against the product's self-contained-runtime and provenance requirements before adoption. The current recommended baseline is no third-party dependency in the formal core.

## Performance opportunities after parity

1. Profile the actual CAN FD target and the existing large CNF/PDR cases; record the current C++ time and peak memory on the same host before comparing Rust.
2. Inspect allocations and cache misses in propagation, conflict analysis, bit-blasting, and PDR cube/frame updates. Those are likely hotter than CLI parsing or proof-envelope serialization.
3. Preserve compact storage ideas already present: paged clause literals, narrow watch positions with overflow storage, compact watch links, sparse/dense variable activity modes, and optional scratch spill. Porting them is part of parity, not evidence that Rust is faster.
4. After parity, test arena/index layout and reusable scratch buffers as isolated changes. Each optimization must preserve checked DRAT output acceptance and witness replay; benchmark runtime and memory under the same budgets.
5. Avoid concurrent solver duplication when memory-bound. Schedule independent properties only within the declared CPU/RAM budget and keep resource adaptation from weakening a query.

**Conclusion:** use the existing C++ engine as a temporary behavioral oracle; port semantic/model encoding before trusting Rust proof results; keep prover and checker independent; require model-level and artifact-level evidence at each wave. The CAN FD 42-transition/95-second target is a later measured gate, not a claim established by this research.
