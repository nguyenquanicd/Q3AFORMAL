# Q3AFORMAL Rust Migration Plan

**Status:** Approved for incremental execution
**Branch:** `codex/rust-port-q3aformal`  
**Reference baseline:** commit `623b4769b870d5d82ab74eb618432b6236d8d107`

## Objective

Replace the shipped Q3AFORMAL application with a Rust implementation while preserving the existing RTL/SVA profile, formal-result meaning, command-line behavior, evidence handling, supported operating systems, and Windows debugger behavior. Keep the current C++ implementation as a reference oracle until the Rust replacement passes the full acceptance gates. Do not combine migration with new RTL/SVA features or unrelated bug fixes.

The port is a correctness project first. Rust's ownership model can reduce memory-safety risks; it does not itself prove formal soundness or improve solver speed. Any optimization must retain a measured before/after result and independent proof validation.

## Current verified slice (2026-12-06)

The Rust front door handles `--verify-bundle DIR` for eligible direct-assertion BMC `BOUNDED_FAIL` and `BOUNDED_PASS` bundles, C++-created direct-cover `COVERED` witness bundles, and Rust-authored bounded cover-miss bundles. It validates the manifest sidecar and artifact hashes, checks model/query/result identities where implemented, and replays a saved FAIL trace or regenerates an UNSAT query from serialized T-IR. For assertion PASS it reruns bounded feasibility and assertion activity, requires UNSAT, checks the fresh solver proof, and validates the stored schema-2 DRAT artifact against the regenerated CNF and exact T-IR bytes. For a Rust-authored cover miss, it recompiles the bundled manifest, sources, headers and filelists to byte-identical canonical T-IR, checks bounded model feasibility, regenerates the cover query, requires UNSAT and byte-identical saved CNF, then checks the stored schema-2 DRAT artifact. For `COVERED`, it rematerializes supported bundled sources, requires byte-identical T-IR, regenerates a SAT cover query and byte-compares the saved CNF, then independently replays the stored witness. Source recompilation is a Rust consistency check, not independent proof that RTL semantics were translated correctly. The Rust product BMC subset accepts direct one-term covers on one positive-edge clock: a SAT witness is independently replayed and an UNSAT result is reported only as `UNKNOWN` plus `NOT_FOUND_WITHIN_BOUND`. Assertions and covers use the same no-assumption, at-most-64-transition, 64-bit-signal, 131,072-frame-bit envelope. C++-created bounded-miss bundles, unsupported property forms, and projects outside the source-snapshot subset retain the C++ path.

The packed parity runner creates Rust PASS and FAIL bundles without C++ fallback, verifies exact PASS CNF regeneration, fresh DRAT checking, stored-artifact validation and source recompile consistency, replays FAIL traces in Rust and frozen C++, rejects a deliberately altered trace and a hash-consistent altered T-IR, and confirms C++-created PASS bundles still use the reference verifier. The frozen C++ reader accepts the Rust PASS bundle structurally but marks it `HISTORIC` when the Rust SAT fingerprint differs; strict C++ source verification detects CNF differences on the tested packed PASS fixtures. Projects the Rust source snapshotter declines remain on C++. The direct-cover fixture matches the C++ product status, witness frame and trace for a hit, and matches the bounded-miss classification; its miss-query CNF counts differ (C++ 9 variables/4 clauses, Rust 6/1), so this is not an exact encoder-parity result. C++-created and Rust-created `COVERED` bundles pass Rust integrity checks, source-to-T-IR equality, exact cover-query regeneration and witness replay; hash-consistent mutations of both trace and query are rejected. Rust-authored cover-miss bundles now pass source recompilation, exact CNF regeneration and stored DRAT validation. The cover-bundle parity fixture checks C++/Rust miss status and bounded-result classification, validates the Rust bundle, repairs linked hashes after mutating its query, and confirms rejection. The C++ verifier is not claimed to revalidate Rust cover-miss CNF. The inspected C++ `--lower-project` executable emits T-IR 0.4 while the Rust lowerer emits T-IR 0.5, leaving an additional reference-version difference to reconcile. Source-manager (61/61), app (6/6), bundle (9/9), and transition (25/25) tests pass; changed crates pass Clippy and formatting, and the cover-bundle parity fixture passes. This closes only restricted direct-assertion BMC bundle creation/revalidation, bounded direct-cover hit/miss bundle evidence, query/witness replay and same-compiler source-to-T-IR consistency; stored PDR/k-induction proof-artifact validation, independent RTL-to-T-IR semantic validation, and whole-tool migration remain open.

## Wave 24 — Rust sourcecheck build seam (2026-12-07)

The supported Windows source-build script now names the existing complete C++ implementation `q3aformal-sourcecheck-reference.exe` and builds the Rust CLI as `q3aformal-sourcecheck.exe`. The Rust CLI resolves a sibling reference executable based on its own executable name, then retains the environment override and historical development-path fallback. The Windows ZIP schema now records the sibling reference, the isolated runtime audit inventories both implementations and attributes GUI imports to the C++ reference, and the regression stager copies both. CMake now builds the C++ target as `q3aformal-sourcecheck-reference`, builds the Rust front door through Cargo, stages the reference beside it, and installs both.

Evidence: the Windows source build completed into an ignored smoke-output directory. The Rust front door's `--version` output and exit code matched the sibling C++ executable byte-for-byte; a fallback journal entry confirmed it launched the reference. Rust `--help` ran through the native route. `cargo fmt --check` and offline compilation of both app binaries passed. The CMake executable was not available, and no Windows ZIP was assembled, so platform packaging, package verification, and the new Windows import inventory are not yet qualified. This is only a build/dispatch migration seam; the C++ reference still owns the GUI and all commands without a verified Rust route.

## Wave 25 — Restricted Rust PDR certificate verification (2026-12-07)

Rust now has a product-shaped PDR obligation regenerator for a direct single-sample assertion and an opt-in product `verify-pdr` route. It accepts only a one-source manifest subset with no assumptions, history guards, startup-constrained input values, or saved run-configuration file. It reads schema-1/schema-3 invariant candidates, regenerates initiation/consecution/safety CNFs, requires byte-identical equality with every saved CNF, and independently validates each schema-2 DRAT artifact against the raw serialized T-IR and exact query bytes. Any unsupported input, checker resource limit, or query-byte mismatch delegates to the frozen C++ reference; a Rust result is possible only after exact-query matching. Direct Rust PDR certification now rejects models with assumptions instead of silently omitting their environment constraints.

The product route is fail-closed: any unsupported shape or query-byte mismatch delegates to the frozen C++ reference. Rust direct PDR invariant certification refuses models with assumptions rather than silently omitting their environment constraints.

## Wave 26 — Runtime-qualified narrow PDR certificate verification (2026-12-07)

The narrow Rust product `verify-pdr` route now passes one actual schema-3 C++ certificate end-to-end. Its initiation, consecution and safety CNFs regenerate byte-for-byte; all three schema-2 DRAT artifacts pass the independent Rust checker; the CLI reports `Q3A_PDR_CERTIFICATE VERIFIED`; and a fresh fallback journal remains empty. The fixture is a one-source design with a direct constant assertion and no run-configuration file. Product query construction uses cached SAT literals for constants in this route to preserve the reference encoder's explicit constant-variable form; non-product BMC/PDR paths retain their prior constant representation.

A `q == q` certificate remains outside the parity envelope: initiation and consecution match, but Rust simplifies the safety expression and produces a different CNF. The exact-query guard rejects it and safely delegates to C++. This first fixture has no run-configuration file. `cargo fmt` and offline app-target compilation pass. This qualifies only the exact constant-assertion case; direct signal/comparison assertions, run-configuration validation, assumptions, activation and Rust PDR search remain open.

## Wave 27 — PDR run-configuration provenance validation (2026-12-07)

The Rust product `verify-pdr` route now accepts the same narrow certificate when it carries the product's schema-1 `run-configuration.json`. Before returning `VERIFIED`, it validates the envelope schema, canonical model digest, ordered obligation kinds and query/proof digests, property/goal/clock identity, manifest and source-set hashes, source/header rosters, profile, reset policy, parameters/macros/includes/assumptions, and bounded search settings. The file must be a regular non-symlink file no larger than 64 MiB. A missing record remains compatible with older certificates; malformed, mismatched, or unsupported records decline the Rust route and retain the frozen C++ reference path.

Evidence: the real C++ constant-assertion certificate with its run configuration regenerates all three aggregate CNFs byte-for-byte, and all three schema-2 DRAT artifacts pass the independent Rust checker. The CLI prints `Q3A_PDR_CERTIFICATE VERIFIED`, exits 0, and leaves the fallback journal empty. An isolated copy with a deliberately mismatched `source_set_sha256` declined Rust, delegated to C++, and was rejected by the reference with `Q3A_PDR_CERTIFICATE REJECTED`; this confirms that provenance disagreement cannot be accepted by the new native route. `cargo fmt` and `cargo check --manifest-path rust/app/Cargo.toml` pass. The mismatch copy and journal are local build evidence, not release content.

This only closes provenance validation for the exact constant-assertion certificate shape. Direct signal/comparison assertions, general schema-3 cone regeneration, assumptions, activation, PDR search, and broad proof/query parity remain open. The weighted readiness for CLI/source management rises from 32% to 33%; overall progress is 24.15%, rounded to **24%**.

## Wave 28 — Native PDR verification for a driven signal predicate (2026-12-07)

The narrow product Rust `verify-pdr` route also verifies a real C++ schema-3 certificate for the direct signal assertion `safe`, where RTL continuously assigns `safe = 1'b1` and the design retains an unrelated state bit. The run configuration, aggregate initiation/consecution/safety CNFs, and three schema-2 DRAT artifacts all pass the native Rust checks. The product CLI exits 0 with `Q3A_PDR_CERTIFICATE VERIFIED` and an empty fallback journal. The prior direct constant assertion continues to pass natively after this increment.

At this Wave 28 checkpoint, the direct equality case `q == q` remained on C++ fallback. Wave 29 below records the subsequent fix and the exact-query evidence that closed this specific mismatch.

Evidence used an isolated local source/manifest fixture and the frozen C++ product executable to create the reference certificate. The Rust application passed `cargo fmt`, `cargo check`, and a full development build; both positive direct-assertion certificate cases were re-run with zero fallback entries. No general test suite was added or run. The CLI/source-manager readiness estimate rises from 33% to 34%; overall progress is **24.25% → 24%**. This is still a narrow certificate verifier and does not complete product PDR or RTL/SVA semantics.

## Wave 29 — Exact PDR query parity for direct equality (2026-12-07)

The Rust product `verify-pdr` route now verifies the real schema-3 C++ certificate for the direct comparison assertion `q == q`. The comparator encoder preserves the reference bit-blaster's non-compact gate construction and constant-literal allocation order. As before, Rust accepts the certificate only after byte-identical regeneration of initiation, consecution, and safety CNFs and independent Rust DRAT validation of all three artifacts.

Evidence: `cargo check --manifest-path rust/app/Cargo.toml` and the full development app build pass. The real direct-comparison certificate, direct constant certificate, and driven-signal certificate each return `Q3A_PDR_CERTIFICATE VERIFIED` with exit code 0 and an empty fallback journal. The equality case's safety query now matches the saved 6-variable/8-clause reference artifact exactly. `rustfmt --check` reports formatting differences across the existing `lib.rs` and `pdr.rs`; no broad formatting rewrite was applied. This qualifies the tested direct self-equality shape only; other comparator operators, differing operands/widths, general cone closure, activation, assumptions, PDR search and RTL/SVA semantics remain open. CLI/source-manager readiness rises from 34% to 35%; overall weighted progress is **24.35%**, rounded to **24%**. This does not change the product's fallback gates for unqualified comparisons.

## Wave 30 — Native PDR verification for mixed-width concatenation equality (2026-12-07)

Rust product lowering now preserves the independently sized operands of an unsigned comparison and accepts a literal concatenation in that comparison. It also records the first semantic expression token as the property source location when grouping parentheses surround the complete expression, matching the frozen C++ T-IR. The product bit-blaster zero-extends the narrower operand for the qualified comparison shape. A synthetic one-source fixture uses `({1'b0, a} == a)` with a 2-bit input; it is an internal regression fixture, not customer RTL.

Evidence: Rust and frozen C++ product lowering emit identical 2,860-byte T-IR (SHA-256 `e318ab99b1ea1f8bd175f22c5f64ee125aa04c29ef9bbd4109fc94295255a2e3`). Rust regenerates the initiation, consecution, and safety CNFs byte-for-byte, independently checks all three schema-2 DRAT artifacts, and reports `Q3A_PDR_CERTIFICATE VERIFIED` with exit code 0 and an empty fallback journal. The source-manager regression test compares its canonical T-IR against a frozen C++ reference. The focused test and offline app build pass. This qualifies only the tested unsigned concatenation equality and outer-parentheses shape; it does not establish general mixed-width comparison, signed sizing, broader comparator, cone, assumption, activation, PDR-search, or RTL/SVA parity.

The weighted CLI/source-manager readiness rises from 35% to 36%, and independent proof-checker/artifact readiness rises from 69% to 70%; overall weighted progress is **24.60%**, rounded to **25%**. General product `prove`/PDR search and most project commands still use the C++ reference.

## Wave 31 — Native PDR certificate for a driven one-bit inequality (2026-12-07)

The product `verify-pdr` route also verifies a C++ schema-3 certificate for `safe != 1'b0`, where RTL continuously drives `safe = 1'b1` and retains an unrelated state bit. Rust accepts only after matching the serialized model identity, regenerating the initiation/consecution/safety CNFs byte-for-byte, checking all three DRAT artifacts independently, and validating the run-configuration identities.

Evidence: the C++ product generated the certificate with `PROVEN`; Rust returns `Q3A_PDR_CERTIFICATE VERIFIED`, exit code 0, and an empty fallback journal. Integration regression tests now execute the product command for both the one-bit inequality certificate and the mixed-width concatenation-equality certificate. The full app test suite passes (19 tests across unit and integration binaries), source-manager passes 62 tests, strict Clippy passes for both crates, and formatting checks pass for the touched Rust files. The existing app replay remains 18/18, with the previously measured aggregate fallback rate of 5.6% (one of eight saved product cases). This adds only the tested driven one-bit inequality; it does not establish general inequality, signed/mixed-width inequality, or general PDR-query parity.

The weighted CLI/source-manager readiness rises from 36% to 37%, and independent proof-checker/artifact readiness rises from 70% to 71%; overall weighted progress is **24.85%**, rounded to **25%**. Product PDR search and unqualified certificates remain on the C++ reference.

## Wave 32 — Native PDR certificate for unsigned mixed-width less-than (2026-12-07)

The Rust product `verify-pdr` route now verifies a C++ schema-3 certificate for `safe < 2'b10`, where the RTL drives the unsigned one-bit signal `safe` to 1. This exercises a relational operator with differently sized operands through the product T-IR identity check, initiation/consecution/safety query regeneration, independent DRAT validation, and run-configuration provenance checks.

Evidence: C++ reports `PROVEN`; Rust reports `Q3A_PDR_CERTIFICATE VERIFIED`, exits 0, and leaves the fallback journal empty. The app integration suite now includes frozen C++ certificates for the mixed-width concatenation equality, driven one-bit inequality, and mixed-width less-than. The full app test suite passes (20 tests), source-manager passes 62 tests, strict Clippy passes for both crates, and formatting checks pass for touched files. App replay remains 18/18; one of eight saved product commands uses the C++ reference. This qualifies only the tested unsigned less-than shape and does not establish general relational, signed, or mixed-width comparator parity.

The weighted CLI/source-manager readiness rises from 37% to 38%, and independent proof-checker/artifact readiness rises from 71% to 72%; overall weighted progress is **25.10%**, rounded to **25%**. General product PDR search and unqualified comparison forms remain on the C++ reference.

## Wave 33 — Exact PDR certificate matrix for comparison operators (2026-12-07)

The native Rust product verifier now has frozen C++ certificate fixtures covering all six equality/relational operators in the tested unsigned subset: `==`, `!=`, `<`, `<=`, `>`, and `>=`. The nine total shapes include direct constant and driven-signal assertions, direct self-equality, one-bit driven inequality, mixed-width concatenation equality, mixed-width less-than, and driven-signal comparisons against one-bit constants for `<=`, `>`, and `>=`.

Evidence: all nine C++-generated schema-3 certificates verify through Rust with exact initiation/consecution/safety CNFs, independent DRAT checks for all 27 obligations, valid run-configuration identities, and zero fallback. Integration tests persist and run all nine fixtures. The app suite passes 26 tests, source-manager passes 62 tests, strict Clippy and formatting checks pass, and app replay passes 18/18 with the existing aggregate fallback rate of 5.6%. These fixtures do not establish signed comparison, general width combinations, four-state comparison, or product PDR search.

The weighted CLI/source-manager readiness rises from 38% to 39%, and independent proof-checker/artifact readiness rises from 72% to 73%; overall weighted progress is **25.35%**, rounded to **25%**. Most product commands and PDR search remain on the C++ reference.

## Wave 34 — Mixed-width PDR comparison certificate matrix (2026-12-07)

The exact-query-gated Rust product `verify-pdr` path now has four additional frozen C++ certificate fixtures: unsigned `!=`, `<=`, `>`, and `>=` with a one-bit driven signal compared against a two-bit literal. Together with the prior mixed-width `<` and concatenation-based `==` fixtures, all six equality/relational operators now have a qualified mixed-width case. The accepted scope is still limited to the tested unsigned one-bit-versus-two-bit forms; it does not imply arbitrary operand widths, signed sizing, four-state comparison, or state-dependent comparison cones.

Evidence: the frozen C++ reference reports `PROVEN` for all four new fixtures. Rust reports `Q3A_PDR_CERTIFICATE VERIFIED` with no fallback for each, after byte-identical regeneration of initiation, consecution, and safety CNFs and independent DRAT checks. The persisted integration suite now runs all 13 certificate fixtures and passes 13/13; the complete app suite passes 30 tests. App Clippy with warnings denied, formatting, and scoped `git diff --check` pass. This increment adds qualification fixtures without changing the checker or proof engine algorithms; source-to-T-IR remains a consistency check, not an independent proof of RTL translation.

The CLI/source-manager readiness rises from 39% to 40%; independent checker readiness remains 73%. Overall weighted migration progress is **25.45% (25% rounded)**. General PDR prove/search, assumptions, activation, arbitrary width combinations and sequential cones remain open.

## Wave 35 — Restricted native product PDR proof route (2026-12-07)

The Rust front door now handles one exact product invocation: `prove PROJECT --engine pdr --property NAME --evidence-dir NEW_DIR --max-depth N --max-queries N`. It is limited to a version-2 one-source manifest without headers, filelists, parameters, macros, include paths, external source roots, assumptions, generated initial predicates, reset predicates, or SVA history. It accepts zero or more known one-bit initial values on one-bit state signals, one positive-edge clock, at most 32 signals/128 aggregate signal bits/64 equations, one one-bit self-hold state, and a small property-expression matrix already qualified by product PDR certificate fixtures. A feasible initial sample is required. The route may use the Rust search candidate or try the empty invariant; it reports `PROVEN` only after regenerating and independently DRAT-checking product initiation, consecution, and safety queries.

The Rust route publishes the standard product certificate layout through a staging directory and writes the run-configuration envelope. Its output was re-opened by both Rust `verify-pdr` and the frozen C++ `verify-pdr` for the thirteen existing fixtures plus an initialized-state self-equality fixture, with byte-identical aggregate CNFs and independently accepted DRAT proofs. A controlled `q == q` comparison also matched all three queries with and without `initial q 0`. The earlier `q=0; assert !q` probe had exact initiation/consecution parity but a safety-CNF difference; the property uses unary `!`, which is outside the native property allowlist, so it did not establish an initialization mismatch. The route now accepts only known one-bit initial values attached to one-bit state signals; inputs, wider states, generated initial predicates and unsupported property expressions stay on C++. It reports `PROVEN` only after regenerating and independently DRAT-checking all three product obligations. Native `FAIL`/counterexample PDR, temporal properties, assumptions, cancellation/timeout parity, broad memory-accounting parity, and general product PDR search are not implemented.

Evidence: the full Rust app suite passes 35 tests (12 unit, 9 proof-checker CLI, 1 native PDR prove matrix, and 13 PDR certificate verifier fixtures). The native PDR prove matrix checks 14 generated product certificates with both verifiers and leaves no C++ fallback for the supported cases. The matrix includes explicit one-bit state initialization; a separate parity probe confirms all three queries are unchanged by `initial q 0` for `q == q`. Strict app Clippy and formatting pass. Rust-Anything replay remains 18/18 saved CLI cases; 1/18 still falls back to C++ (`elaborate-pdr-pipeline`).

Formal-engine readiness rises from 20% to 21%, and CLI/source-manager readiness rises from 40% to 41%; proof-checker readiness remains 73%. Overall weighted migration progress is **25.75% (26% rounded)**. Most product PDR searches and all nonqualified inputs still run through C++.

## Wave 36 — Unary logical negation in the restricted product PDR route (2026-12-07)

Added one exact-form property case to native Rust `prove --engine pdr`: unary logical negation of the supported one-bit self-hold state (`assert property (@(posedge clk) !q)`). The product encoder now reproduces the reference bit-blaster's explicit false literal and OR gate, and emits the safety invariant before the property clauses in the same order as C++. The original initialized `!q` safety-query discrepancy was therefore an expression-encoding/order mismatch, not an initial-state mismatch. The native gate remains restricted to this one-bit self-hold state shape and the existing one-source/product limits; general unary expressions and vector negation remain on C++.

Evidence: the generated certificate for `pdr-state-invariant` has byte-identical initiation, consecution, and safety CNFs to the frozen C++ certificate, and both the Rust and C++ product verifiers accept it. The native product PDR prove matrix now covers 15 fixtures. The full app suite passes 35 tests; strict Clippy, formatting and scoped whitespace checks pass. Rust Anything replay passes 18/18 saved cases with one existing C++ fallback (`elaborate-pdr-pipeline`). No broader PDR, SVA, RTL-to-T-IR soundness, speed, or memory claim is made.

Formal-engine readiness rises from 21% to 22%, and CLI/source-manager readiness rises from 41% to 42%; proof-checker readiness remains 73%. Weighted migration progress is **26.05% (26% rounded)**. General PDR counterexamples, assumptions, temporal properties, broader expression forms and nonqualified projects still use C++.

## Wave 37 — PDR equality between a state bit and its direct alias

The Rust PDR route accepts `q == q_alias` for a one-bit self-hold register and a one-bit internal signal directly driven by that register. The product encoder now emits the combinational equations for both frames before the next-state equations, preserving the reference consecution clause order. The developer search retains its existing query order.

All three query hashes match C++ for the alias fixture, and both verifiers accept the other implementation's certificate without delegation. The Windows app suite passes 36 tests, including a 16-fixture native PDR matrix and a gate check that rejects an alias driven by an input. App formatting and strict Clippy pass. Estimate **26.25% (26% rounded)**. The formal engine score moves from 22% to 23%.

## Wave 38 — PDR comparison of two independent state bits

Rust can prove direct `==` and `!=` assertions over two unsigned one-bit self-hold registers with a shared clock and no combinational equations. Two fixtures exercise equal and unequal manifest initial values. The frozen C++ verifier regenerates all three obligations from each Rust certificate and validates the saved query bytes and proofs. A deliberately false comparison in the same project delegates to C++, reports `FAIL`, and leaves the certificate directory absent.

The Windows app suite passes 37 tests. The native PDR proof matrix covers 18 fixtures, strict Clippy and formatting pass, and Rust Anything replay passes 18/18 with one C++ fallback. The formal engine score moves from 23% to 24%. The weighted migration estimate is **26.45% (26% rounded)**. Packed state, general transitions, and native PDR counterexample replay remain open.

## Wave 39 — Packed PDR state and register copies

The native PDR route handles exact-width copies between two unsigned state registers, including swaps. It also handles a packed self-hold register with a direct self-equality assertion. Manifest initialization accepts known packed values whose widths match the state declarations. This route uses the existing 64-bit packed encoder and 128-bit aggregate signal limit.

The proof matrix adds a four-bit initialized self-hold and a three-bit swap with distinct initial values. Both verifiers accept the Rust certificates. An eligibility check rejects a next-state copy from a free input. The Windows app suite passes 38 tests, the proof matrix covers 20 fixtures, and the Rust Anything replay passes 18/18 with one C++ fallback. Formatting and strict Clippy pass. Formal engine readiness increases from 24% to 25%, bringing the weighted estimate to **26.65% (27% rounded)**.

## Wave 40 — Bitwise next-state expressions in product PDR

The native route accepts unsigned exact-width bitwise expressions over registered state and literals. It handles complement, AND, OR, XOR, and both XNOR spellings. The product encoder preserves the reference zero-fill literal, gate allocation, and clause order. The diagnostic encoder still simplifies gates.

The Windows proof matrix now has 22 fixtures with Rust and C++ certificate verification. Two new fixtures prove equality across different AND/OR expressions and inequality across equivalent XOR/XNOR transforms. The eligibility check rejects arithmetic nested inside a bitwise expression. The app suite passes 39 tests, the transition suite passes 29 tests, and Rust Anything replay passes 18/18 with one delegated case. Formatting and strict Clippy pass. Formal engine readiness rises from 25% to 26%, for **26.85% (27% rounded)** weighted migration progress.

## Wave 41 — Packed addition and subtraction in PDR state updates

The native PDR route accepts unsigned same-width addition and subtraction in next-state expressions, including nested operations. The product encoder emits explicit carry gates in the order used by the frozen Windows C++ build. This order matters for certificate verification even when a different clause order represents the same circuit. Certificate compatibility with C++ builds on other platforms remains unverified.

The 24-fixture product proof matrix includes 3-bit counters that agree across wraparound and 4-bit counters that preserve a nonzero offset through nested arithmetic. Both verifiers accept the Rust certificates. Multiplication remains outside this route, including when nested inside a supported expression. The Windows app suite passes 39 tests, the transition suite passes 29 tests, and replay passes 18/18 with one delegated case. Strict Clippy and formatting pass. Formal engine readiness rises from 26% to 27%, for **27.05% (27% rounded)** weighted migration progress.

## Wave 42 — Conditional updates in product PDR

Rust product PDR accepts same-width ternary state updates with supported one-bit conditions. A free one-bit input can select the branch directly or through logical negation. The product encoder reduces the condition before encoding either branch and emits the same explicit multiplexer clauses as the Windows C++ reference. The diagnostic encoder keeps its former clause order and simplification.

The new fixture compares two wrapping counters under a common enable and active-low synchronous reset. Both product verifiers accept the Rust certificate. The equivalent procedural `if/else` fixture exposes a serialized transition model mismatch and stays on C++ fallback. A regression checks that this form fails the Rust route's eligibility check. On Windows, 40 app tests, 29 transition tests, the 25-fixture native PDR matrix, and 18 recorded CLI replay cases pass. One replay case delegates to C++. Clippy and formatting pass. Formal engine readiness rises from 27% to 28%, bringing weighted migration progress to **27.25% (27% rounded)**.

## Wave 43 — Procedural if/else state updates

For the R0.9.1 profile, Rust builds each register's next-state tree in the order of the complete clocked statement block. A branch that writes another register carries forward the current target's accumulated update. This preserves the C++ reference's serialized model for the two-counter fixture with active-low synchronous reset and enable. Composition is bounded to 4,096 update nodes across the process. The PDR route accepts supported one-bit signal guards and logical negations. Static and general procedural guards and other unqualified control constructs remain outside this route.

The previously rejected fixture now emits identical T-IR and both verifiers accept its Rust PDR certificate. The native PDR matrix passes 26 fixtures. The Windows app suite passes 40 tests, the source manager suite passes 62 tests, and Rust Anything replay passes 18/18 with one C++ fallback. Formatting and strict Clippy pass. Frontend readiness rises from 10% to 11% and formal engine readiness from 28% to 29%. Weighted migration progress is **27.65% (28% rounded)**.

## Wave 44 — Logical and comparison guards for clocked state updates

PDR Rust accepts `&&` and `||` over supported one-bit guards and comparisons of same-width unsigned state operands, with a register reference required in each comparison. Logical operators preserve the reference's explicit truth-reduction gates and then emit the logical gate. The procedural route still excludes static guards where the reference can fold the entire branch before serialization.

The new modulo-six fixture proves equality between counters using `== 5` and `>= 5` in nested reset/enable conditions. These conditions differ above five, so the proof must also exclude unreachable states above the threshold. Both product verifiers accept the Rust certificate. A rejection test covers a mismatched operand width. The Windows app suite passes 41 tests, the transition suite passes 29 tests, and the PDR proof matrix passes 27 fixtures. Rust Anything replay passes 18/18 with one C++ delegation. Formatting and strict Clippy pass. Formal engine readiness rises to 30%, for **27.85% (28% rounded)** overall.

## Wave 45 — Single-register case and casez state machines

PDR Rust accepts R0.9.1 state machines lowered from `case` or `casez` into one register update. The qualified route uses unsigned packed state selectors, constant labels, and direct same-sample assertions that compare the state to a same-width constant. The product encoder emits masked pattern tests in C++ clause order and keeps the source order of the case items.

Both verifiers accept certificates for a three-state cycle and for a `casez` machine where two patterns match one reachable state. The latter also supplies a deliberately false assertion about a reachable state. That assertion returns `FAIL` via C++ and publishes no certificate. The Windows app suite passes 41 tests, the transition suite passes 29 tests, and the native PDR proof matrix passes 29 fixtures. Replay passes 18/18 with one C++ delegation. Strict Clippy and formatting pass. Formal engine readiness rises from 30% to 31%, for **28.05% (28% rounded)** weighted migration progress.

## Wave 46 — Native PDR counterexample replay and witness bundles

The Rust product route can report `FAIL` in its existing direct-assertion subset. A PDR counterexample candidate triggers a separate bounded solve within the remaining query budget. The transition replay checks the decoded initial state, each state update, and the failing sample independently of the SAT encoder. Rust publishes a run bundle under `q3aformal-results`, reports the bundle in the product JSON, and leaves the requested proof certificate path unused for failures. Candidate searches that cannot establish a replayed witness still delegate.

Two Windows fixtures exercise failures at samples 0 and 2. The Rust and frozen C++ runs agree on status, exit code, property metadata, and trace values. Both bundle verifiers replay the Rust witnesses, and Rust recompiles the bundled source to the saved model. The C++ verifier reports the Rust-generated query as unverified because the encoders have different fingerprints. The 41-test app suite includes both witness cases and all 29 native proof fixtures. Strict Clippy, formatting and Rust Anything replay pass. Formal engine readiness rises to 32% and CLI/bundle readiness to 43%, for **28.35% (28% rounded)** overall.

## Wave 47 — Reconstruct Rust witness queries during bundle verification

Rust rebuilds the bounded assertion CNF for supported Rust-authored failure bundles, including witnesses published by PDR. The verifier compares the canonical DIMACS bytes and independently replays the saved trace. The same encoder builds the solve and verification queries. Verification does not need another SAT solve. A reference C++ bundle still receives trace replay and reports the saved query as unverified by Rust.

Windows checks cover two native PDR failure bundles with matching regenerated CNFs. A regression changes the saved query and recomputes its hashes in the artifact inventory and reports. The altered bundle passes integrity checks and fails query regeneration. The app suite passes 41 tests, the transition suite passes 29, and the bundle suite passes 9 with one opt-in integration test skipped. Rust Anything replay passes 18/18 with one C++ delegation. Formatting and strict Clippy pass. Proof checker and artifact readiness rises from 73% to 74%, for **28.50% (29% rounded)** weighted migration progress.

## Wave 48 — Native PDR cover witnesses

The native PDR search can target a direct same-sample cover. It checks the candidate with a bounded solve and independently replays the resulting trace before reporting `COVERED`. The supported invocation publishes a witness bundle when `--bundle-dir` is supplied. An uncovered target still delegates to C++ for a conclusive `UNREACHABLE` certificate.

The Windows suite exercises a cover at sample zero and another after two transitions. Both run natively. Rust and C++ reopen the requested sample-two bundle, and Rust also matches the regenerated query. An unreachable cover delegates, emits `UNREACHABLE`, and publishes a C++ certificate. All 42 app tests and 29 transition tests pass. The 29 native proof fixtures, two native failure witnesses, and 18 recorded replay cases still pass, with one fallback in the recorded corpus. Formatting and strict Clippy pass. Formal engine readiness rises to 33% and CLI/bundle readiness to 44%, for **28.80% (29% rounded)** overall.

## Wave 49 — Native certificates for unreachable direct covers

Rust can prove direct same-sample covers unreachable in the qualified PDR route. The certification step checks initiation and consecution and proves that the invariant excludes a cover hit. Rust `verify-pdr` checks cover provenance and verifies all three DRAT artifacts against regenerated queries. A reachable cover clipped below its hit remains `UNKNOWN` through the reference route.

Two Windows fixtures exclude an invalid encoded state through equality and through a range comparison. Rust and C++ generate the same three CNFs for each fixture and accept each other's certificates. The app suite passes 43 tests, the transition suite passes 29 tests, and the CLI replay passes 18/18 with one C++ delegation. Formatting and strict Clippy pass. Formal engine readiness rises to 34% and proof checker/artifact readiness to 75%, for **29.15% (29% rounded)** overall.

## Wave 50 — Direct input assumptions in PDR

The PDR source route preserves direct same-sample assumptions of the form `input_bit` or `!input_bit` on unsigned one-bit data inputs. Search and certification constrain the current sample in consecution and safety. Initiation still checks all declared initial states, matching the reference. The run configuration records assumption names and the verifier checks their order. Bounded witness replay under assumptions and temporal or state-dependent assumptions remain on C++.

The Windows proof matrix now has 30 fixtures and includes an invariant that depends on a disabled input. Both engines verify the Rust certificate. A contradictory-input fixture reports `INCONSISTENT_MODEL_OR_ASSUMPTIONS` natively with exit code 1 after independent DRAT checking of initial infeasibility. It matches C++ property metadata and produces no certificate. The app suite passes 44 tests, source manager passes 62, and transition passes 29. Rust Anything replay passes 18/18 with one C++ fallback, and formatting and strict Clippy pass. Frontend readiness rises to 12% and formal engine readiness to 35%, for **29.55% (30% rounded)** overall.

## Wave 51 — Witness replay under direct input assumptions

The native PDR witness path now handles direct one-bit data-input assumptions. Its bounded query applies each assumption at every sample, including the terminal sample. The independent evaluator checks those samples again before reporting `FAIL` or `COVERED`. Published bundles retain the assumption names in the manifest and property report. Rust re-elaborates their embedded sources and checks the saved queries and traces. Temporal and state-dependent assumptions remain outside this slice.

The Windows suite exercises an assumed assertion failure and cover hit at sample one. Both Rust and C++ replay the resulting bundles. A replay regression changes only the final input and rejects the resulting assumption violation even though the state updates still match. The app suite passes 45 tests, the transition suite passes 30, and Rust Anything replay passes 18/18 with one C++ fallback. Formatting and strict Clippy pass. Formal engine readiness rises to 36% and proof checker/artifact readiness to 76%, for **29.90% (30% rounded)** overall.

## Wave 52 — Compound data-input assumptions

The native Property Directed Reachability (PDR) route accepts single-sample assumptions that compose unsigned data-input predicates with `!`, `&&`, and `||`. It also accepts same-width unsigned comparisons between input signals or between an input and a literal. The qualification excludes clock signals, state, signed operands, and temporal assumptions. The same predicate qualification applies to search, certification, and independent witness replay.

The Windows certificate matrix now covers 31 fixtures. Rust and C++ verify the Rust certificate for an invariant that relies on two compound input constraints, and both verify the failure and cover bundles from a second fixture. A replay regression rejects a change to a packed input in the terminal sample even though all recorded state updates still agree. The app suite passes 45 tests, the transition suite passes 30, and Rust Anything replay passes 18/18 with one C++ fallback. Formatting and strict Clippy pass. Formal engine readiness rises to 37%, for **30.10% (30% rounded)** overall.

## Wave 53 — Elaborating bounded sampled history

The Rust elaborator now constructs a complete model for the pipeline fixture with two assertions sharing `$past(input_bit, depth)` and a separate single-term nonoverlapped implication. It builds the sampled-data chain, the initialization and validity metadata, and both property automata. The supported history form uses one unsigned one-bit input and a shared constant depth from 1 through 256 in unguarded, single-sample assertions. Single-sample operands also support `|->` and `|=>` without history in either operand. Gated history, history inside an implication, and delayed sequences still use the reference. This work qualifies elaboration and T-IR serialization. Native proof search for the sampled-history pipeline remains open.

The pipeline's complete serialized T-IR matches the frozen C++ model byte for byte. The tests also check an overlapped implication directly against C++ and reject unqualified constructs. On Windows all 63 source-manager and 45 app tests pass. All 18 saved CLI replay cases now match with zero C++ fallbacks on that corpus. Formatting and strict Clippy pass. Frontend readiness rises to 13% and CLI readiness to 45%, for **30.40% (30% rounded)** overall.

## Wave 54 — Bounded checking of sampled history

The native `--bmc` assertion route checks the single shared bounded `$past` input chain from Wave 53. It validates the data and validity equations and constrains the frame-zero validity state to zero. The assertion contributes a failure obligation only on valid samples. Independent replay checks the validity initialization, state updates and first failing sample. Product bundle generation, implication solving, and unbounded proofs for models with sampled history remain outside this route.

Five Windows CLI runs on the original pipeline agree with C++ on bounded result, vacuity, boundary status and witness frame. `p_bad` reports a vacuous bounded pass through frame 1 and a replay-validated failure at frame 2 when the bound includes it. `p_safe` reports a nonvacuous bounded pass through frame 5. Regression tests reject an early failure claim, an altered validity trace, malformed validity metadata and an out-of-scope implication. The app, transition and model suites pass 46, 31 and 19 tests respectively. CLI replay passes 18/18 with zero fallback, and formatting and strict Clippy pass. Model and formal engine readiness rise to 16% and 38%, for **30.80% (31% rounded)** overall.

## Wave 55 — Bounded single-sample implications

The Rust `--bmc` assertion route now checks `antecedent |-> consequent` at the antecedent sample and `antecedent |=> consequent` at the next sample when both sides are single-sample predicates. Replay validates the first failing consequent sample against the trace. The CLI derives vacuity from reachable antecedents with a complete consequent window. A nonoverlapped attempt at the final sample remains incomplete even when earlier attempts were checked. The qualified implication route excludes history operands, `disable iff`, and multistep sequences. Temporal bundle generation and unbounded engines retain the reference path.

Ten Windows CLI runs across the original pipeline and a single-sample implication fixture match the C++ reference on bounded result, vacuity, boundary status, and any witness frame. The regressions distinguish a valid same-sample check from its next-sample counterpart and reject a pending attempt reported as a failure. The app and transition suites pass 46 and 32 tests. CLI replay passes 18/18 with zero fallback, and formatting and strict Clippy pass. Model and formal engine readiness rise to 17% and 39%, for **31.20% (31% rounded)** overall.

## Wave 56 — Fixed-delay linear assertions

The Rust frontend recognizes linear SVA assertion sequences with decimal `##N` delays, including `##0` and a leading delay. Native `--bmc` checks standalone assertions and overlapped or nonoverlapped implications with these sequences. The solver constrains complete attempts and reports an incomplete boundary when a later attempt extends beyond the bound. Replay checks all samples of the selected attempt. It reports the sequence start for a standalone violation or the consequent start for an implication violation, matching the reference convention. Delay ranges, repetition, history within timed sequences, temporal bundle generation, and unbounded reasoning for these sequences remain on the reference path.

The new Windows fixture emits byte-identical T-IR to the C++ implementation. Five CLI checks agree on bounded status, vacuity, boundary status and any witness label, including a failure that reports frame 2 but requires evidence through frame 4. Independent replay rejects both the truncated witness and an incorrect label. The app, frontend, source-manager and transition suites pass 47, 50, 63 and 32 tests. CLI replay passes 18/18 with zero fallback, and formatting and strict Clippy pass. Frontend, model and formal engine readiness rise to 14%, 18% and 40%, for **31.80% (32% rounded)** overall.

## Wave 57 — Exact consecutive repetition

Rust now parses and checks positive decimal `[*N]` on scalar terms in standalone assertions and implication operands. The bounded solver and trace evaluator account for all repeated samples before applying the next cycle delay. Query expansion has a one-million predicate evaluation budget. The CLI also derives activation for standalone assertions from the existence of a complete attempt, including an always-false assertion with `[*1]`. Ranged or nonconsecutive repetitions, zero counts, temporal bundle generation, and unbounded reasoning for these sequences remain outside this native route.

The expanded Windows fixture remains byte-identical to C++ in T-IR output. Ten CLI comparisons match status, vacuity, boundary and witness labels, including a nonoverlapped implication with repetition on both sides. Independent replay rejects a trace with a false sample in the repeated antecedent and a trace with a satisfied repeated consequent. The app, frontend, source-manager and transition suites pass 47, 50, 63 and 32 tests. CLI replay passes 18/18 with zero fallback, and formatting and strict Clippy pass. Frontend, model and formal engine readiness rise to 15%, 19% and 41%, for **32.40% (32% rounded)** overall.

## Wave 58 — Bounded consecutive repetition ranges

Rust now parses and checks positive decimal `[*m:n]` in standalone assertions and on either side of an implication. The bounded encoder merges match predicates when different repetition paths reach the same sample. It checks every eligible antecedent endpoint, including a shorter endpoint when the longest attempt is pending. An implication fails only when a complete consequent window has no matching length. Independent replay evaluates the same conditions on the concrete trace without invoking the SAT encoder. Zero counts, open-ended ranges, nonconsecutive repetition, temporal bundles, and unbounded temporal proofs remain outside this native route.

The expanded fixture emits byte-identical T-IR and matches all 15 Windows CLI comparisons with C++ for status, vacuity, boundary, and witness labels. The additional native regression exhaustively pins 5,704 short traces and compares both SAT and replay to independent enumeration, including converging paths with distinct enabling samples. Frontend, model and formal engine readiness rise to 16%, 20% and 42%, for **33.00%** overall.

## Wave 59 — Native version reporting and VCD export

The native Rust front door serves `--version` from paired build metadata, preserving the C++ build identity and exact output. A Windows integration test invokes the Rust executable without its C++ sibling and confirms native output. Explicit reference overrides, old mode and builds without paired metadata continue through the reference route. The source-build and native CMake recipes register the metadata dependency. Full CMake, installer, and Linux and macOS package runs remain open.

Native bounded checks can now write VCD for replay-validated failures and cover hits, using the default transitive capture or `--trace-all`. The writer preserves declared packed bounds directly from the lowered model. It leaves the destination absent when there is no witness. Existing destinations and combined output options remain on the reference path. On Windows, library tests match the C++ bytes for hierarchical capture and the CLI test matches three exported VCDs, including an ascending packed declaration. The output path test confirms that a project source cannot be overwritten. Native GUI, waveform import, and temporal bundle export remain open.

The Windows app suite passes 51 tests, the waveform suite passes 4, and CLI replay passes 18/18 with zero fallbacks. CLI readiness rises to 47%, waveform and debug readiness to 8%, and build readiness to 21%, for **33.55% (34% rounded)** overall.

## Wave 60 — Four-state combinational evaluation and same-sample disable

The Rust routes for the four-state development profile lower combinational models and evaluate supported unsigned logic and packed operations. Single-sample standalone and overlapped assertions can lower an input-only `disable iff` guard. The lowered predicate masks the attempt only when the guard is definitely one. X and Z do not mask it. The guarded fixture produces byte-identical T-IR against the C++ reference with the four-state commands, and the combinational fixture matches five complete JSON results with two-state and X/Z inputs. A Rust unit test evaluates both lowered guard forms over all four input values. Stateful guards, multi-sample guarded assertions, and four-state proof and replay generation remain on the reference paths. Frontend and model readiness each rise one percentage point, for **33.95%** overall.

## Wave 61 — Product BMC, VCD import, and Windows trace inspector

The native product `prove --engine bmc` path passes four Windows differential cases for direct bounded assertion passes, cover witnesses, and bounded cover misses. Its checked outcomes, exit codes, and stable JSON/progress fields agree with C++. Actual solver statistics, build identity, and timing and memory telemetry come from the native run. Product assertion failures still use the reference's automatic indexed witness bundle. Other option combinations and temporal assertions still route to the reference for this product command.

Ordinary `trace import-vcd` now emits the external non-formal display schema in Rust. External and Q3A-exported fixtures match C++ exactly. The Windows app also exposes `dev-gui-rust [file-or-bundle]`, backed by a standalone Win32 read-only inspector with VCD and integrity-checked trace previews. Three inspector tests exercise the hidden native window, including resize and Unicode paths. The app tests the same window through its command entry point. The regular `gui` route, plotted waveforms, session controls, and semantic bundle verification in the inspector remain open.

The Windows app suite passes 56 tests, the waveform suite 9, and the native inspector suite 3. Strict Clippy, formatting, and 18/18 recorded CLI replays pass. Linux and macOS builds remain unqualified at this checkpoint. Formal engine readiness rises to 43%, CLI readiness to 51%, and GUI/waveform readiness to 13%, for **35.05% (35% rounded)** overall.

## Wave 62 — Single-clock startup reset in bounded checking

Rust now lowers version-2 `reset SIGNAL active_low|active_high cycles N` directives for qualified single-clock two-state projects. The generated model constrains frame zero to the image of the reset sequence. Unforced inputs remain symbolic on every reset cycle. Later proof frames receive the original transition relation without startup reset levels. The Windows fixture with two reset inputs and differing cycle counts matches C++ byte for byte in T-IR and agrees on four bounded outcomes, including reset release, a symbolic initial value, and a cover hit. Replay rejects a modified frame-zero startup predicate. Explicit startup evidence bundles, PDR, induction, and event-mask reset schedules remain on the reference path. Frontend, model, and formal engine readiness each rise one percentage point, for **35.65%** overall.

## Wave 63 — Default product failure evidence and indexed trace windows

The qualified native `prove --engine bmc` route now emits a default bundle on an assertion failure. The bundle holds source/model identity, the saved query, the JSON witness, capture metadata, and an indexed Q3ATRC1 trace. Capture metadata and indexed bytes match the frozen C++ oracle. C++ verifies the archive and rejects an altered index even after its artifact and manifest hashes are repaired. The Rust entry point continues to call C++ to verify the indexed attachment against the replayed witness.

The native `trace window` route reads Q3ATRC1 and Q3ATRC2, selects named signals in argument order, and seeks to the relevant 256-frame blocks. The app checks a native product witness with the native and C++ window readers. Additional Rust/C++ comparisons cover a window crossing a block boundary with a 70-bit signal. The reader tests confirm unselected records are skipped. CLI readiness rises to 54% and proof/artifact readiness to 77%, for **36.10%** overall.

### C++ oracle replay issue observed while testing indexed traces

The checked fixture drives `toggle` with a constant in `rust/waveform/tests/fixtures/indexed.sv:6`. Replacing that assignment in a temporary copy with `always_ff @(posedge clk) toggle <= ~toggle;` exposes a C++ replay error on some bounds. The assertion `p_fail` reads only the constant nonzero 70-bit output and should yield a frame-zero witness with a valid toggle sequence. At bounds 255 and 258, the C++ executables for commits `623b4769` and `e66405ae` instead return exit 1 and `Q3A_BMC_REPLAY_ERROR next-state equation replay mismatch for 'toggle' at frame 0` for `--bmc ... --property p_fail --frames N --bundle-dir DIR`. The `e66405ae` executable validates the same fixture at bound 128, fails at 129, and still fails at 258 with `--trace-all`. The cause and behavior of a fresh current-source C++ build remain unverified.

## Wave 64 — Native Windows waveform plotting

The experimental `dev-gui-rust` inspector now draws up to eight VCD tracks against the actual timestamps, with zoom and previous/next window controls. It gives X and Z distinct display styles. Hidden Win32 tests exercise painting to a bitmap, a visible waveform pixel, navigation, resize, and read-only output. Bundle traces are still displayed as text, and the regular `gui` command and installer are unchanged. GUI and waveform readiness rises to 19%, for **36.70% (37% rounded)** overall.

The integrated Windows application passes 58 tests and all 18 recorded CLI replays without fallback. The source-manager, transition, waveform, and native inspector suites pass 63, 32, 12, and 6 tests respectively. Formatting and strict Clippy pass. The host build hit both paging-file and disk limits in the first regression attempt. Removing two generated Rust build caches and retrying with one build job and no debug information recovered the qualification without changing Windows settings.

## Wave 65 — Finite delay ranges in bounded assertions

Rust lowers decimal `##[m:n]` with inclusive finite bounds into a true predicate spanning the legal endpoints of the gap. Equal bounds use a single fixed delay. The same representation as the C++ model lets the native bounded engine and independent replay handle leading ranges, positive repeats mixed with ranges, and both implication kinds. The Windows fixture produces byte-identical T-IR and seven matching CLI results. Replay checks both early and late matches. An additional oracle enumerates 340 pinned short traces against the SAT query and replay to establish existential consequent matching after the full window fits. Unbounded and nondecimal range syntax stays on the reference path. Frontend, model, and formal engine readiness rise to 19%, 23%, and 45%, for **37.30%** overall.

## Wave 66 — Independent indexed witness verification

Rust now verifies the indexed trace and capture metadata of qualified Rust-authored `BOUNDED_FAIL` archives. The verifier regenerates the saved query, independently replays the JSON witness, compares each indexed signal value and width across all recorded frames, and regenerates the canonical capture selection from the model. Rust and C++ both accept the Windows bundle and reject divergent indexed data or capture metadata even after the changed hashes are repaired. Rust also rejects a capture artifact retagged as unrelated metadata. Indexed C++ archives and formats outside this qualification still use the reference route. Proof/artifact readiness rises to 80%, for **37.75%** overall.

## Wave 67 — Native HTML VCD viewer and indexed Windows plotting

The native `trace view-vcd` route emits the self-contained HTML viewer with signal selection and pinning, sample and change navigation, and value tooltips. Two Windows tests compare the raw HTML bytes with C++, and an adversarial-name regression confirms that script delimiter text is kept as data. The experimental Windows Rust inspector plots direct Q3ATRC files and integrity-checked bundle witnesses, reading the displayed signals and current frame window. It marks the candidate frame. Bundle snapshots have a 32 MiB cap; the preview labels integrity checking separately from formal verification. Hidden Win32 smoke exercises real indexed waveform drawing, including an actual product witness, and the existing VCD path. The standard GUI and cross-platform release packages remain open.

The app passes 61 tests and 18/18 recorded CLI replays. The waveform and native inspector suites pass 16 and 7 tests. Strict Clippy and formatting pass. CLI readiness rises to 56% and GUI readiness to 23%, for **38.35% (38% rounded)** overall.

## Wave 68 — Bounded standalone temporal cover

The Rust lowering supports fixed delays, finite decimal ranges, and bounded positive repetition in standalone cover sequences. A fixture containing four cover forms matches the frozen C++ T-IR byte for byte. A cover is satisfied as soon as a complete matching path fits inside the explored prefix, even when the maximum delay extends past that prefix. Rust independently replays each reported witness and verifies its completion sample. A bounded miss requires checked DRAT and reports `UNKNOWN` in `--bmc` or `BOUNDED_COVER_MISS` in `prove --engine bmc`.

Eight low-level runs and four product runs match C++ on outcome, window markers, and witness frames where applicable. Product runs also match the feasibility fields and exit codes. Temporal bundle generation, implication covers, unbounded delays, and temporal history guards remain outside this qualification. Frontend, model, formal engine, and CLI readiness rise to 20%, 24%, 47%, and 57%, for **39.25%** overall.

## Wave 69 — Verify compatible indexed C++ BMC archives

Rust recognizes indexed C++ failure bundles when it can recompile the source snapshot to the saved T-IR and regenerate the C++ query byte for byte. It independently replays the witness, checks indexed signal values and canonical compatibility JSON, and validates the capture selection against the model. Two C++ fixture bundles at 2 and 8 transitions pass. Hash-consistent capture edits are rejected. Bundles with a different CNF layout or stored VCD still use the C++ verifier. Proof and artifact readiness rises to 82%, for **39.55% (40% rounded)** overall.

On Windows the application, transition, source-manager and bundle suites pass 63, 33, 64 and 10 tests respectively. A preexisting externally supplied bundle-inventory test remains ignored. The application replays all 18 recorded CLI cases without delegation. Native `--verify-bundle` revalidates both C++ witnesses with the fallback executable unavailable.

## Wave 70 — Temporal cover evidence lifecycle

Finite standalone cover now supports explicit bundle output from `--bmc` and `prove --engine bmc`. A successful match gets a replayed JSON witness, indexed trace, and capture metadata. A bounded miss retains the exact query and a checked DRAT proof. On reopening, Rust recompiles the source snapshot, regenerates the query, checks the boundary against the sequence horizon and validates the stored evidence. Mismatched boundary claims fail even with a repaired manifest checksum.

Five Windows fixture runs cover both command forms, a short-window cut-off, a genuine bounded miss, and a zero-delay sequence. The bundle claims and T-IR match C++ for all five. The three Rust hit archives also pass replay in the reference verifier. Rust proof and artifact readiness rises to 84%, and CLI readiness rises to 60%, for **40.15%** overall.

## Wave 71 — Verify stored VCD in compatible indexed C++ bundles

Rust retains packed ranges from the recompiled RTL, regenerates VCD from the replayed witness and archived signal selection, and compares the stored bytes. It streams the comparison and limits the stored VCD to 8 MiB. Two packed fixtures have exact C++ query parity and pass with explicit selection or capture-all. Repaired-hash waveform value and declaration-range edits fail in both implementations. Larger archives or different historical CNF layouts continue to use the reference verifier. Proof and artifact readiness rises to 86%, for **40.45%** overall.

## Wave 72 — Native Q3A VCD round-trip import

`trace import-vcd FILE --q3a-roundtrip` validates Q3A exporter signatures, the 1 ns timescale, contiguous samples, complete initial values, and sampling events. Four signature variants produce byte-identical display JSON in Rust and C++. Eleven invalid inputs preserve the existing exit code and diagnostics through the reference path. Display JSON retains `formal_evidence: false`. CLI readiness rises to 62%, for **40.65% (41% rounded)** overall.

Windows regression passed 65 application tests, 64 source-manager tests, 16 waveform tests, and 10 bundle tests. The preexisting external bundle-inventory test remains ignored. All four crates passed strict Clippy and formatting. Rust verified and round-tripped the 2- and 8-transition C++ VCD examples without a fallback executable. All 18 saved CLI cases replayed without delegation.

## Wave 73 — Bounded cover implications

Rust lowers and evaluates finite linear `cover property` with overlapped and non-overlapped implication. A hit requires both the antecedent and the consequent to match. The witness points to the completion sample of the consequent, including short complete paths inside a truncated maximum window. Six source forms match the frozen C++ transition model byte for byte. Nine CLI cases agree with C++ on hit or miss, boundary and witness sample. Native bundle tests cover both outcomes, exact source recompilation, and forged boundary rejection. Product `disable iff` remains on the existing profile policy. Its event-driven and four-state development semantics require separate qualification.

Frontend, model, formal engine, and CLI readiness rise to 21%, 25%, 49%, and 63%, for **41.55%** overall.

## Wave 74 — Verify compatible indexed C++ cover archives

Rust verifies a C++ indexed cover archive when its embedded sources recompile exactly and the canonical query matches. It validates capture/index metadata and independently replays the saved cover through the consequent completion sample. The hit verifier constructs the query for comparison without rerunning the SAT solver. Three C++ implication cover archives match exactly and verify natively. Three other valid archives use the C++ verifier because their clause layouts differ. Proof and artifact readiness rises to 88%, for **41.85% (42% rounded)** overall.

The Windows tests include 680 exhaustively enumerated trace assignments across ranged-consequent and repeated-operand examples, compared against both SAT and independent replay. The application, source-manager, transition, and bundle suites pass 68, 65, 34, and 10 tests respectively. All 18 recorded CLI cases replay without delegation. The externally supplied bundle-inventory test remains ignored.

## Wave 75 — Bounded checks under input assumptions

Rust now lowers single-sample assumptions on primary data inputs for the bounded check routes. It encodes initial conditions, transitions, and assumptions at every observed sample in a separate feasibility query. A SAT assignment is independently replayed. A DRAT-checked contradiction reports `INCONSISTENT_MODEL_OR_ASSUMPTIONS` and skips the property query. Both the low-level command and `prove` match the frozen C++ disposition, including exit codes, vacuity, and boundary labels. Assumptions on clocks, internal state or temporal assumptions remain outside this qualification.

Frontend, model, formal engine, and CLI readiness rise to 22%, 26%, 51%, and 64%, for **42.75%** overall.

## Wave 76 — Revalidate Rust BMC evidence with assumptions

The product route can create Rust bundles for a bounded assertion pass or failure, and for a cover witness or bounded miss under feasible input assumptions. The verifier recompiles the archived source, checks the assumption inventory against the model and property report, and regenerates the exact query. It independently checks stored DRAT for passes and misses, and replays witnesses under all assumptions. Tests reject a modified assumption inventory even after the manifest hash is recomputed. Explicit contradiction bundle output and verification of legacy C++ assumed archives still use the reference executable. Proof and artifact readiness rises to 90%, for **43.05% (43% rounded)** overall.

The Windows application, source-manager, transition, and bundle suites pass 70, 66, 35, and 10 tests respectively. Formatting and strict Clippy pass for all four crates. All 18 recorded CLI cases replay without delegation. The externally supplied bundle-inventory test remains ignored.

## Wave 77 — Finite temporal input assumptions

Rust now lowers finite standalone sequences and implications over primary data inputs for bounded checking. The encoder constrains fully observed attempts and preserves the incomplete-boundary flag. Independent replay checks each complete antecedent match whose consequent fits, including shorter matches while a longer possible match is pending. Six input forms produce exact T-IR parity and six product runs match C++ on result, exit code, feasibility, and boundary. Regressions cover the change from an open attempt to a contradiction, and native hit, miss, pass, and failure evidence under temporal assumptions.

Unbounded, internal-state, and event-driven assumptions retain their prior routing. Frontend, model, formal engine, and CLI readiness rise to 23%, 27%, 53%, and 65%, for **43.95%** overall.

## Wave 78 — Native BMC environment contradiction bundles

`--bmc` and `prove --engine bmc` can now publish explicit contradiction bundles. The saved feasibility CNF omits the property goal and includes a checked DRAT artifact under the same bundle schema. The Rust verifier recompiles the source and independently checks the query identity, temporal boundary and proof. Tests show a bounded pass before a conflicting temporal assumption closes and a contradiction at the next sample. A forged property-query classification is rejected even after manifest hash repair. Legacy C++ contradiction archives still take the reference path. Proof and artifact readiness rises to 92%, for **44.25% (44% rounded)** overall.

Windows regression passed 72 application tests, 67 source-manager tests, 36 transition tests, and 10 bundle tests. The external bundle inventory test remains ignored. All 18 recorded CLI cases replayed without delegation.

## Wave 79 — Bounded assumptions over RTL state and driven signals

Rust now lowers finite bounded assumptions reading unsigned state and combinational data signals. In the bounded solver these assumptions constrain the signal values produced by the RTL equations. Independent replay checks the same values at each applicable sample. The source fixture matches frozen C++ T-IR byte for byte. The Windows CLI compares assertion passes and failures, temporal cover and bundle revalidation, including a trajectory in which the state assumption and final unconstrained input differ. Native `--lower-project` now exposes the qualified assumed models. Relative product bundle destinations are reported as absolute paths, matching the C++ command.

The PDR assumption gate retains its direct input-only qualification. Frontend, model, formal engine, and CLI readiness rise to 24%, 28%, 54%, and 66%, for **44.95%** overall.

## Wave 80 — Revalidate compatible legacy C++ contradiction bundles

Rust now revalidates low-level C++ contradiction archives when the source snapshot reproduces the exact T-IR and the bounded feasibility CNF is byte-identical. It generates and independently checks a new DRAT proof because these C++ bundles store the query without a proof. The CLI reports regeneration distinctly from acceptance of a stored artifact. Fixtures with an initial state fixed low and an assumption requiring it high match at zero and one transitions. A longer prefix with a different CNF layout and archives with a saved run configuration continue through the C++ verifier. Proof and artifact readiness rises to 93%, for **45.10% (45% rounded)** overall.

The Windows application, source-manager, transition and bundle suites pass 74, 68, 37 and 11 tests respectively. The external bundle inventory test remains ignored. All 18 recorded CLI cases replay without delegation.

## Wave 81 — Validate legacy BMC run configurations

Rust checks the archived run configuration in compatible C++ contradiction bundles against the manifest, source roster, property, assumptions, and query bound. A changed transition count is rejected after all linked hashes are repaired. Revalidation still requires exact Rust/C++ T-IR and feasibility CNF parity plus independently checked DRAT. Archived induction and PDR run configurations use their reference verifiers. Proof and artifact readiness rises to 94%, for **45.25%** overall.

## Wave 82 — Property inventory from the Rust transition model

The native inventory reads the lowered model for bounded supported projects, including temporal assumptions and sampled history. One signal index per model resolves the declared signal names behind generated history stages. The bundle writer uses the same index. Text and JSON elaboration accept the qualified assumption models after complete Rust lowering. CLI readiness rises to 68%, for **45.45%** overall.

## Wave 83 — Windows Rust debugger layout controls

The experimental inspector handles F11 and Esc through a Win32 accelerator table and restores the saved window placement and styles. A draggable waveform divider keeps its relative position after resize, within pane limits. Hidden smoke tests exercise accelerator dispatch, resize, and drag. The standard product GUI still uses C++. GUI readiness rises to 27%, for **45.85%** overall.

## Wave 84 — Native release archive verification

`q3aformal-install --verify-only --assets-dir DIR` selects the archive for the host OS and CPU and streams SHA-256 verification against `INSTALL_SHA256SUMS`. It supports the current and historical Windows package names and selects the corresponding Linux and macOS names. Tests exercise valid, missing, duplicate, and incorrect checksums. The Rust command performs no extraction or installation. Windows runtime validation covers the local preview asset; Linux/macOS runtime qualification and a native install transaction remain open. Delivery readiness rises to 25%, for **46.05% (46% rounded)** overall.

On Windows, the application, source manager, model, bundle, and native inspector passed 78, 68, 19, 11, and 7 tests respectively. The external bundle inventory test remains ignored. All 18 recorded CLI cases replayed without delegation. The verification command accepted the local `q3aformal-windows-x64-development-preview-r16.zip` checksum. The native CLI also reported verified configuration and regenerated DRAT for a frozen C++ product contradiction archive without a fallback executable.

## Wave 85 — Local source browsing in the Windows Rust inspector

The experimental Windows inspector opens a project directory in a native tree view. It lists each directory when expanded, navigates directories before regular files, and previews selected source in the read-only pane. The loader rejects path escapes and reparse points and caps text and binary previews. A hidden Win32 test expands an RTL directory, selects a Unicode-named source file, and verifies the preview and unchanged source bytes. GUI readiness rises to 31%, for **46.45%** overall.

## Wave 86 — Rust debug session format

The session codec reads C++ schemas 1 and 2 and emits canonical schema 2. It validates bundle and trace identity, frame and viewport limits, selected signals, saved groups, and markers. Reads and encoded output have a 4 MiB limit. Tests check canonical field order, schema-1 defaults, and invalid state. Native window controls for opening and saving sessions remain open. GUI readiness rises to 34%, for **46.75%** overall.

## Wave 87 — Archive verifier in source builds

The Windows source-build script places the Rust archive verifier beside the sourcecheck executable. The Unix CMake build stages it with the proof checker and includes it in the install target. Windows package payload selection and the Python installer retain their existing paths. PowerShell parsing and the Rust verifier tests pass; fresh source-package builds and archive extraction in Rust remain open. Build and delivery readiness rises to 28%, for **46.90% (47% rounded)** overall.

Windows regression for waves 85–87 passed 78 application tests and 14 native inspector tests. Both crates passed strict Clippy; all 18 recorded CLI cases replayed without delegation.

## Wave 88 — Atomic debugger session persistence

Rust validates the new session before staging it. The save path only replaces an existing compatible session and uses a flushed sibling staging file and Win32 replacement. Tests exercise new saves, schema-1 replacement, foreign-session rejection, and staging cleanup. GUI readiness rises to 36%, for **47.10%** overall.

## Wave 89 — Verified BMC sessions in the Windows Rust inspector

The Rust front door enables session controls after indexed BMC counterexample or cover evidence has been replayed with saved-CNF regeneration and exact source-to-T-IR recompilation. Session attachment checks the exact manifest and selected archive artifact identities. The window restores the C++ viewport bounds, ordered tracks, radix, cursor, and markers. The codec preserves groups and source locations. Loose traces and other profile bundles remain inspection-only. Full debugger cutover, interactive signal and marker editing, and archived project browsing remain open. GUI readiness rises to 41%, for **47.60% (48% rounded)** overall.

Windows smoke coverage includes a complete Rust BMC cover run at 42 transitions and a save and restore of the frame-40 witness through the native window with zero delegation. Windows testing passes 79 app tests, 18 native inspector tests, and 9 bundle unit tests. The C++ bundle differential passes legacy indexed BMC witness and exact-query contradiction cases. One C++ external inventory test is opt-in and remains ignored. Strict Clippy passes for the app, inspector, and bundle crates. All 18 recorded CLI cases replay without delegation.

## Wave 90 — Source-snapshot tree in the Rust inspector

The Win32 inspector presents the verified bundle source inventory as a read-only project tree, expands the root and RTL folder, and loads descendants as requested. The preview matches C++ snapshot ordering and uses the archived bytes. It retains a 2 MiB prefix and verifies the full digest against the inventory, including bytes outside the retained region. Linux and macOS continue to use the offline debugger. GUI readiness rises to 44%, for **47.90%** overall.

## Wave 91 — Archived source restore and shared bundle inventory

Session restore selects the saved line from the bundle snapshot alongside the waveform. The bounded evidence verifier shares the inspector's already checked inventory and still checks each artifact it reads, eliminating a duplicate full inventory scan when the GUI opens eligible witness bundles. The Win32 smoke covers a Unicode source name and assertion selection. The end-to-end BMC cover smoke removes the live fixture source before reopening the result and restores both the expected waveform and archived assertion line. GUI readiness rises to 46%, for **48.10%** overall.

On Windows, 79 application tests, 20 inspector tests, 9 bundle unit tests and 2 C++ bundle comparisons pass. One external inventory fixture remains opt-in. All 18 recorded CLI cases replay with zero delegation. Strict Clippy passes for the app and inspector.

## Wave 92 — Interactive witness and markers

The experimental Win32 Rust inspector uses the plotted frame geometry to move the session cursor on a click. A Waveform menu jumps to the witness and archived assertion source, toggles markers with the existing 128-marker limit, wraps navigation across markers, and cycles hexadecimal, binary and unsigned decimal. Cursor-only edits and marker toggles keep the current window without rereading trace lanes. GUI readiness rises to 50%, for **48.50%** overall.

## Wave 93 — Native signal selection for verified sessions

The Waveform menu opens a native filtered list of the indexed trace signals. Applying the selection preserves the retained lane order and appends new selections in trace dictionary order up to the session's 16-lane limit. The waveform replaces the lane set only after reading all requested lanes successfully. GUI readiness rises to 54%, for **48.90%** overall.

On Windows, all 25 inspector tests and 79 application tests pass. Hidden Win32 tests drive pointer-to-frame selection, menu dispatch, and native signal-picker filter and Apply/Cancel handling. Strict Clippy passes for both crates. All 18 recorded CLI cases replay with zero delegation. Visible desktop acceptance remains open.

## Wave 94 — Indexed signal change navigation

The Rust trace reader finds the previous or next value change strictly outside the cursor. It reads the requested signal only, keeps constant per-block search state, skips repeated block anchors, and verifies records in each block it visits. The Win32 canvas focuses a clicked signal lane and its menu recenters the waveform on the matching change. Navigation covers indexed values. Synthetic sampling-event lanes remain open. A C++ oracle built from the reference indexed reader matched the 12 search cases asserted by the Rust regression, including boundaries between 256-frame blocks. GUI readiness rises to 58%, for **49.30%** overall.

## Wave 95 — Signal group editing and persistence

The Rust inspector can name and replace a nonempty current selection, use an existing group to restore the selected signals in order, and save the groups in a compatible session document. The Win32 dialog preserves exact names within the C++ 80-byte UTF-8 limit. Hidden Win32 tests exercise name validation, Apply/Cancel, and restoring the ordered group into the waveform before a session save. GUI readiness rises to 62%, for **49.70%** overall.

Windows regression passed 27 inspector tests, 18 waveform tests and 79 application tests, with strict Clippy for all three crates. All 18 recorded CLI cases replayed without delegation.

## Wave 96 — Archived signal declarations and native branding

The bounded witness resolver retains signal declaration locations only when the corresponding RTL source is in the verified snapshot. The Win32 Waveform menu shows the focused signal's declaration and retains that location in the saved session. A hidden Win32 test distinguishes the declaration line from the assertion line and checks the selected text range. The wide toolbar embeds and draws the same bitmap as the C++ debugger. GUI readiness rises to 66%, for **50.10%** overall.

## Wave 97 — Product PDR command defaults

The Rust product PDR route accepts the documented default depth of 32 and query budget of 10,000 for supported invocations with an evidence directory. It also accepts reordered engine options and explicit zero feasibility frames. Its native search work cap remains 16 levels, with unsupported or unfinished capped searches delegated to C++. The focused positive case verifies parity against the C++ reference and compares all three certificate CNFs. Engine readiness rises to 55%, for **50.30%** overall.

## Wave 98 — Windows package with Rust verifier

The Windows inventory reader recognizes the exact schema 4/5 payloads and accepts a separate schema 6/7 roster containing the Rust archive verifier. The runtime audit qualifies its known system DLL set and runs archive checksum verification using the executable extracted from the candidate ZIP with an isolated PATH. Windows preview schema 3 and synthetic schema 4–7 ZIPs pass verification and mutation checks. Python staging accepts the Windows payload and sets executable permissions for the optional Rust verifier and C++ companion in synthetic Unix packages. Full source release packaging, Unix platform runs, and Rust extraction remain open. Delivery readiness rises to 33%, for **50.55%** overall.

Windows regression passed 27 inspector tests, 12 bundle tests and 80 application tests. The PDR suite passed all nine tests after the last parser edit. Strict Clippy passed for all three crates, and all 18 recorded CLI cases replayed without delegation. One external C++ bundle inventory fixture remains opt-in.

## Wave 99 — Flat packed struct lowering and independent replay

The Rust product lowerer now admits module-local flat unsigned packed structs with whole-vector assignment and whole-field reads in combinational designs. Both native BMC and PDR model entry points reproduce the complete reference T-IR, including source coordinates at the member identifier. The independent bounded evaluator checks concatenation and constant packed selection so product BMC can replay the environment before publishing a result. Nested structs, enum aliases, procedural aggregate updates and broader PDR product coverage remain open. Frontend readiness rises to 26% and model readiness to 29%, for **51.15%** overall.

## Wave 100 — Product induction defaults and automatic selection

Eligible Rust k-induction commands accept the documented implicit k=1 and explicit automatic engine selection with induction options, including the option order accepted by the reference in auto mode. Rust and C++ produce the same result and both check base and step proof obligations on the qualified fixture. The native depth cap stays at eight. The induction algorithms still use different exact CNFs. Engine readiness rises to 56% and CLI readiness to 69%, for **51.45%** overall.

## Wave 101 — PDR run-configuration verifier parity

Rust emits the exact-byte SHA-256 identity of validated PDR run-configuration records, matches the frozen C++ status output for the qualified record, and retains certificate-only output for legacy records. File reads and proof-checker memory are bounded. Independent proof readiness rises to 95% and CLI readiness to 70%, for **51.70%** overall.

## Wave 102 — Native Windows ZIP installation

Rust `q3aformal-install --prefix NEW_DIR --assets-dir DIR` selects and verifies the Windows x64 release ZIP, checks its directory and entry bounds, extracts into a sibling staging directory, checks required programs and publishes the new installation without replacement. A locked archive handle ties extraction to the verified bytes. Rust and Python installed all 19 files of the real R16 Preview ZIP with matching digests; the extracted sourcecheck and proofcheck reported their versions, and a repeat install was rejected with the files intact. The Windows packaging audit now includes the same native install operation. Unix extraction, a static-CRT release rebuild of the new installer, and release packaging qualification remain open. Delivery readiness rises to 44%, for **52.25%** overall.

Windows regression passed 69 source-manager tests, 37 transition tests, and 84 application tests, including strict Clippy for the affected crates. Both packed-struct assertions matched the C++ `BOUNDED_PASS` outcome at three transitions with no Rust delegation. All 18 recorded CLI cases replayed without delegation.

## Wave 103 — Rust USTAR installation for Linux and macOS

The Rust installer recognizes the qualified Linux x64 and macOS x64/arm64 archives. It streams the CPack gzip/USTAR payload, validates header checksums, member types, bounds, paths and the gzip trailer, and shares the same staging transaction with the Windows ZIP installer. Linux and macOS use native no-replace publication and mark the packaged executables executable. An anonymous archive snapshot keeps extraction bound to the Unix bytes verified by SHA-256. On Windows, the same Rust TAR reader extracted all three retained real distribution archives and matched every file from an independent Python installation. The Ubuntu and macOS workflows stage both installations, compare their contents, check execution permissions, and run product qualification from the native-installed tree. Those hosted jobs have not run against these changes. Delivery readiness rises to 58%, for **52.95%** overall.

## Wave 104 — Packed enum constants in comparisons

The product lowerer accepts implicit members of module-local unsigned packed `enum logic` and `enum bit` types as constants in equal-width comparisons in its gated combinational subset. It still declines enum variable storage and implicit vector-to-enum assignment. Rust T-IR emits scalar parameter values as JSON integers, preserving quoted wide values and null arrays, which matches the C++ serializer. The positive fixture matches the complete frozen C++ T-IR. Frontend readiness rises to 28% and model readiness to 30%, for **53.55%** overall.

Windows testing passed 89 app tests, 70 source-manager tests, and 19 model tests, with strict Clippy for all three crates. The enum assertion matched frozen C++ `BOUNDED_PASS` at three transitions with no Rust delegation. All 18 recorded CLI cases replayed without delegation.

## Wave 105 — Fixed unsigned packed shifts

The Rust product frontend accepts `<<`, `>>`, `<<<` and `>>>` on qualified unsigned two-state packed vectors with fixed nonnegative distances. Lowering preserves the width of the left operand. The bounded engine and independent witness replay use zero fill, including when the distance reaches or exceeds the vector width. The fixture matches frozen C++ Transition Intermediate Representation (T-IR) byte for byte. Four bounded pass cases and one bounded counterexample match the frozen CLI. Independent Rust replay validates the counterexample at frame 0. Runtime shift distances, signed left operands, and four-state shifts remain on the reference path. Weighted progress reaches **54.75%**.

## Wave 106 — Same-type packed enum assignments

The Rust combinational frontend handles local packed enum variables driven by a continuous whole-signal assignment from a member or signal of the same enum type. It declines implicit vector-to-enum and different-enum assignments. The positive fixture matches frozen C++ T-IR byte for byte, and `p_busy` matches the frozen C++ bounded pass at three transitions. Weighted progress reaches **55.35%**.

## Wave 107 — Automatic selection of qualified PDR proofs

The Rust product CLI routes an explicit `prove --engine auto` request to its existing qualified Property Directed Reachability (PDR) implementation when PDR-only options produce the reference `unbounded_reachability` selection. The regression compares the selection metadata and the three certificate queries with frozen C++. Manifest-selected defaults and conflicting or unsupported options stay on the reference path. Weighted progress reaches **55.65%**.

Windows verification passed 72 source-manager, 37 transition, and 89 application tests. Strict Clippy passed for the affected crates. Six CLI checks for Waves 105–106 matched the frozen C++ status and exit code without fallback, and all 18 recorded Rust Anything replay cases ran without fallback.

## Wave 108 — Runtime unsigned packed shifts

The R0.10 Rust frontend supports direct unsigned packed signals as the distance for `<<`, `>>`, `<<<`, and `>>>`. The encoder applies conditional power-of-two shifts and zeroes the result for oversized counts. The witness replay evaluates the shift independently from the encoder. Source snapshots now parse using the manifest's qualified released profile, so the product can create and verify the associated Rust bundles. The fixture matches frozen C++ T-IR byte for byte. Six bounded pass cases and one replay-validated counterexample at frame zero match the frozen C++ outcomes and exits. All seven Rust bundles verify without delegation. Rust and C++ save different CNF bytes and each verifies its own bundle. The legacy R0.9.1 command still reports the same unsupported diagnostic through C++. Compound runtime distances, signed operands, and four-state shifts remain outside this increment. Weighted progress reaches **56.95%**.

## Wave 109 — Manifest-selected PDR proofs

Qualified R0.9.1 product proofs select native Rust PDR when the project manifest chooses PDR or supplies the qualified automatic profile. The CLI honors the effective depth and preserves engine-selection metadata. Four differential runs matched the C++ conclusions and effective depths, with twelve byte-identical certificate-query comparisons. The frozen C++ verifier independently accepted the four Rust-generated certificates. Duplicate or malformed depth and conflicting engine options remain on the reference route and preserve their diagnostics. Weighted progress reaches **57.45%**.

## Wave 110 — Product Windows witness viewer

The product command `gui <bundle-directory>` opens supported Windows witness bundles with the Rust native viewer after re-lowering the archived source, regenerating the query, and replaying the witness. Loading another bundle inside the native window applies the same checks and preserves the current display if the selected bundle is unsuitable. A hidden Rust window and the frozen C++ debug command agreed on the property, source location, and witness at frame 40 in a 42-transition cover bundle. Three Windows GUI tests passed, including exact reference error behavior for an invalid path. Actual interactive operation and the no-argument GUI remain open. Weighted progress reaches **57.85%**.

## Wave 111 — Target-aware Unix packaging

CMake uses the requested target architecture for Cargo outputs and CPack archive naming and separately builds the identity generator for the build host. The workflows check the architectures of all four shipped executables. The macOS workflow also configures an Intel target from an Apple silicon runner to check the selected output paths. Locked dependencies resolved offline for Linux x86-64 and macOS arm64/x86-64, and the Rust host identity generator ran on Windows. Native Unix CMake, linkage, packaging and installed-runtime verification are still pending. Weighted progress reaches **57.95%**.

The integrated Windows build passed 73 source-manager tests, 37 transition tests, and 92 application tests. Strict Clippy and formatting checks passed. All 18 recorded CLI replay cases ran without fallback.

## Wave 112 — Unsigned packed exponentiation

Rust handles direct equal-width unsigned assignments with `**` under R0.10. The base is a signal of at most 16 bits, and the exponent is a signal or an explicitly sized literal of at most 8 bits. The encoder applies repeated squaring modulo the assignment width; independent replay checks the result. The fixture matches frozen C++ T-IR exactly, and three bounded pass cases plus a frame-zero replayed counterexample match frozen C++ without delegation. Signed operands, widened/nested contexts, R0.9.1, and coexistence with division/remainder remain on the reference path. Weighted progress reaches **58.75%**.

## Wave 113 — Standalone source parsing

The product `--parse <file>` command reports supported module-only files directly from the Rust frontend after consuming the entire token stream. Rust also emits the frozen reference diagnostic for a missing file or a lexical error. Five differential cases match frozen C++ exit codes, standard output and errors. Unqualified valid syntax and unexpected tokens outside modules still reach the C++ parser. Weighted progress reaches **59.05%**.

## Wave 114 — Open the Windows product debugger empty

The Windows command `gui` starts the native Rust window with no bundle. **Open bundle** accepts a manifest and loads a qualified witness into the same window after checking the source model, query and trace. For bundles outside the Rust verifier's coverage, the product opens the reference debugger in a separate window. A hidden-window regression starts empty, verifies F11/Esc, opens the archived witness, and saves exactly the same session as direct opening, with the reference executable deliberately unavailable. The frozen C++ empty-window qualification also passed on its corresponding cover bundle. Visible interactive testing and the full reference debugger feature set remain open. Weighted progress reaches **59.55%**.

The integrated Windows build passed 74 source-manager, 37 transition, and 94 application tests. All 18 recorded CLI replay cases ran without fallback.

## Wave 115 — Signed integer parameters for packed widths

The Rust frontend lowers qualified single-module packed dimensions derived from signed `int` or `integer` parameters and localparams. Decimal manifest overrides are supported. The default and override fixtures match frozen C++ T-IR byte for byte. Four bounded runs match the reference outcomes, and their native Rust bundles verify without delegation. A valid arithmetic override still produces identical reference output through the C++ path. General parameter expressions, typed unsigned parameters, hierarchy, four-state semantics and PDR parameterization remain open. Weighted progress reaches **60.35%**.

## Wave 116 — PDR with registers sampling data inputs

The product PDR engine accepts direct unsigned equal-width data inputs as registered next-state expressions within its existing model limits. Two three-bit registers taking the same arbitrary sample prove equality with three byte-identical certificate queries and independent validation by C++. Two independent data inputs yield a replayed frame-one counterexample in both implementations. Clock-as-data continues to delegate. Weighted progress reaches **60.75%**.

## Wave 117 — Native HTML debug for verified bounded witnesses

`debug <bundle>` can generate the reference HTML using Rust for qualified Rust-authored indexed bounded witness bundles. It checks integrity, recompiles the archived model, regenerates the saved query and replays the witness. The complete HTML matches frozen C++ byte for byte for a covered property and a bounded counterexample, with no fallback. The `--group` option and other unqualified modes continue through C++. Weighted progress reaches **61.25%**.

## Wave 118 — Standalone Cargo version report

A plain Cargo build now serves `--version` without a C++ reference executable. The Rust report preserves the product JSON schema and identifies the current executable by the same SHA-256 digest used by Rust proof run records. Embedded paired builds retain the version bytes from the frozen reference, and an explicit reference override retains delegation. The standalone CLI and paired compatibility tests both passed in their respective configurations. Weighted progress reaches **61.45%**.

The Rust branch now runs installed-binary checks on Ubuntu x86-64 and macOS arm64/x86-64. The first hosted attempt exposed a Unix file-lock error conversion, a Linux cgroup string-lifetime error, and a macOS integer-type mismatch in the C++ fallback's trace writer. Ubuntu compiled after the two Rust fixes. CTest then identified two missing source regression scripts and a reset schedule check that compared hexadecimal values as text. The scripts and the radix-independent check are included in the next attempt. Native Unix qualification receives credit after the hosted jobs pass.

Windows passed 75 source-manager, 37 transition, and 97 application tests, plus strict Clippy. All 18 recorded CLI replay cases passed without delegation.

## Wave 119 — Parameterized packed selects

The Rust frontend now lowers a complete packed bit-select or descending part-select on the right-hand side of a continuous assignment when signed integer parameters or localparams supply static indices. The base must be an unsigned, zero-based packed vector, and bounds must remain in range. Both default and overridden parameters match frozen C++ T-IR byte for byte. Four bounded outcomes match without delegation, including two replay-validated counterexamples. Out-of-range selects retain the exact reference response. Weighted progress reaches **62.05%**.

## Wave 120 — PDR with bitwise sampled-input updates

The Rust product PDR accepts a single equal-width unsigned bitwise operation in qualified next-state assignments that sample data inputs. Seven cases with complement, AND, OR, XOR, both XNOR spellings and two runtime inputs match all 21 certificate queries byte for byte. The independent frozen C++ verifier accepts the Rust certificates. Different XOR masks produce replay-validated failures at frame one in both engines. Arithmetic updates and clock-as-data continue through the reference path. Weighted progress reaches **62.45%**.

## Wave 121 — Product transition CNF export

The Rust `--transition-cnf` command exports the noncompact DIMACS transition system for qualified direct unsigned copy and literal equations. It preserves reference variable numbering, named frame comments, fixed initial values, and clause order without running a solver. Five regression configurations match the frozen C++ output byte for byte and parse as DIMACS. A packed power equation exercises the reference path. The hosted regression also uses the installed package's native bounded proof command; full Unix qualification remains pending. Weighted progress reaches **62.85%**.

## Wave 122 — Direct reads of signed integer parameters

The Rust frontend emits full T-IR for a signed `int` or `integer` parameter or localparam read directly in an unsigned whole-signal continuous assignment. The original 32-bit signed expression is preserved, including the assignment resize for truncation and sign extension. Both complete default and override models and product output match frozen C++ byte for byte. Mixed runtime parameter arithmetic retains the reference route; signed operand proof encoding remains open. All 77 source-manager tests passed. Weighted progress reaches **63.05%**.

## Wave 123 — Native interruption-record verification

The Rust `--verify-bundle` command recognizes qualified `TIMEOUT` and `CANCELLED` run-record JSON. It checks metadata and its structure, and explicitly identifies that evidence as interruption metadata only. The two valid records and the three malformed cases match frozen C++ stdout, stderr, and exit codes. Malformed or unqualified records retain reference diagnostics. Weighted progress reaches **63.25%**.

## Wave 124 — Packed wiring and bitwise transition CNF

The native noncompact transition exporter now emits static bit and part selects, concatenations, complement, and equal-width unsigned AND, OR, XOR and XNOR. All eight native regression configurations match the frozen reference DIMACS bytes, including the lexical signal order, clauses, and initial values. The power negative control still reaches the reference encoder. The integrated BMC CLI and interruption suites passed five tests, and strict Clippy passed. Weighted progress reaches **63.55%**.

## Wave 125 — Bounded proofs of signed integer assignments

Rust solves and independently replays direct combinational assignments from signed 32-bit decimal constants. Narrow targets truncate, exact-width targets keep the source bits, and wider targets sign-extend. The default and override manifests both complete a native bounded pass. A deliberately false assertion reproduces the frozen C++ witness values in Rust tests, and replay rejects changed sign-extension bits and a signed source outside the qualified width. All 38 transition tests passed. Weighted progress reaches **63.95%**.

## Wave 126 — Non-ANSI net-port declarations

The Rust frontend reconciles leading plain `input` and `output` net declarations with the original non-ANSI header order. The slice permits `wire` and one packed dimension. The packed fixture matches frozen C++ text and complete T-IR byte for byte. Missing, duplicate, or mismatched declarations, storage redeclarations and procedural legacy modules still go through the reference. All 78 source-manager tests passed. Weighted progress reaches **64.35%**.

## Wave 127 — Native source inventory for a bare manifest path

Calling `q3aformal-sourcecheck <project.q3a>` emits the Rust source inventory for projects with a qualified snapshot. The reference text and exit status match on five projects covering nested filelists, library lookup, external source roots, an overridden parameter, and non-ANSI net ports. All five commands run without delegation. Seven combined bounded-proof and parser CLI tests passed, and strict Clippy passed. Weighted progress reaches **64.55%**.

On the Ubuntu and macOS Apple silicon workflows, the backed enum-array regression passed. The next inherited case was a 128-request scan that exceeded the SAT propagation budget. The migration branch restores its documented `compact-v6` configuration from commit `6544954`. The original proof, three independently checked obligations, and last-slot replay passed locally with the Windows development reference. Unix packaging and its native Rust smoke test now run after a successful build even if CTest reports a regression. Regression failures continue to fail the job and block the qualification artifact.

At commit `4ac4dd3`, Ubuntu x86-64 and macOS Apple silicon each packaged and installed successfully. Their installed Rust CLI produced and replayed the bounded counterexample with an empty fallback log. Both full suites progressed beyond the scan and exposed a stale lowercase-key diagnostic expectation in the packed array regression. Both installed-tool suites also hit the independent proof checker's 60-second timeout on the same initiation certificate. The diagnostic expectation was updated without changing the invalid input or proof obligations, and the qualification harness now retains partial logs and reports the exact probe on timeout. Full Unix qualification remains open.

## Wave 128 — Clocked storage behind non-ANSI net ports

The Rust frontend accepts a rising-edge `always_ff` with one nonblocking assignment to uniquely declared unsigned local storage in a qualified non-ANSI net-port module. The packed clocked fixture matches frozen C++ source diagnostics and complete T-IR. A write to a port or wire, duplicate storage, a falling edge or a larger process continues through the reference. All 79 source-manager tests passed. Weighted progress reaches **64.95%**.

## Wave 129 — Sampled add/subtract updates in product PDR

Rust PDR accepts a qualified single same-width unsigned addition or subtraction in a direct sampled-data register update. Five cases matched all 15 frozen reference certificate queries byte for byte, and C++ independently verified all five Rust certificates. The mismatched add/subtract case yields a replay-validated failure at frame one. Nested arithmetic remains on the reference path. All 11 PDR CLI tests passed. Weighted progress reaches **65.35%**.

## Wave 130 — Linear DRAT clause-storage accounting

The independent Rust checker now maintains the actual allocated literal capacity when a clause is added or removed and reads the outer vector capacity separately. This replaces repeated scans during input conversion and proof checking, while retaining overflow, resource limits and allocation checkpoints. Each host-memory checkpoint now shares one snapshot between its private-budget and reserve checks. The exact timed-out hosted certificate contains 419,470 CNF clauses and one DRAT record. The old Windows debug build exceeded a 20-second observation budget; the revised debug build accepted the same certificate in 2.3 seconds. All 48 SAT crate tests passed, including proof rejection, resource limits, and allocation accounting across insertions and deletions. Both macOS Apple silicon and Intel subsequently passed all 22 installed package qualification cases. On Ubuntu, initiation passed and the consecution check for the same model reached the 60-second deadline. CNF copying now preflights host memory once per batch of up to 256 clauses while checking the actual allocated capacity against the checker limit at every insertion. All 49 SAT crate tests and nine proof-checker CLI tests passed. The Windows debug checker accepted the exact initiation certificate in 1.69 seconds with batch preflight. Hosted qualification of this follow-up is pending. The full regression proceeded to an inactive generate assertion and exposed an outdated diagnostic expectation. The test still requires rejection of that exact inactive assertion. Weighted progress reaches **65.65%**.

Ubuntu at `dc4c8e6` again passed the native package install and bounded witness smoke, then hit the same 60-second consecution limit. The published artifact contains 838,939 clauses and one DRAT record. The streaming DIMACS parser previously reserved the clause-offset vector exactly one entry at a time, taking an operating-system memory snapshot on virtually every clause. The two flat parser buffers now amortize growth with at most 256 KiB of spare capacity each, validate the requested growth before allocation, and retry the exact required capacity when extra space exceeds the budget. The Windows debug checker accepted the exact artifact in 1.20 seconds after this change, compared with 5.78 seconds before it. All 51 SAT tests, nine proof-check CLI tests, and strict Clippy passed. The affected Linux job and macOS Intel job also exposed stale expectations for the unresolved `$bits` diagnostic. Local C++ development regression now verifies that negative case and correctly proves a runtime packed part-select at three boundary or representative indices, while retaining the invalid constant cases. The final Unix rerun is pending.

## Wave 131 — Clocked non-ANSI output registers

The Rust frontend and source lowerer now accept an explicitly declared unsigned non-ANSI `output reg` with a single whole-register nonblocking assignment on a rising clock edge. The frozen C++ parse report and complete transition intermediate representation match byte for byte. Input registers, signed output registers, storage redeclarations, blocking updates, duplicate writes and continuous drivers stay outside this native route. All 80 source-manager tests pass. Weighted progress reaches **65.85%**.

## Wave 132 — Mixed register and sampled-input arithmetic in product PDR

Rust property-directed reachability now accepts a single same-width unsigned addition or subtraction between a register value and a sampled input. Both operand orders and an enable-controlled register update are qualified. Five new proof fixtures match all 15 reference conjunctive normal form queries byte for byte, and the frozen C++ verifier accepts all five Rust certificates. An enabled add/subtract mismatch yields a replay-validated counterexample at frame one. Nested mixed arithmetic still delegates. All 11 PDR CLI tests passed. Strict Clippy and the 18-case Rust Anything replay passed, with zero fallback on the saved cases. Weighted progress reaches **66.25%**.

## Wave 133 — Separate non-ANSI output register declarations

The Rust frontend reconciles an implicit non-ANSI `output` with a separate unsigned `reg` declaration. It inherits a missing packed range or compares the bounds token for token when both declarations specify them. A qualified rising-edge process can directly update that register or use same-target nonblocking branches for a synchronous reset or enable. Three fixtures match the frozen C++ parse reports and complete transition models. All six product CLI comparisons ran without fallback, and 81 source-manager tests passed. Explicit or duplicate storage redeclarations, disagreeing bounds, signed registers, writes to distinct targets and asynchronous reset remain outside this route. Weighted progress reaches **66.65%**.

## Wave 134 — Include-header provenance in native product PDR

Rust now uses the same project acceptance check for `prove --engine pdr` and `verify-pdr`. Qualified one-source designs can use project-local headers, including through a declared project-relative include directory. The source and resolved headers share the existing 1 MiB input limit. The checks preserve the source-set and serialized-model identities, compare all regenerated obligation queries byte for byte, check each DRAT certificate independently, and confirm the source snapshot remains stable before acceptance. Certificates for a macro-controlled register update cross-verify with the frozen C++ implementation in both include layouts. Changing the included arithmetic operator rejects the original certificate. A one-branch arithmetic mismatch also produces a replay-validated frame-one counterexample and bundle in both layouts without fallback. The 11 proving and 16 verifier CLI tests pass, and the 18-case Rust Anything replay has zero fallbacks. Weighted progress reaches **67.00%**.

At commit `e50c014`, Ubuntu passed complete build-tree and installed-tool regressions, including all 22 RTL compatibility probes and the formerly timed-out DRAT consecution check. macOS Apple silicon passed its full qualification workflow. The Ubuntu workflow then failed in the separately tracked historical subsystem benchmark's transition model identity check. The old approved model uses transition schema 0.4 and the current tool emits schema 0.5. The verified bundle retains the same property and source-model identity, and reversing only the schema version and empty initial-value field produces the historical bytes exactly. The benchmark now accepts the one confirmed digest pair for the approved transport model after independent proof revalidation. It still rejects unrelated digests and retains the original workloads and resource limits. The corrected benchmark awaits a hosted Linux run.

## Wave 135 — Explicit top selection across multiple sources

Rust now lowers the unique selected top in a parsed multi-source project, retaining the full source-set identity and rejecting duplicate definitions or a missing top. An unrelated hierarchy does not cause the selected sequential top to enter the combinational hierarchy lowerer. The new register fixture matches the frozen C++ model byte for byte. The PDR prover and verifier accept the full source roster within their existing input byte budget and verify certificates in both directions, with byte-identical obligation queries. Weighted progress reaches **67.40%**.

## Wave 136 — Direct properties in combinational hierarchies

The Rust lowerer uses the existing hierarchical signal resolution for direct top-level assertions and covers. A two-source top/leaf fixture matches the complete frozen C++ model. Product PDR now accepts qualified stateless alias cones, represents the invariant by an empty clause set, and certifies the three aggregate obligations independently. Rust and frozen C++ produce byte-identical obligation queries and accept both certificates. A failed assertion and a reachable cover yield replay-validated frame-zero witnesses, and an unreachable cover produces a revalidated certificate. Child property or process semantics and top temporal implications continue to require the reference. The 83 source-manager tests, 39 transition tests, 29 PDR CLI tests and all 18 saved Rust Anything cases passed. Weighted progress reaches **68.00%**.

## Wave 137 — Hosted Ubuntu package and benchmark qualification

The Ubuntu x86-64 workflow passed for commit `c0c5292`, including build-tree and installed regressions, 22 RTL compatibility cases, the native Rust BMC smoke, and all 15 approved benchmark runs. The highest observed session RSS was 25.3 MiB and the longest run was 813.3 ms. The downstream automatic Windows install check used the pinned R16 asset. macOS Apple silicon passed the same commit's build-tree and installed regressions. These results qualify the packaged tool and the selected workloads while the reference remains available for unported paths. Weighted progress reaches **68.50%**.

## Wave 138 — Direct assertions in repeated child instances

Rust now lowers qualified same-sample assertions and covers declared inside combinational child modules. It preserves the instance-qualified property name, maps clock aliases to the shared top-level input clock, substitutes port and local-net references, and rejects unresolved or conflicting clocks and unsupported child temporal semantics. The two-instance fixture matches the complete frozen C++ transition model. Both qualified child assertions prove and cross-verify with frozen C++, with byte-identical initiation, consecution and safety queries. Both hosted Unix workflows now exercise that route with the installed Rust binary, its fallback journal, and the separate reference verifier. The equivalent local smoke passed and the hosted rerun remains pending. Weighted progress reaches **68.90%**.

## Wave 139 — Fixed temporal hierarchy and native BMC bundle revalidation

The bounded Rust paths accept fixed temporal sequences and implications declared in the top of a qualified combinational hierarchy. Product BMC supports the explicit multi-source roster under its existing aggregate input cap. It shares bounded activation checking with the legacy command and the Rust bundle verifier. Rust-generated PASS bundles recheck the activation result and DRAT proof, and FAIL bundles replay the trace and regenerate the saved query. The hierarchical temporal fixture matches the frozen model and checks an active bounded pass, an inactive bounded pass, and a frame-five failure. All three archived results recompile their source and revalidate without fallback. Direct-only PDR, child temporal lowering, and history-guarded bundle creation retain their existing boundaries. The 84 source-manager, 39 transition, 12 bundle, and 35 proving and verification CLI tests passed. One pre-existing bundle integration test remains ignored. Saved app replay was 18/18 with zero fallbacks. Weighted progress reaches **69.70%**.

At commit `e5e1b04`, Ubuntu completed all three build-tree tests, 22 installed RTL probes, 15 benchmarks, and the downstream pinned Windows installer check. Its maximum elapsed time was 946.8 ms and maximum sampled session resident memory was 25.5 MiB. Both macOS architectures passed the preceding `c0c5292` workflow.

## Wave 140 — Fixed temporal assertions declared in child modules

Rust flattens signal references across every term and automaton transition of a qualified child assertion or cover. It maps the child clock to the sampled top-level input, binds input references to their actual arguments, and retains the child use-site location for output and local-net references. The complete model matches the frozen C++ model for three fixed temporal assertions in one child. The bounded tests match C++ for a frame-five failure, an active pass, and an inactive pass. The Rust verifier recompiles the archived source and checks every query and witness or proof without fallback. PDR continues to require direct same-sample properties and the child hierarchy route continues to decline generated history state. Weighted progress reaches **70.30%**.

## Wave 141 — Sampled-history BMC reports, bundles and replay

The Rust legacy and product BMC paths now handle the qualified depth-two sampled-history assertion. They distinguish the original RTL signal roster from the generated history signals in the lowered model. Validated results include a vacuous bounded pass before the history becomes valid, an active pass with independently checked DRAT, and a validated frame-two counterexample. The Rust bundle verifier recompiles the source model, checks the query, and rejects a changed model signal roster even with recomputed artifact and manifest hashes. These cases match the frozen C++ behavior, including the product CLI result and progress markers for a bounded temporal property in the same project. The 85 source-manager, 39 transition, 12 bundle, and 37 product CLI tests passed. One pre-existing bundle integration test remains ignored. The 18 recorded app cases replayed without fallback. Weighted progress reaches **70.60%**.

Ubuntu confirmed the new installed hierarchical PDR smoke for `9fa0337`: the Rust and C++ verifiers accepted the native certificate and the fallback journal was empty. The build, install, regressions and 15 approved benchmarks passed. The longest run was 1018.1 ms and the highest sampled session resident memory was 25.6 MiB. The preceding `e5e1b04` also completed both hosted macOS architectures successfully.

## Wave 142 — Shared sampled history across top and leaf instances

Rust resolves leaf-property aliases before creating sampled-history state. Direct children of the same top reuse a data chain when their sampled ports resolve to the same one-bit input, with a shared validity chain on the same clock. The entire two-child transition model matches frozen C++, including source metadata, history guard order and generated equations. History inside recursively lowered children still requires the reference, since that path has different state and guard namespaces. Weighted progress reaches **71.00%**.

## Wave 143 — Multiple history calls and validated mixed-depth bundles

A bounded same-sample predicate can read several qualified `$past` samples at different depths. Data stages are allocated in first-use order and each property activates only when its longest requested lookback is valid. The solver and replay checker validate the separate data chains and shared validity states. Tests reject a cross-chain state predecessor and an early activation guard. Differential CLI checks verify one vacuous proof and three replayable witnesses from the sibling/top fixture without fallback. The 86 source-manager, 40 transition, and 38 BMC/PDR CLI tests passed. Saved app replay was 18/18 with zero fallbacks. Multi-clock history, sampled expressions other than direct scalar inputs, and temporal implications containing sampled history continue to use the reference. Weighted progress reaches **71.60%**.

Prior commit `3a0995d` passed Ubuntu x86-64 and both macOS qualification workflows, including the native installed hierarchical PDR smoke and independent reference checker. Ubuntu passed all 15 approved benchmark runs. The longest run was 1189.6 ms and the maximum resident memory was 24.9 MiB.

## Wave 144 — Split sampled-history warmup in bounded SVA

The Rust lowerer accepts qualified scalar `$past` references in bounded implication antecedents and consequents, including fixed delays. It preserves the maximum requested lookback and derives the two warmups separately from the earliest sample at each term. The complete fixture transition model and its guard roster match the frozen C++ output byte for byte. All 87 source-manager tests passed. Weighted progress reaches **72.00%**.

## Wave 145 — Proof and replay for split-history assertions

Bounded Rust queries apply the antecedent history guard at the start of the attempt and the consequent guard at its own start, after the antecedent endpoint and the implication delay. Independent replay checks the same time indices and identifies the consequent start as the candidate sample. A delayed standalone sequence also uses the correct start-time warmup, including when the delay already supplies enough history. Eight comparison cases across both implication kinds and standalone sequences, including an active bounded pass, vacuous passes, and failures, agree with the frozen C++ statuses and revalidate native proof or witness bundles. The product JSON result agrees with the reference for three selected cases. A separate local run with a direct child instance matched the complete reference model and revalidated a frame-two witness without fallback. History-guarded assumptions, multi-clock history and induction remain outside this route. The 41 transition, 12 bundle, and 40 selected product BMC/PDR CLI tests passed. One pre-existing bundle integration test remains ignored. Weighted progress reaches **72.60%**.

The preceding commit `081ade9` passed Ubuntu build and installed regressions, the installed Rust BMC and PDR checks with independent C++ certificate acceptance, and all 15 approved benchmarks. The longest benchmark run was 492.6 ms and the peak sampled session resident memory was 25.3 MiB. The downstream pinned Windows installation probe also passed.

## Wave 146 — Sampled-history assumptions in bounded formal checks

Rust lowers qualified assumptions with `$past` in standalone predicates and either side of a bounded implication. Query encoding enables a constraint only when its applicable history guards are active at their own sample offsets. Independent replay validates those same constraints and leaves incomplete attempts open. A direct child can contribute a history-dependent assumption to a top-level proof. Four complete frozen C++ models recompile identically, and 12 bounded runs preserve reference status, activation, boundary and witness results. Native bundle checks cover replay, bounded PASS and a proven inconsistent environment. Three structured product results also agree with C++. The Unix installed-tool workflows now check the hierarchical case without fallback. Weighted progress reaches **73.20%**.

## Wave 147 — Sampled-history cover goals

Rust bounded coverage can use sampled history in direct predicates, fixed sequences and both sides of an implication while respecting history-dependent assumptions. The cover encoder and replay evaluator apply side guards at the correct offsets. Eight legacy BMC cases match the C++ classification before and after warmup, including a cover excluded by an active assumption. Native verification recompiles their source, replays hits and validates DRAT for misses within the bound. The 88 source-manager, 42 transition, 12 bundle and 43 selected BMC/PDR CLI tests passed. One pre-existing bundle integration test remains ignored. Weighted progress reaches **73.60%**.

Preceding commit `d826caf` passed Ubuntu and both macOS architectures, including the installed Rust BMC and hierarchical PDR gate. Ubuntu also passed all 15 approved benchmarks (maximum 829.2 ms and 25.2 MiB) and the pinned downstream Windows installation check.

## Wave 148 — Sampled history in nested instances

Bounded Rust verification now lowers scalar input history in nested instances and imports each nested model's data and validity states with their instance paths. An outer assertion can use a nested validity chain when the clock and delay match. Sibling instances retain their own chains, and the validator rejects stage links that cross between chains.

Two complete frozen C++ transition models match byte for byte, including after source snapshot recompilation. Ten runs across both BMC commands agree with the frozen C++ result classification, vacuity and witness markers. Bundle checks rebuild the model, replay the witnesses or independently validate DRAT for a bounded pass. Inputs that map sampled ports to expressions or to the clock stay on the fallback path. Unbounded verification of these nested temporal properties still uses C++. Local verification passed 89 source-manager, 43 transition, 12 bundle and 44 selected BMC/PDR CLI tests. One existing bundle test remains ignored. The saved application replay passed 18/18 with zero fallback. Weighted progress reaches **74.40%**.

`f1f4d69` passed Ubuntu and the downstream Windows installation check. All 15 Ubuntu benchmarks passed, with a longest run of 1,226.4 ms and peak sampled memory of 25.3 MiB. This checkpoint adds a nested-history witness smoke test to the installed Ubuntu and macOS qualification workflows.

## Wave 149 — K-induction for direct sampled assertions

Rust k-induction now accepts qualified single-sample assertions with `$past`, including assertions in nested instances. The initialized prefix fixes history-valid state to false at frame zero. The induction step leaves the initial state free and evaluates each guarded assertion as true whenever the guard is inactive. The checker runs and records the base and step separately. A replay-validated base failure takes precedence over the step result, and `PROVEN` requires independently checked DRAT for both obligations. Activation is reported on the initialized prefix through depth k. The native depth limit remains eight. Temporal sequences, implications, environment assumptions and induction bundle output remain on the C++ reference route.

Six flat and nested cases match the frozen C++ model hash, exit code, structured property result, proof obligation classifications and replay frames. The standalone checker independently accepts each emitted UNSAT proof against its originating query. The Rust and C++ encoders can emit different CNF bytes. Ubuntu and macOS installed-tool qualification now exercise the native two-step pipeline proof. The preceding checkpoint `83b56c8` passed Ubuntu, its downstream Windows installation check, and macOS Apple silicon. Ubuntu passed all 15 benchmarks, with a longest run of 655.9 ms and peak sampled memory of 25.8 MiB. Weighted progress reaches **75.00%**.

## Wave 150 — K-induction for finite temporal assertions

Native Rust k-induction now checks qualified linear assertions with delays, positive bounded repetition, and overlapped or nonoverlapped implications. Each base or step query extends the trace far enough to evaluate the entire assertion for every selected attempt. Proof hypotheses apply at earlier attempt starts and the step target starts at depth k. Independent replay evaluates the same finite assertion semantics through a separate evaluator and reports the failed attempt's start. Product reports use the initialized prefix through k plus the temporal horizon for environment feasibility and activation. Rust still delegates induction with assumptions and induction bundle output to C++.

Six additional product cases match the frozen C++ exit codes, model hashes, structured property results, evidence classifications, witness positions and trace lengths. The matrix includes an inactive assertion, guarded assertions inside and outside warmup, a delayed sampled implication and two positive repetition cases. Each native UNSAT artifact passes the standalone DRAT checker. Scope remains the source subset accepted by Rust elaboration. Weighted progress reaches **76.20%**.

## Wave 151 — Finite environment assumptions in k-induction

Native Rust k-induction accepts qualified finite `assume property` constraints, including sampled assumptions in child instances. The initialized feasibility query includes enough samples to complete the longest assumption and keeps the existing bounded semantics for partial antecedents. Base and step use the selected assertion's horizon and constrain an assumption only when its full attempt fits. The independent evaluator checks the same boundary policy on each replay. An infeasible initialized environment returns `INCONSISTENT_MODEL_OR_ASSUMPTIONS` with its own checked DRAT artifact and stops before the base and step. Induction bundle output remains on the C++ path.

Seven differential CLI cases match frozen C++ classifications, property reports, assumption inventories and transition-model hashes where the reference emits them. Evidence includes independent DRAT validation and witness replay. The boundary regression checks one case where bounded verification and induction have different assumption scopes and results. The installed Ubuntu and macOS workflows exercise a hierarchical assumption proof. Weighted progress reaches **77.30%**.

## Wave 152 — Proven k-induction bundles

Native product induction can publish a trace-free `PROVEN` bundle with `--output-prefix PREFIX --bundle-dir DIR`. The Rust verifier re-elaborates archived sources, compares the canonical transition model byte for byte, checks initial feasibility, regenerates the base and step queries and validates both archived DRAT proofs. Both ordinary and `--require-source-model` verification use this route. Bundle evidence identifies the Rust encoder. The C++ verifier regenerates its own CNF, which can differ for the same transition model. Induction witness bundles, other induction result classes and older encoder fingerprints still use the reference path.

The pipeline and hierarchical assumption proof bundles match frozen C++ result records and transition-model hashes. An altered DIMACS file with repaired linked digests still passes bundle integrity and standalone proof checking, and fails Rust query regeneration. The installed Ubuntu and macOS workflows now verify the pipeline bundle with the strict flag. Weighted progress reaches **77.75%**.

## Wave 153 — Induction witness bundles

The Rust CLI now creates explicit `FAIL` and `NOT_k_INDUCTIVE` bundles for qualified induction runs. A satisfiable obligation retains its canonical text witness and indexed waveform. The verifier recompiles the archived RTL, regenerates both obligations, and independently replays the saved indexed samples from each satisfiable obligation. It checks the matching attempt start, waveform capture and text report, and validates an archived DRAT proof for each unsatisfiable obligation. A base failure starts from the initialized model. A step countermodel starts from arbitrary state and does not certify a reachable failure.

Three differential cases cover a reachable base failure, a non-inductive step, and a nested assertion with both witnesses. A hash-repaired witness claiming an earlier failure during history warmup is rejected. Qualified explicit bundles support default capture, `--trace-all` and `--trace-signal`. Previously produced Rust bundles can still verify when current regeneration matches the archived queries. Induction feasibility-only bundles and C++-authored induction bundles remain on the reference path. Weighted progress reaches **78.05%**.

## Wave 154 — Induction infeasibility bundles

An explicit bundle for `INCONSISTENT_MODEL_OR_ASSUMPTIONS` now runs through Rust for qualified induction projects. It contains the bounded feasibility query and its independently checked DRAT artifact. It retains the original induction run configuration and depth. The feasibility bound includes the longest required assumption window and can exceed the requested depth. Strict verification re-elaborates the saved RTL, derives that bound again from the archived depth and model, compares the regenerated feasibility query and checks the archived proof. The same route accepts supported automatic engine selection with induction options.

Three cases match frozen C++ result records, including a request at depth one whose longest assumption requires three transitions. Rust preserves the single-query BMC archive layout used by C++ while adding an archived DRAT proof. A modified run configuration whose depth disagrees with the recorded bound is rejected even after the artifact digests are updated. Weighted progress reaches **78.15%**.

## Opt-in BMC query capture (2026-12-06)

`q3aformal-sat::Cnf::to_dimacs` now emits the C++ solver's canonical DIMACS layout, and `check_direct_assertion_with_query_cnf` retains those bytes only when requested. The normal BMC path does not serialize or retain a second CNF copy. The experimental `--rust-bmc-tir` and `--rust-bmc-project` commands accept `--query-cnf-out <file>` for differential investigation.

Compared with bundles produced by the frozen C++ executable, the `p_request` combinational fixture at bound 0 has an exact CNF SHA-256 match (`A3D69A8F4AEC7679EBDD7CFF60FC54E557B81D50089F14D617F269B978CEB7E6`). The sequential `p_q_stays_low` fixture at bound 1 does not: C++ emits 9 variables/15 clauses, while Rust emits 4 variables/4 clauses and a different hash. Both produce the same replay-validated counterexample, but that does not establish query equivalence. Product bundle creation must record the Rust encoder identity and must not claim query re-execution parity for this model. Exact sequential CNF parity remains an open RTL-to-query obligation.

## K-induction source/query differential (2026-12-06)

The hidden `--rust-induction-project` diagnostic accepts an opt-in `--query-prefix` and saves the captured base and step DIMACS files for comparison. Before solving, the regression now requires byte-identical canonical T-IR from Rust and the frozen C++ executable on both direct-assertion fixtures. It then checks four source-level outcomes: tautology `PROVEN` at k=1 and k=2, state invariant `NOT_K_INDUCTIVE` at k=1, and a replay-validated reachable `FAIL` at k=2. Every compared UNSAT obligation reports independent DRAT checking in both implementations; every compared SAT obligation has an independently replayed countermodel in both.

The seven captured base/step CNF hashes differ between Rust and C++. This establishes outcome/evidence agreement for these fixtures, not byte-identical queries or a general proof of cross-encoder equivalence. The C++ and Rust solvers each validate their own UNSAT proof, and their SAT witnesses are replayed against the same byte-identical T-IR. No induction query/proof artifact is yet cross-validated by the other implementation. The hidden diagnostic remains useful for query-differential work; the narrower shipped `prove` route is described next. Bundles, assumptions, temporal properties and broad project support remain open.

## Product induction CLI slice (2026-12-06)

The Rust front door now routes an exact `prove PROJECT --engine induction --property NAME --k K --output-prefix PREFIX` invocation to native Rust when the project is within a deliberately small source-manager and model envelope: version-2 manifest; one source and no headers, filelists, parameters, macros, include directories or external roots; one clock; no assumptions or `$past` history; direct assertion; at most k=8, 32 signals, 128 aggregate signal bits, 64 transition equations, 2,048 expression nodes, and 1 MiB per manifest/source. Solver limits are 10,000 decisions and 1,000,000 propagations. If a resource limit yields UNKNOWN, Rust reports UNKNOWN with its captured query instead of running the same work twice in C++. Bundle/run-record/timeout/cancel options and unsupported cases retain the reference path. Existing output-prefix artifacts cause fallback before solving; source snapshots are rechecked after the proof.

Rust emits the product JSON result and per-obligation DIMACS, schema-2 DRAT proof artifacts, or replay-validated witness text. Before publishing a proof artifact, Rust frames and independently rechecks the exact T-IR/CNF identities with its DRAT checker. The saved PASS/FAIL/non-inductive outcomes and exit codes match the frozen C++ product command across four fixture runs. For both SAT witnesses, witness frames and signal values match C++ after excluding the query hash; Rust itself replays the full trace. This is not bundle output or cross-checking of Rust DRAT artifacts with the C++ checker. All seven compared C++/Rust CNF hashes differ; each implementation checks its own UNSAT proof and both replay their own SAT model against byte-identical T-IR. The run record explicitly says host working-set telemetry is not measured. This is a narrow `prove` route, not general k-induction, SVA, parameter, assumption, bundle, cancellation or resource-policy parity.

## R0.10 packed size casts (2026-12-06)

The Rust expression parser now accepts numeric size casts in `Q3A-P0-R0.10` and the source-manager lowerer handles unsigned casts with widths 1 through 64. It also resolves `$bits(name)'(expression)` when `name` is a packed signal/port or a module-local packed scalar typedef. Signals declared using those aliases are represented with the resolved packed width. The cast becomes an `assignment_resize` T-IR node, using the already-porting BMC/SAT expression path.

This slice does not resolve parameter or arbitrary constant expressions for a cast width, signed operands, enum/struct/union layouts, fixed arrays, member or part-select queries, or general hierarchy paths. It has only passed all-target offline compilation, strict Clippy, rustfmt, and scoped whitespace checks; no C++ byte-parity fixture or runtime proof was run. Therefore it is not yet a verified product-routing class. The existing frontend and source-manager parsers remain broader than the native semantic lowerer, and unsupported shapes must keep their C++ fallback.

## PDR candidate certificate evidence (2026-12-06)

The developer-only `--rust-pdr-candidate-project` diagnostic accepts optional `--certificate-dir <new-directory>`. For each initiation, consecution, or safety obligation that is UNSAT and DRAT-checked, the Rust transition library hands the exact DIMACS bytes and proof records to the application one obligation at a time. The application writes schema-2 `.q3adrat` artifacts, rechecks each saved artifact against the exact serialized T-IR and query bytes, records hashes in `manifest.json`, and publishes the staging directory only after the complete invariant certificate returns `CERTIFIED_FOR_TIR`. The directory also contains the candidate invariant CNF and is explicitly scoped to `generated-tir-only`.

This does not implement the product PDR certificate format: Rust currently splits initiation/consecution into per-clause queries, its artifact query kinds differ from the C++ aggregate `pdr-initiation`, `pdr-consecution`, and `pdr-safety` obligations, and it has not been checked by the C++ PDR certificate reader. The artifact folder is diagnostic evidence, not a product bundle or a basis to report product `PROVEN`. The callback prevents accumulation of all obligation proofs, but one proof body is still buffered up to the SAT layer's 64 MiB ceiling and query DIMACS is materialized in memory. No PDR runtime/RAM benchmark or tests were run for this increment; all-target compilation, strict Clippy, rustfmt, and scoped diff whitespace checks pass.

## Migration strategy evaluation

| Strategy | Benefit | Main risk | Decision |
|---|---|---|---|
| Replace all C++ subsystems in one rewrite | One final implementation and no long-term dual stack | Too many semantic changes land together; formal-result mismatches become difficult to localize, and there is no trusted fallback while the port is incomplete | Reject |
| Keep C++ as oracle/fallback and route verified commands or input classes to Rust incrementally | Each slice can be compared against a pinned executable; unsupported Rust inputs retain the established behavior; cutover can be reversed | Temporary duplicate implementations and maintenance overhead | Recommend |
| Put a Rust CLI over the existing C++ core through a foreign-function interface | Can deliver a Rust-shaped executable sooner | Does not convert the core, creates ABI/lifetime/error-mapping complexity, and can obscure which language owns semantics | Use only as a short-lived compatibility adapter if packaging requires it |

Q3AFORMAL is a correctness-sensitive compiler and model checker, so “convert C++ syntax to Rust” is not a meaningful acceptance criterion. Preserve a sequence of contracts: source/manifest parsing, elaborated model, RTL/SVA-to-T-IR lowering, transition semantics, SAT query construction, proof/witness validation, evidence bundle, and user-visible command behavior. A Rust slice is eligible for product routing only after the same accepted and rejected inputs, source locations, statuses, and evidence meaning match the pinned C++ oracle. Keep the C++ executable available until every required product path has passed cutover gates.

Rust Anything can support the incremental record/bridge/diff workflow, but its exposed source-language list includes C and does not list C++; do not treat it as an automatic semantic translator for this C++ repository. The current frozen-oracle fixtures and explicit subsystem maps remain the authority for the port.

### Optimization policy

First preserve the current algorithms and result semantics; then measure the Rust implementation on the same workloads and host. Rust alone is not a performance optimization. Prioritize algorithmic work only after differential parity: reuse parsed/elaborated models across properties, keep SAT/CNF data in flat contiguous storage, incrementally extend BMC queries rather than rebuilding every frame, stream proof records, and bound concurrent jobs by an explicit memory budget. Do not parallelize dependent proof obligations or weaken independent DRAT/witness checks to improve a benchmark. Track wall time, peak working set, scratch-disk use, proof-check time, and release package size. The existing CAN FD target (42 transitions in 95 seconds) is a required named workload, but is not a demonstrated Rust result yet.

### Cutover gates

1. **Frontend and elaboration:** differential accepted/rejected syntax, defines/includes/filelists, parameters, hierarchy, widths, and diagnostics; no partial model may be reported as a successful elaboration.
2. **Semantic model:** byte-stable or semantically equivalent T-IR for the supported slice, with reset, X/Z, clock, and history semantics independently covered.
3. **Proof engine:** BMC/PDR classifications, initial-state constraints, counterexamples, and proof artifacts match the reference; every UNSAT proof is accepted by an independent checker.
4. **Evidence and interface:** bundles/replay, exit codes, CLI flags, cancellation, resource limits, and file formats remain compatible.
5. **Delivery:** GUI/debug behavior, Windows/Linux/macOS builds and installers, and measured performance/resource gates pass before the Rust binary becomes the release default.

Report migration percentage by the weighted product workstreams below, never by source-line ratios. At every major milestone, give the rounded overall estimate, the changed workstream scores, supporting evidence, remaining C++ fallbacks, and open proof obligations.

## Assessment at the current checkpoint (2026-12-07)

### Weighted migration progress (2026-12-07)

This estimate measures how much of the requested product conversion has an implemented Rust path, not whether the released product is complete. Each workstream is scored by functional coverage and qualification evidence; an unverified diagnostic implementation earns only partial credit. The overall figure is the sum of `weight × readiness`, rounded to the nearest whole percent.

| Workstream | Weight | Readiness | Weighted contribution | Current boundary |
|---|---:|---:|---:|---|
| RTL/SVA frontend and elaboration | 20% | 64% | 12.8% | Explicit top selection, hierarchical properties and nested sampled history in qualified bounded checks, separate non-ANSI output register declarations, packed types and arithmetic, static signed parameters, and bounded temporal and four-state subsets. |
| Model and RTL/SVA semantics | 20% | 50% | 10.0% | Bounded startup reset, packed arithmetic replay, signed parameters and finite assertion and assumption attempts with guard-aware replay. |
| Formal engines: BMC, induction and PDR | 20% | 96% | 19.2% | Temporal BMC and k-induction under qualified assumptions, qualified PDR, and transition CNF export. |
| Independent proof checker and proof artifacts | 15% | 99% | 14.85% | Independent DRAT checks, linear clause accounting, qualified certificate and induction bundle query regeneration, and header provenance in PDR configurations. |
| CLI, source manager and result bundles | 10% | 99% | 9.9% | Native source inventory, waveform and transition-CNF output, standalone parsing, version reporting, bounded bundles and strict verification of qualified induction proof, witness and infeasibility bundles. |
| GUI, waveform and debug experience | 10% | 79% | 7.9% | Windows startup, verified witness loading, saved sessions, and byte-compatible offline HTML for qualified witnesses. |
| Build, packaging, platform and performance qualification | 5% | 70% | 3.5% | Windows ZIP installation validated locally, hosted Ubuntu installation and 15 benchmark runs passed, macOS installed regressions passed on both architectures in the prior qualification. |
| **Overall** | **100%** |  | **78.15%** | Weighted estimate updated after each major milestone. |

- **Maturity:** this remains an early, incremental port, not a Rust replacement. Native product commands include no-argument usage, `--help`, `--lex`, restricted project parse/elaboration and property-inventory subsets, narrow packed `--bmc`, bounded `--verify-bundle` replay/reexecution, assertion PASS/FAIL and direct-cover hit/miss bundle creation, a narrowly gated direct-assertion `prove --engine induction` route, an exact-CNF-gated `verify-pdr` route with thirteen narrowly qualified schema-3 fixtures, and one exact-form `prove --engine pdr` route with 31 certificate fixtures. These include packed initialization, direct register copies, and unary `!` on a one-bit self-hold state. The developer-only `--lower-project` source lowerer has unverified static-parameter width/value handling and restricted `always_comb` lowering for independent assignments plus complete `if/else` or `case/casez` trees; signed/context-determined parameter sizing, packed typed parameters, procedural read-after-write dependencies and hierarchical overrides remain outside that slice. The induction and PDR routes are tightly limited by source/model and solver caps; PDR reports `PROVEN` only after all aggregate obligations receive independent DRAT checks. Other `prove` forms/options and unsupported inputs remain on C++. The saved 18/18 aggregate still includes ten non-product SAT diagnostics and all eight saved product replay cases are native; those counts are not product-completion percentages. C++-created cover-miss bundles and nonqualified/general PDR prove/search remain on C++.
- **Functional completeness:** accepted packed BMC FAIL bundles receive trace replay; PASS bundles have saved CNF regenerated from serialized T-IR, bounded feasibility/activity rerun, a fresh UNSAT proof checked with DRAT, and their stored schema-2 DRAT artifact validated against exact model/query bytes. Direct single-sample cover without bundles returns a replay-validated witness or an explicitly bounded miss. Eligible C++-created and Rust-created `COVERED` bundles receive source recompile/T-IR equality, exact saved-CNF regeneration and witness replay; none of these paths independently proves RTL-to-T-IR equivalence. Product k-induction handles a narrow direct-assertion subset. Its four fixture statuses/exit codes and SAT witness values match C++, but all seven C++/Rust induction CNF hashes differ and Rust proof artifacts are not cross-validated by C++. Product PDR now has a narrowly accepted `prove --engine pdr` `PROVEN` route for twenty fixtures, including one-bit self-hold `!q`, a state alias, and direct comparisons of packed registers; a native `verify-pdr` route covers thirteen exact unsigned equality/relational certificate shapes. The qualified generated certificates reopen in both Rust and C++ verifiers. Native PDR counterexamples/`FAIL`, temporal properties, assumptions, activation, arbitrary widths, signed/four-state comparisons, general unary expressions and general cones remain open. Broad schema-3 cone regeneration and broad SVA remain open.
- **Diagnostic coverage:** R0.10 includes exact-width unsigned multiplication, division, and modulo in the selected subset. Frozen fixtures match C++ T-IR; PASS cases require DRAT and FAIL cases require independent trace replay. The new parameterized-width and branching `always_comb` lowering slices have only compile/lint evidence, without parity or runtime checks. Signed, mixed-width, static-only division/modulo and broad four-state semantics remain outside this slice.
- **Scope:** the repository inventory records 107 C/C++ implementation/header files and 49,262 nonblank lines, plus build, test, packaging, and platform code. Source-line ratios are not a useful completion metric because the Rust work is not yet replacing equivalent product paths. Track completed user-visible commands and semantic obligations instead.
- **Risk order:** (1) SystemVerilog preprocessing, parsing, type/parameter resolution and elaboration; (2) exact transition and SVA semantics, including resets, X/Z and history; (3) bit-blasting and incremental solving; (4) independent proof checking and witness replay; (5) bundle/cache/resource compatibility; (6) GUI, installers and supported-platform delivery. A defect in the first four can make a formal result unsound or incomplete.
- **Recommended port method:** keep the clean C++ baseline as an executable oracle, port one cohesive subsystem at a time, compare accepted/rejected designs and canonical intermediate models, then compare result status, trace and proof artifacts. Keep the DRAT checker algorithmically separate from the prover. Optimize only measured bottlenecks using flat/arena-backed representations, shared immutable source spans, bounded reusable buffers, and streaming for large CNF/proof/trace data; Rust alone does not guarantee lower runtime or RAM.
- **Next product milestone:** extend qualified PDR prove/certificate parity to computed state updates and broader sequential cones while preserving exact aggregate CNFs and schema-3 cone closure. Keep mismatching expressions on C++ until reproduced exactly; unary `!` is currently qualified only for the one-bit self-hold state shape, while `q == q` matches byte-for-byte both with and without an explicit one-bit state initializer. Separately expand source recompilation parity to more project/filelist classes, add an independent semantic oracle for RTL-to-T-IR translation, and resolve the observed C++/Rust CNF mismatch for sequential direct assertions. Rust-authored cover-miss bundles now revalidate exact Rust queries and DRAT evidence; C++-created cover-miss bundles still use the C++ verifier because miss CNF encodings differ. Widen the narrow induction route only after query/evidence parity, artifact interoperability, assumptions, cancellation/timeouts, status mapping and resource behavior have been addressed. Then port remaining bundle evidence; nonqualified/general `prove` and PDR search remain on C++ until their query and evidence semantics match. Incremental BMC remains paused.
- **Cutover condition:** remove the C++ fallback only after every shipped command has a Rust implementation, the established RTL/SVA regression corpus and proof/bundle fixtures pass, every counterexample is replay-validated, every proof is independently checked, resource ceilings and cancellation match, and Windows/Linux/macOS delivery is qualified. Cutover readiness and measured performance require the separate release gates above.
## Repository evidence

- Product engine: C++17, with 107 tracked C/C++ implementation/header files and 49,262 nonblank lines recorded in the existing review history.
- Additional first-party code: 23 Python files and 74 PowerShell files in the current checkout. These include build, packaging, tests, and benchmarks.
- Major subsystems: source manager/CLI, SystemVerilog frontend and preprocessor, elaborator, RTL/SVA lowering, four-state model, SAT/CDCL, BMC, k-induction, PDR, independent DRAT checker, replay, bundle/waveform/cache, and platform/debug UI.
- Current build uses a Windows PowerShell/g++ path and a CMake C++17 path for Linux/macOS. Linux and macOS provide CLI and offline HTML debug; the native GUI is Windows-only.
- The product specification requires Q3A-owned formal engines and proof checking and prohibits third-party formal engines, solvers, waveform viewers, converters, and GUI frameworks. See `q3aformal/docs/Q3AFORMAL_SPECIFICATION.md` §8.
- Rust Anything 5.1.1 does not parse C++. Its repository analysis selected PowerShell and omitted the C++ core. Use it for CLI-level record/replay only; port the C++ modules manually against the preserved C++ baseline and the existing vectors.
- The Rust Anything repository map currently reports no ports and inventories PowerShell/scripts/spec folders rather than the C++ implementation. Treat that map as a tool limitation, not as the product scope; `MAP.md` and the C++ source inventory are authoritative for this migration.

## Frozen baseline established on this branch

- The sourcecheck executable was rebuilt from the clean reference commit into ignored `q3aformal/build/rust-port-baseline/` using g++ 16.2.0, C++17, `-O2`, and static linking. Its build metadata reports `source_dirty: false` and build ID `fae6106f1878b431763b11b8078b70164e60c5ab3e2f10a3dac46fe8d87a2697`.
- Five deterministic CLI cases were initially recorded in `rust/app-cases/`: no arguments, help, property listing, parse, and elaborate. The set has since grown to seven cases, including sourcecheck and parse pipeline cases. Each project case includes only its manifest and required RTL fixture. The original sourcecheck build passed the initial five cases 5/5 without noise.
- The seven cases remain a bootstrap sample. The current `--help` lists 20 invocation paths spanning preprocessing, property discovery, parse/elaborate, BMC sweep, prove, batch/composition/equivalence, PDR verification, bundle verification, GUI/debug, and VCD trace commands. Current replay against the Rust front door passes all seven original cases, with 3/7 still falling back to C++; 10 supplemental SAT diagnostic cases bring the aggregate to 17/17 without increasing product coverage.
- A reference PDR run for `p_safe` returned `PROVEN`. The separately built proof checker accepted the initiation, consecution, and safety DRAT certificates. Raw build/evidence files remain under the ignored build directory and are not part of the release payload.
- Rebuild the Windows C++ oracle from this source snapshot with `q3aformal/prototype/source/source_manager/build.ps1 -Output q3aformal/build/rust-port-baseline/q3aformal-sourcecheck.exe`. The Rust front door uses that relative default and accepts `Q3AFORMAL_REFERENCE_BINARY` as an override. Keep the oracle binary under ignored `q3aformal/build/`; do not add it to Git.
- These are bootstrap checks, not full coverage. The existing regression corpus and proof/bundle compatibility still need a baseline inventory and per-wave gates.

## Proposed dependency order

| Wave | Scope | Required evidence before advancing |
|---|---|---|
| 0 | Branch, source snapshot, reproducible C++ baseline, initial CLI cases | Build metadata matches the clean source commit; baseline PDR certificates independently accepted; recorded CLI cases replay 100% |
| 1 | Rust CLI front door, forwarding argv/stdin/stdout/stderr/exit status to the reference executable | All recorded CLI cases pass; argument, environment, Unicode path, signal/cancellation, and GUI dispatch behavior preserved |
| 2 | Rust-owned identifiers, diagnostics, packed/four-state words, and T-IR data model | C++ vectors and new Rust unit tests agree on boundaries, signedness, X/Z propagation, widths, order, and diagnostics |
| 3 | Preprocessor, lexer, parser, parameter resolution, hierarchy, and elaborator | Existing accepted/rejected RTL vectors match, including hierarchy and source locations; no silent construct acceptance |
| 4 | RTL/SVA lowering, transition semantics, reset/history, memory, event masks, and source-to-model identity | Differential model/query checks and independent replay; all existing lowering comparisons retained |
| 5 | DIMACS, bit-blaster, SAT/CDCL, BMC, induction, and PDR | SAT answer/model checks, solver limits, counterexample replay, checked proof obligations, no unsupported-status changes |
| 6 | Independent DRAT checker, replay, bundles, VCD/trace store, cache, source manager, resource accounting, and batch workers | Restricted direct-assertion PASS/FAIL bundles and direct-cover hit/miss bundles are native for snapshot-supported projects; C++-created cover-miss/PDR artifacts, complete waveform artifacts, broad source checks, and resource gates remain |
| 7 | Native Windows GUI, offline HTML debug, build/install/package/release tooling and benchmark harness | GUI interaction compatibility; Windows, Ubuntu 24.04, macOS 15 arm64/x64 builds and install tests |
| 8 | Cutover | Full existing regression, all Rust unit gates, bundle compatibility, independent proof checks, supported-platform qualification, and performance gates pass before Rust becomes the release path |

The C++ source, existing test scripts, manifests, RTL fixtures, and documents remain available as reference material during migration. Equivalent Rust tests must be added before the corresponding C++ implementation is retired from the release path. No user RTL is modified.

## Performance policy

Capture comparable timing, peak memory, and package size on the same machine and workload before optimizing each hot subsystem. Preserve resource limits, scratch-disk behavior, and graceful `UNKNOWN` outcomes. Carry the current CAN FD objective—42 transitions within 95 seconds—as a named performance workload; do not claim it passes until the Rust build is measured on the same input and host. A faster result is accepted only if proof/replay outcomes and certificates remain valid.

## Wave 1 checkpoint — Rust CLI front door

**Unit:** Rust CLI front door.  
**End state:** `replace` as the final product entry point; during migration it forwards to the reference C++ executable for unported commands.  
**Dependency policy:** standard library and direct OS APIs only unless the owner approves a specific dependency.  
**Checkpoint result:** front door passes 5/5 bootstrap cases. The exact `--help` invocation is now native Rust; four of the five cases still fall back to the C++ reference (80% fallback). This is not a production cutover.

The Rust CLI has seven recorded app cases and replays 7/7; four cases still fall back to the C++ reference (57.1%). Exact `--help` and `--lex FILE` invocations are native Rust. The new `rust/frontend` lexer passes five Rust tests and exact stdout/stderr/exit-code differential checks on 224 checked-in SystemVerilog files. `rust/four-state` ports `PackedValue` and four-state `Word`; 10 Rust tests pass, and 14 focused outputs match the C++ oracle. `rust/json` ports the bounded JSON profile used by the bundle verifier; five parser tests pass. `rust/model` ports T-IR 0.3–0.5 replay fields and JSON writing; 19 model tests pass, including two exact C++ T-IR round trips. Formatting and Clippy pass. The lexer and T-IR crates are not yet used by RTL parsing or bundle verification; `parse_tir_model_for_replay` intentionally mirrors only the fields consumed by the C++ replay reader. Preprocessing, syntax parsing, elaboration, RTL/SVA lowering, SAT/proof engines, bundle verification, GUI, and delivery behavior remain unported. See `MAP.md` for measured status and `DECISIONS.md` for proposed architecture decisions.

## Latest checkpoint — unsigned packed transition BMC (2026-12-05)

The experimental `rust/transition` crate unrolls a deliberately narrow Q3A-TIR-0.5 profile: one clock, unsigned packed signals up to 64 bits, fully driven combinational/next-state equations, initial values, and a direct single-term assertion. Its CNF is built directly in flat solver storage. SAT assignments are checked against CNF; UNSAT results are accepted only after the separate DRAT checker validates the proof. This checkpoint describes the developer diagnostic. The separate, narrowly gated product `--bmc` PASS route is documented above; other product BMC results, bundle output, and `prove` remain on the C++ path.

Earlier full-crate evidence at this checkpoint: SAT tests 46/46. Current focused evidence after multi-bit `casez`: source-manager 56/56, transition 18/18, and app 1/1. Tests passed for all nine Rust crates. The packed parity runner matches frozen C++ T-IR bytes and bounded results for initialized 8-bit state copy/equality, 8-bit add/XOR, multi-bit `case`, and multi-bit `casez`; the latter's frame-1 witness is `q=3`. Exhaustive two-bit tests validate every unsigned comparison and add/subtract input pair. Transition frames now use one contiguous bit vector per frame with per-signal offsets. The sync-reset fixture still matches C++ and remains limited to a constant-active reset. The hierarchy vector equality fixture matches C++ T-IR and elaboration JSON. Packed supported operators are unsigned and limited to 64 bits; signed/four-state semantics and general implicit sizing remain unsupported. Temporal implications and assumptions still fail closed. Only the narrow bounded PASS result is routed natively; other product result semantics, bundle output, and full proof-path soundness remain open.

## Wave 4 follow-up — packed multiplication in R0.10

The Rust lowerer parses exact-width unsigned `*` expressions only when the manifest selects `Q3A-P0-R0.10`; the R0.9.1 fixture remains fail-closed. The transition encoder uses truncated partial-product columns and carry-save reduction, and both the transition evaluator and independent witness replay implement modulo-2^W multiplication. A 3-bit fixture's T-IR is byte-identical to a current-worktree C++ build under R0.10. The Rust diagnostic and native product `--bmc` route pass; the product route emits no fallback. The transition test checks all 272 operand pairs across widths 3 and 4 with CNF satisfiability for the correct output and UNSAT for a wrong output, plus replay. The replay test accepts the correct product trace and rejects a corrupted output. Evidence: source-manager 58/58, transition 20/20, app native-route test 1/1, Clippy with warnings denied, formatting, and the packed parity runner pass. This remains a narrow unsigned same-width operation; signed sizing, mismatched widths, broad R0.10 elaboration, and full `prove` remain open.

## Wave 3 checkpoint — Rust frontend slices (2026-12-05)

The Rust frontend contains a byte-oriented lexer, a partial SystemVerilog preprocessor, and an expression grammar that returns source token spans. The preprocessor covers macros, conditional directives, includes, token paste/stringification, continuations, and default nettype state. The expression parser covers profile-aware operators, concatenations/replications, selects, and selected system functions. The frontend has 21 unit tests and Clippy passes. These slices are not connected to the product parser or CLI and are not full C++ differential equivalents. Module declarations, statements, full SVA grammar, elaboration, and all dependent formal workflows remain open.

## Wave 3 checkpoint — Rust module headers (2026-12-05)

`rust/frontend::parse_module_headers` now finds module boundaries and delegates each header to `parse_module_header`. The header AST retains token spans and source locations for parameters, port ranges/defaults, and the module body. It models package imports, typed and untyped parameter groups, ANSI and non-ANSI port names, scoped alias names, packed/unpacked dimensions, input-only defaults, storage markers, implicit-net classification, and profile-gated `inout`; unsupported type parameters, aggregate types, and integer port types are diagnosed rather than silently accepted. Bodies remain unparsed token ranges.

Evidence: 32 frontend tests pass; Clippy with warnings denied, formatting, and `git diff --check` pass. Tests include the repository's `hierarchy_vectors.sv` and `parameterized_hierarchy_vectors.sv`. The baseline C++ sourcecheck returned `PARSED` for `hierarchy-named.q3a` and `parameterized-hierarchy.q3a`; this verifies the reference fixtures are valid, while Rust tests currently compare header fields to expected fixture structure rather than exact full-parser output. The stage is not integrated into the product CLI and does not establish full frontend equivalence.

## Wave 3 checkpoint — Structural module-body parsing (2026-12-05)

`parse_module_bodies` parses selected elaboration-relevant items: body parameters/localparams, scalar and scoped alias signal declarations, continuous assignments, and module instances with named/positional parameter overrides and port connections, shorthand named connections, and `.*`. The AST retains source locations and expression token spans. Unknown or unsupported items return explicit diagnostics; procedural blocks, generate constructs, aggregate types, and properties are not skipped or claimed as supported.

Evidence: 37 frontend tests pass; Clippy with warnings denied, formatting, and `git diff --check` pass. Tests include real hierarchy and parameterized-hierarchy fixtures and assert procedural syntax is explicitly unsupported. This is a structural parsing slice only: no full C++ parser differential, name/type resolution, elaboration, or product CLI integration is claimed.

## Wave 3 checkpoint — Procedural process syntax (2026-12-05)

`parse_module_bodies` now delegates `always_ff`, `always_comb`, `always_latch`, and supported `always` forms to a process parser. The process AST preserves the clock, development-profile asynchronous reset, sensitivity expressions, and falling-edge marker. The statement AST covers blocks, labels, `if/else`, `case`/`casez`/profile-gated `casex`, blocking/nonblocking/selected compound assignments, task-call syntax, and bounded procedural `for` headers. The parser distinguishes unsupported profile constructs and enforces nesting, item, case, and event-list limits. A bounded-expression boundary defect was fixed: the exclusive `end` token is no longer consumed as an operator.

Evidence: 46 frontend tests pass, including the checked-in `counter4_sequential.sv`; Clippy with warnings denied, formatting, and `git diff --check` pass. The Rust app crate also compiles and its help test passes. Tests cover comma and `or` asynchronous-reset separators, a three-item generic sensitivity list, block-local scalar and scoped-alias declarations, and reject asynchronous reset in the released profile. Block-local declaration initializers and unpacked arrays, aggregate types, `foreach`, `break`/`continue`, task/function declarations, generate syntax, SVA, semantic elaboration, full C++ parser differential coverage, and product CLI integration remain open. This parser stage does not yet produce RTL transition semantics.

## Wave 3 checkpoint — Packed typedef syntax (2026-12-05)

The module-body parser recognizes scalar packed aliases, enumerated types with implicit/explicit enumerators, packed structs with scalar or named-type fields, and profile-gated packed unions. The AST retains field/member order, declared signedness, packed range expression spans, and explicit enum initializer spans. Unpacked aggregates and unsupported aggregate forms return explicit diagnostics. Type aliases are recorded but are not yet resolved across module/package/import scopes, and they do not yet affect port width or elaborated signal types.

Evidence: 48 frontend tests pass, including the checked-in counter RTL, scalar alias/enum/packed-struct fixture, and rejection of an unpacked struct in the released profile. Clippy with warnings denied and `cargo fmt --check` pass. Semantic type resolution, inline aggregate declarations, generate-scoped aliases, package export/import, enum value elaboration, and the Rust product parser integration remain open.

## Wave 6 checkpoint — Direct Rust DRAT checker (2026-12-05)

`rust/sat` now exposes an initial `verify_drat` library API for direct DIMACS and DRAT text inputs. It ports the C++ checker's normalized active clause database, two-watched-literal Reverse Unit Propagation (RUP), Resolution Asymmetric Tautology (RAT) pivot search and resolvents, clause deletion, terminal empty-clause requirement, and configurable safety ceilings for variables, clauses, records, literals, line length, and checker-owned memory. It does not clone the active formula to measure or check each RUP query; large vectors use fallible reservation and actual workspace capacities are checked against the configured memory ceiling.

Evidence: all 22 `q3aformal-sat` tests pass, including 4,608 two-variable formula/candidate pairs checked against independent full-clause-scan RUP and RAT oracles; positive RUP, RAT-only derivation, watch relocation, deletion normalization, false proof, malformed framing, and resource-stop cases pass. Clippy with warnings denied and formatting pass. The existing C++ checker regression passes, reporting its 1,920 four-variable proof prefixes, 3,328 three-variable RUP/RAT candidate additions, and other bounded soundness checks. These results establish a tested library slice, not product parity or a formal proof of checker soundness. No schema-2 proof-artifact identity/hash/framing, streaming file reader, product command, Rust proof generation, PDR integration, or Rust-Anything gate has been completed. Continue by porting the artifact wrapper and compare Rust results against saved C++ checker fixtures before any product wiring.

## Wave 6 checkpoint — Schema-2 proof artifact library (2026-12-05)

`rust/sat` now provides schema-2 DRAT artifact writing through `std::io::Write` and validation against caller-supplied expected metadata. It checks query-kind/checker-id/digest grammar, model/query hash identity, declared proof-record count, query-kind-specific safety ceilings, LF/CRLF, `proof_begin`, `proof_end`, blank trailers, and rejects nonempty data after the trailer. Artifact validation feeds borrowed proof-line slices into the RUP/RAT checker without allocating a second proof-body buffer. The SHA-256 primitive is now implemented separately; artifact hashing, file-backed artifact streaming, and product command integration remain open.

Evidence: all 27 `q3aformal-sat` tests pass; five added artifact tests cover writing/verification, schema and identity mismatch, short/excess record counts, zero records, malformed sentinels, trailer data, CRLF/comments, line limits, and query-kind ceilings. Clippy with warnings denied and formatting pass. The direct DRAT tests still include 4,608 two-variable RUP/RAT pairs against independent full-scan oracles. Existing C++ checker regression remains green. This is not yet a differential run of Rust over the complete saved C++ artifact corpus and does not complete proof-artifact parity.

## Wave 6 checkpoint — Bounded streaming artifact verification (2026-12-05)

`verify_drat_artifact_from_reader` now consumes artifact data through `Read` using a bounded line reader and one reusable line buffer. It checks metadata, exact model/query identities, declared proof-record counts, DRAT proof lines, end sentinel, and trailers without first materializing the full artifact. The byte-slice verifier remains available and delegates to the streaming path. `verify_drat_artifact_stream_for_inputs` hashes the serialized T-IR stream and validates a streamed artifact against the exact query-CNF bytes; the CNF itself is still supplied as an in-memory slice to the checker. The existing writer already streams staged DRAT records through `Read` to `Write`.

Evidence: all 40 `q3aformal-sat` tests pass, including a custom reader that returns short chunks, injected I/O failure reporting, line-limit enforcement, and a hash-bound streamed-input integration case. Clippy with warnings denied and formatting pass for the crate. Full C++ artifact-corpus differential, product command integration, and end-to-end bundle flows remain open.

## Wave 6 checkpoint — Portable SHA-256 primitive (2026-12-05)

`rust/sat` now includes a pure Rust, dependency-free SHA-256 implementation with incremental updates, 32-byte digest, lowercase hexadecimal output, generic `Read` hashing, and exact-declared-size stream hashing. Exact-size mode rejects both early EOF and trailing bytes, matching the source-manager utility's data-integrity contract without relying on Windows CNG, macOS CommonCrypto, or Linux AF_ALG.

## Wave 5 checkpoint — Rust SAT diagnostic command (2026-12-05)

`rust/app` dispatches a Rust-only `--sat-dimacs` diagnostic to `q3aformal-sat`. This command is a development harness for the solver; it is not a command in the shipped Q3AFORMAL product interface and does not constitute SAT-engine integration into RTL/SVA proof runs. It reads DIMACS from a buffered file reader, calls the Rust CDCL solver, and emits status, statistics, model, diagnostics, and exit codes. The DIMACS parser shares one validation state machine between slice and reader APIs and retains only the normalized CNF and current line while parsing. The C++ executable remains the reference for the actual product CLI.

Historical evidence at that SAT-diagnostic checkpoint: the aggregate 17-case replay passed 17/17; before the native project-parse slice was connected, four of the seven original product cases still fell back. The current replay result and 4/7 native coverage are recorded in the project-parse checkpoint below. Direct comparisons exposed and corrected an invalid-assumption diagnostic mismatch. Rust still produces no RTL/SVA formal proof, and no runtime or memory improvement is claimed.

Evidence at this checkpoint: the crate had 31 passing tests, including standard SHA-256 vectors for empty input, `abc`, the multi-block FIPS example, and one million `a` bytes; split updates at non-block boundaries; buffered and exact-size streams; interrupted reads; and size mismatch errors. Formatting and Clippy with warnings denied passed. At this checkpoint the primitive was not connected to artifact metadata, cache, bundles, or the product CLI; the later hash-bound artifact checkpoint records the follow-up integration. No cross-platform build matrix has run for the Rust crate.

## Wave 5 checkpoint — Direct T-IR k-induction core (2026-12-06)

`rust/transition` now provides an experimental k-induction API for the accepted direct one-term assertion subset. For depth `k`, the base query constrains T-IR initial values and checks property frames `0..k-1`. The step query omits initial values, assumes the predicate on frames `0..k-1`, encodes `k` transitions, and asks whether the predicate can be false at frame `k`. `Proven` requires UNSAT for both obligations and successful independent DRAT validation of both proofs. A reachable SAT base witness is already replay-validated before it can be classified as `Counterexample`; a SAT induction step is `NotKInductive` and is never labeled as a reachable design failure. Unknown solver results remain `Unknown`.

The transition crate passes 28/28 tests and Clippy with warnings denied. The focused tests cover a k=1 proof, an invariant requiring k=2 (k=1 step SAT then k=2 step UNSAT), and a reachable base failure. `fixtures/run-k-induction-parity.ps1` compares normalized C++/Rust base status, step status and final status for the frozen `known-pass-combinational` design at k=1 and k=2; both engines report UNSAT/UNSAT/PROVEN. CNF bytes, proof artifacts and source-to-T-IR lowering are not compared by this runner. The primitive is not wired to the shipped `prove` command, does not handle assumptions, temporal sequences, reset/history semantics, or create product bundles, and is not yet a completed product port unit.

**Soundness follow-up (2026-12-06):** Added an explicit initial-model feasibility query before induction. A contradictory initial model returns `InconsistentModel` and cannot reach `Proven`; its UNSAT feasibility query also requires DRAT acceptance. The transition crate is now at 29/29 tests, including this fail-closed case.

**Project diagnostic and witness replay follow-up (2026-12-06):** Added hidden `--rust-induction-project PROJECT --property NAME --k K` dispatch. It source-lowers the existing restricted project subset, invokes the Rust k-induction API, and reports the base/step classifications without changing shipped `prove`. SAT step assignments are now decoded and checked by an encoder-independent replay that omits initial values, verifies every combinational and transition equation, checks the induction hypothesis for frames `0..k-1`, and checks the target is false at frame `k`. A tampered step trace is rejected. The parity runner now checks four RTL-to-result cases against C++ product `prove`: tautology proofs at k=1 and k=2, a non-inductive k=1 step, and a reachable k=2 base failure. Final status/exit codes match; reachable base and unconstrained step witnesses are replay-validated. `cargo test` passes 29/29 transition tests and 6/6 app tests; app/transition Clippy with warnings denied and the parity runner pass. This remains a developer diagnostic, with no shipped `prove` route, product bundle/JSON parity, or CNF/proof byte comparison.

## Wave 5 checkpoint — Streamed DRAT generation (2026-12-05)

The standalone Rust CDCL solver now exposes `solve_cnf_with_drat`, which streams learned clauses and the terminal empty clause as textual DRAT records to a caller-provided `Write` sink. Temporary assumptions are rejected for proof mode, matching the product contract that proof queries must encode assumptions into the CNF. A zero record limit means unlimited; when a configured limit or search budget stops the run, the result is `UNKNOWN` and reports zero complete proof records. Sink failures propagate as solver errors so the caller can discard the staged artifact.

Evidence: the SAT crate has 37 passing tests. New cases independently check generated proofs for a learned-clause conflict, an explicit empty input clause, and every UNSAT formula in the exhaustive two-variable corpus; reject incomplete proof prefixes and decision-limited searches as complete proofs; confirm staged learning traces from SAT runs are not reported as proofs; reject assumptions in proof mode; and propagate output failures. A library integration case streams a proof through the schema-2 artifact writer and validates the resulting artifact. The Rust proof sink does not retain a second in-memory copy of the proof. This is still a standalone library path: model/query hash generation, product CLI, BMC, and PDR are not connected, and no C++ checker corpus differential has run yet.

## Wave 6 checkpoint — Hash-bound streaming artifacts (2026-12-05)

The artifact library now derives schema-2 model and query digests from exact serialized T-IR and CNF `Read` streams using the portable SHA-256 implementation. `verify_drat_artifact_for_inputs` recomputes those identities from the supplied model stream and exact CNF bytes before validating metadata and the DRAT proof. `write_drat_artifact_stream` copies the staged proof body from a `Read` source into the artifact `Write` sink, avoiding a second full proof-body buffer; the existing slice API remains a convenience wrapper.

Evidence: the SAT-to-artifact test now streams a generated DRAT body through the schema-2 writer, verifies the artifact against the original model/CNF, and rejects altered model bytes and altered exact CNF bytes. The existing 37 SAT crate tests pass with clean formatting and Clippy. This remains library-only: Rust T-IR/CNF production, file ownership/locking/staging, product commands, PDR, cache, and C++ checker/artifact corpus differential remain open.
## Wave 3 checkpoint — Native project-parse path (2026-12-05)

`rust/frontend` now parses labeled clocked assertion/assumption/cover items with one explicit edge, `$past`, and one top-level overlapped or non-overlapped implication. Delay and repetition sequences remain explicitly unsupported. The parser records expression spans; it does not implement SVA elaboration or proof semantics.

The new `q3aformal-source-manager` path loads a restricted set of version-1/version-2 manifests with explicit SystemVerilog source entries, computes the canonical `Q3A_INPUT_ID 1` digest, preprocesses the supported input, and invokes the Rust structural parser. The front door natively answers `--parse-project MANIFEST --json` for this subset. Other directives and unported RTL constructs return to the frozen C++ reference. Filelists, include resolution, source roots, non-default profiles, full diagnostics, and complete input locking remain open. The Rust slice limits manifests to 4 MiB and each source to 64 MiB.

Evidence: `q3aformal-frontend` has 50 passing tests; `q3aformal-source-manager` has two passing tests, including byte-exact JSON and source-digest agreement with the frozen C++ fixture. The app has one passing test. Clippy with warnings denied and formatting checks pass for the changed Rust crates. The rebuilt front door passes all 17 saved cases; 3/17 still fall back, and 4/7 original product cases run natively. No RTL/SVA proof is produced and no performance improvement is claimed.

## Wave 3 checkpoint — Direct-property inventory (2026-12-05)

`properties MANIFEST --json` now has a native Rust path for a deliberately small subset: one explicit source file with one top module, explicitly declared one-bit expression operands, labeled clocked assert/assume/cover properties, and `posedge` clocks. For this case, the property signal lists are the direct RTL references plus the clock, so the Rust implementation does not need to invent history or elaboration signals. Unsupported cases return to the frozen C++ executable; this includes multiple source files/modules, vector-valued property expressions, the saved PDR pipeline property inventory because it uses `$past`, falling-edge clocks, implication/sequence forms, hierarchy, unresolved names, and parameterized modules. This command lists source properties only; it does not lower the RTL or produce a proof. The existing `--parse-project` path continues to tokenize and release sources one at a time; the property slice does not change that memory behavior.

Evidence: source-manager has five passing tests, including source locations and signal ordering for all three property kinds, and fallback guards for reference-rejected falling-edge clocks and vector-valued expressions. The reference executable and Rust front door returned identical JSON and exit code for the direct-property fixture. The existing `properties-pdr-pipeline` replay remains a C++ fallback and matched the frozen output. Source-manager and app Clippy pass with warnings denied; formatting passes. The saved 17-case replay remains unchanged and passing; no RTL/SVA proof is produced and no performance improvement is claimed.

## Wave 3 follow-up — Scalar `$past` property inventory (2026-12-05)

The native `properties MANIFEST --json` path now recognizes a deliberately bounded history form: one explicit source/module, labeled properties on a positive edge, one-bit scalar signals, and at most one `$past(signal, positive_decimal_depth)` call in a property with no implication. The depth is capped at 256 in this slice. It shares history chains across properties and emits the same history-data and history-valid names/order as the C++ lowering for this supported form. Direct simple implication properties without `$past` remain supported. Projects needing multiple `$past` calls in one property, `$past` within an implication or sequence, vectors, other delays/repetitions, parameterized or multi-module hierarchy, or unrecognized types continue through C++ fallback. This command produces a property inventory only; it does not lower a transition model or prove an assertion.

Evidence: source-manager has six passing tests, including byte-exact match against the frozen PDR pipeline `properties --json` fixture with shared `$past` history across two properties. The Rust Anything saved app suite passes 17/17 with 1/17 fallback (5.9%); six of the seven product CLI cases execute natively, with only `elaborate-project` still delegated. Frontend 50/50 and app 1/1 tests pass; source-manager/app Clippy with warnings denied and formatting checks pass. No formal proof or performance improvement is claimed.

## Wave 1 follow-up — No-argument usage (2026-12-05)

The Rust front door now handles the no-argument invocation natively, writing the legacy usage line to stderr and returning exit code 2. The usage text is kept byte-compatible with the frozen sourcecheck behavior, including Windows CRLF output.

Evidence: Rust Anything replay passed the `no-args` case and the complete saved suite (17/17). The full replay fallback rate is now 11.8% (2/17), with the original seven product cases at five native and two fallback. App formatting and Clippy pass. No formal proof behavior changed.

## Wave 3 checkpoint — Manifest filelists, declared roots, and external-root lists (2026-12-05)

`rust/source-manager` expands ordered project-local and declared-external-root manifest-v2 filelists with nested `-f`/`-F`, `+incdir+`, and `+define+`; resolves active includes; and accepts explicit RTL sources under a declared `source_root`. Relative includes from an external source and explicit virtual `include_dir "q3a_external/N/..."` paths resolve within authorized roots. External RTL and headers receive the same virtual identity paths used by C++. Library-search options, archived filelist bytes, and full include/bundle semantics still fall back.

Evidence: source-manager has 13 passing tests. The project-local nested filelist/include fixture and the external-root fixture (nested `-F`, external `+incdir+`, source-relative include, and virtual manifest `include_dir`) match frozen C++ `--parse-project --json` output byte-for-byte, including source order and digest. A direct executable-to-executable comparison also passed. The rebuilt Rust app passes all 18 saved replay cases; one (`elaborate-project`) falls back to C++. Source-manager and app tests, Clippy with warnings denied, and formatting pass. The direct external-root fixture is not registered as a saved app case. No RTL/SVA proof result, complete manifest parity, resource improvement, or speedup is claimed.

## Wave 3 follow-up — Filelist snapshots and library lookup (2026-12-05)

The Rust project model now retains each expanded filelist's original bytes, SHA-256 digest, virtual archive path and C++ first-visit order. `Arc<[u8]>` shares the exact filelist buffer between expansion and the snapshot. The project model accepts filelist `-y` library directories and `+libext` suffixes, with C++-compatible default suffix order `.v`, then `.sv`. During source parsing, it walks direct module dependencies in compilation order, selects the first matching source using library-directory-then-extension priority, and appends parsed library units so nested module dependencies can be found. Unsupported module syntax and invalid/unreadable library candidates still return to the C++ fallback.

Evidence: source-manager has 16 passing tests. Frozen C++ parse outputs match exactly for (a) local library lookup with competing `.sv` and `.v` candidates and (b) a declared external source root with nested external filelists, `+incdir+`, `-y`, custom `+libext`, source-relative and configured includes, and a library module reached through an RTL instance. The Rust app builds; its help test passes 1/1, replay passes 18/18 with one C++ fallback, and app Clippy with warnings denied and format checks pass. The fixtures remain source-manager tests rather than saved app replay cases. Filelist bytes are now retained in the project model, but Rust bundle capture/reopen/verification is not implemented; no formal proof, bundle parity, resource improvement or speedup is claimed.

## Wave 6 follow-up — Bundle integrity-envelope reader (2026-12-05)

Added the first Rust run-bundle verification layer in `rust/bundle`. It validates the exact `manifest.sha256` sidecar, `Q3A-RUN-BUNDLE-1` schema marker, unique artifact paths, portable path containment, symlink-free traversal, regular-file types, byte sizes, and streamed SHA-256. Re-reading an artifact applies a caller-provided size cap and rechecks its bytes. This layer does not validate manifest cross-references, reconstruct project/model semantics, regenerate queries, check DRAT, replay counterexamples, or validate waveforms.

Evidence: `cargo test --manifest-path rust/bundle/Cargo.toml` passes 5/5; Clippy with warnings denied and formatting pass. Rust Anything app replay passes 18/18 with one C++ fallback (`elaborate-pdr-pipeline`). The bundle crate is not wired into `rust/app`, and this checkpoint has no frozen-C++ generated bundle fixture, so bundle compatibility is not yet demonstrated. No proof feature, speedup, or memory reduction is claimed.

## Wave 6 follow-up — Source-snapshot bundle payload mapping (2026-12-05)

`rust/source-manager` now exports a bounded snapshot of the exact manifest, parsed RTL sources (including supported library sources), active headers, and expanded filelists with shared immutable byte buffers and SHA-256 identities. `rust/bundle` maps those records to the existing C++ archive paths and roles: `source-snapshot/project.q3a`, `source-snapshot/rtl/...`, and `source-snapshot/filelists/...`. Source/header duplicate paths follow the C++ first-entry rule; filelist path collisions are rejected.

Evidence: source-manager tests pass 17/17; bundle tests pass 6/6; bundle Clippy with warnings denied and formatting pass. The Rust app builds and its saved replay passes 18/18 with one C++ fallback. Payload path/role layout is asserted against the C++ writer's source contract, but no complete generated C++ bundle fixture has been compared. The manifest/summary serializer, staged directory publication, semantic bundle validation, and product CLI wiring remain open. No proof, speed, or memory claim is made.

## Wave 6 follow-up — Frozen C++ source-snapshot bundle comparison (2026-12-05)

Generated a one-transition `BOUNDED_PASS` bundle with the frozen C++ executable from a temporary supported project using a nested filelist and `-y` library source. An ignored Rust integration test opens that bundle with the Rust integrity reader, then captures the same project through `rust/source-manager` and compares every source-snapshot payload's archive path, role, byte count and SHA-256 with the C++ manifest. The generated bundle and project are retained only in ignored build output.

Evidence: the integration test passes 1/1 against the C++ bundle; the default Rust bundle suite remains 6/6 unit tests (the integration test is ignored unless a reference bundle and project are supplied). This demonstrates integrity and source-snapshot record parity for the fixture. It does not compare the full manifest bytes, write a Rust bundle, or validate semantic proof/query/trace evidence. The Rust application remains 18/18 in saved replay with one C++ fallback.

## Wave 6 follow-up — Summary and property-result serialization (2026-12-05)

Added Rust serializers for the existing `summary.json` and per-property result artifact formats. They preserve C++ field order, query/signal order, compact layout, newline termination, and byte-compatible JSON string escaping. The frozen C++ bundle integration check now serializes its parsed summary and property result through Rust and requires exact byte equality, in addition to comparing source snapshot metadata and artifact records.

Evidence: `cargo test --manifest-path rust/bundle/Cargo.toml` passes 9/9 unit tests; the ignored C++ bundle integration test passes 1/1 when supplied the retained fixture; Clippy with warnings denied and formatting checks pass for bundle and source-manager. The full manifest serializer, artifact writing/staging, atomic publication, end-to-end Rust bundle creation, semantic evidence checks, and product CLI wiring remain open. No proof correctness, performance, memory or complete-migration claim is made.

## Wave 6 follow-up — Full bundle writer and frozen round-trip (2026-12-05)

Added the full C++-compatible manifest serializer and a Rust bundle writer. The writer computes artifact sizes and SHA-256 values from the bytes it will write, rejects duplicate or unsafe paths, validates project-manifest/model/query links against the summary and property result, writes into a unique staging directory next to the destination, and publishes only after all files and the manifest sidecar are complete. The existing `artifacts` inventory is regenerated from the staged payloads; property and summary artifacts are serialized by the Rust serializers. It does not claim proof or trace semantic validation.

The frozen C++ integration test now reads the reference BMC bundle, rebuilds it through the Rust writer in a temporary directory, reopens it with the Rust integrity reader, and compares the manifest and every listed artifact byte-for-byte. This verifies the current one-query BMC fixture end-to-end, including filelists and library-source snapshots.

Evidence: bundle tests pass 9/9; the explicit C++ fixture round-trip passes 1/1; source-manager tests pass 17/17; Clippy with warnings denied and Rust formatting checks pass. Product CLI wiring, broader manifest/result-state coverage, independent proof/trace checking, and full Q3AFORMAL migration remain open. No speed, memory or proof-strength improvement is claimed.

## Wave 7 — Product DRAT proof-check CLI (2026-12-06)

Ported the separately shipped `q3aformal-proofcheck` product command to `rust/app`. The new binary supports version reporting, DRAT generation, and DRAT checking; validates schema and model/query identities; streams large CNF and artifact inputs; protects opened inputs against writes; stages proof output and publishes only after checking. Rust-generated and C++-generated proofs cross-validate in both checker implementations.

Evidence: focused CLI tests pass 9/9. Across all 9 Rust crate manifests, 247 tests pass and one C++ bundle fixture integration test is ignored; `cargo fmt --check` and Clippy with `-D warnings` pass for every crate. Both implementations produce a valid certificate for the same small UNSAT CNF, but their proof bytes and search statistics differ (C++ 3 records/3 nodes; Rust 2 records/1 decision). The initial host memory sampler is documented in Wave 8; per-allocation callbacks, a macOS build, and broader proof corpus parity remain open. No speed or memory improvement is claimed.

## Wave 8 — Proof-check host memory budget (2026-12-06)

Ported the proof-checker's host-aware process and physical-memory budget into `rust/app/src/memory_budget.rs`. The implementation handles Windows process-private and available physical memory, Linux `/proc` counters with cgroup v2 ancestor limits, and macOS available-page and process RSS sampling. It applies the C++ default ceiling/reserve policy and validates both memory environment variables. `q3aformal-proofcheck` checks the budget before input work, after CNF parsing, before solving, and before DRAT verification, and passes current remaining headroom to the checker.

Evidence: app `cargo check --all-targets --offline`, formatting, and Clippy with `-D warnings` pass on Windows. The proof-recording solver path now polls memory before initial state, conflict analysis, and learned-clause growth, but this does not cover every individual Rust allocation. macOS uses peak RSS instead of `phys_footprint`, and Linux/macOS target builds plus runtime checks remain open. This change does not claim measured memory parity.

## Wave 9 — Disk-staged DRAT generation (2026-12-06)

Ported the proof generator's output path to bounded-memory staging: Rust streams DRAT records into a body file beside the staged schema-2 artifact, then frames, verifies, and publishes the final artifact. Temporary files are removed when solving returns SAT/UNKNOWN or when creation fails before publication.

Evidence: app formatting, all-target offline `cargo check`, and Clippy with warnings denied pass on Windows. App tests were not rerun for this change. This removes the full proof body's duplicate in-memory `Vec`; it adds temporary disk usage. Solver memory callbacks now cover initial-state, conflict-analysis, and learned-clause growth points, with capacity-aware checks for all Rust allocations still open.

## Wave 10 — SAT proof-search memory callbacks (2026-12-06)

Added an optional callback-enabled DRAT solver entry point and connected the proof CLI's host budget to it. The solver checks estimated initial working storage, potential conflict-analysis scratch growth, and each learned-clause append before those phases allocate. The learned-clause path computes vector capacity deltas and performs fallible exact reservations for literal, offset, and watch-link storage. Memory stops propagate to the CLI as `UNKNOWN` with the memory-budget diagnostic; non-memory solver errors keep their existing error mapping. Existing solve APIs remain source-compatible.

Evidence: app `cargo check --all-targets --offline`, formatting, and Clippy with warnings denied pass on Windows. The solver test suite was not rerun. This does not yet cap every individual allocation: callbacks for other vector growth and watch-position relocation, query encoders/`CnfBuilder`, and Linux/macOS runtime checks remain work.

## Wave 11 — DIMACS parser memory checkpoints (2026-12-06)

Added an incremental DIMACS parse API with a host-budget callback before line-buffer, pending-clause, and normalized CNF storage growth. Added artifact verification API that uses this parser callback; `q3aformal-proofcheck` now applies it in both `--create-drat` and `--check-drat` before invoking solver or DRAT checking. Resource-related parse stops remain distinguishable from malformed input and map to the existing inconclusive/resource-limit CLI result.

Evidence: app formatting, all-target offline `cargo check`, and Clippy with warnings denied pass on Windows. Parser/CLI tests were not rerun. This callback does not cover slice parser callers, `CnfBuilder` query encoding, all internal allocator overhead, or every watch-position relocation.

## Wave 12 — DRAT checker host-memory checkpoints (2026-12-06)

Connected the proofcheck host-memory callback beyond DIMACS parsing into the independent DRAT checker and streamed artifact reader. It now checkpoints before artifact line-buffer growth, copying normalized CNF clauses into the checker database, growing a candidate clause, allocating RUP propagation workspace, allocating RAT resolvents, and appending accepted proof clauses. The checker still retains its deterministic `maximum_memory_bytes` accounting; the host callback adds fresh process/available-memory checks at these allocation phases. Existing APIs without a callback remain source-compatible.

Evidence: all-target offline `cargo check`, Clippy with warnings denied, formatting, and `git diff --check` pass on Windows. The test suite was not run. The callback does not cover all allocator over-allocation, every queue/watch mutation, `CnfBuilder`, slice-only APIs, or non-Windows runtime behavior. Small, length-capped metadata field copies remain outside the dynamic callback. This does not claim complete allocator accounting or measured memory parity.

## Wave 13 — Experimental Rust PDR candidate-search route (2026-12-06)

Added a developer-only `--rust-pdr-candidate-project` command that lowers the existing supported RTL subset to T-IR and runs the new direct-property PDR search:

```text
q3aformal-sourcecheck --rust-pdr-candidate-project PROJECT --property NAME --depth 128 [--max-queries 10000] [--candidate-cnf FILE]
```

It reports only `INVARIANT_CANDIDATE`, `COUNTEREXAMPLE_CANDIDATE`, `INCONSISTENT_MODEL`, `UNKNOWN`, or `RESOURCE_LIMITED`; it never emits product `PROVEN`/`FAIL`. An invariant candidate can optionally be exported as a DIMACS state formula, with bit-variable comments and an explicit uncertified marker. The normal `prove` route is unchanged.

`--max-queries` is a shared cap across PDR search, invariant certification, and the bounded BMC query used to validate a counterexample candidate. Each certification/replay SAT call is also limited to 100,000 decisions and 2,000,000 propagations, matching the search limits, with restart behavior selected from the model's CNF encoding profile. The output reports the consumed and maximum query counts; stages that exhaust the remaining budget or hit a SAT limit return `RESOURCE_LIMITED`/`UNKNOWN` rather than exceeding the cap or running unbounded.

The candidate-search core uses the existing Rust SAT engine and bounded unsigned T-IR transition encoder. For an invariant candidate, a separate API now checks initial feasibility and each initiation, consecution, and property-safety obligation; every UNSAT query must pass the independent DRAT checker. The CLI labels a successful result `CERTIFIED_FOR_TIR`, never product `PROVEN`. A SAT query rejects the candidate; solver or query limits return an inconclusive status. The optional candidate CNF is not a proof artifact and does not include the checked DRAT records. For a counterexample candidate, a separate bounded BMC query through the search depth looks for a concrete trace and the transition replay checker validates it; this is not reconstruction of the PDR predecessor chain. The printed trace is capped at 1 MiB and marked if truncated. The search/certification setup also removes duplicate initial-state base encodings (five retained query templates became four for search; four became three for certification); this reduces duplicate storage structurally, but no RAM measurement is claimed. Rust formatting, offline all-target compilation, and strict Clippy pass on Windows; tests were not run. PDR product integration, RTL-to-T-IR semantic evidence, cross-encoder parity, portable artifacts, broad RTL/SVA support, and the remaining product C++ subsystems are still open.

## Wave 14 — Multi-label procedural case lowering (2026-12-06)

The developer-only source lowerer now accepts comma-separated labels on a supported `case` or `casez` item in both state-update and `always_comb` assignment trees. It emits one ordered match arm per label, with each arm using the original item's update expression. This preserves the ordinary non-`unique` case selection behavior for the supported unsigned, known-value subset and avoids rejecting a common legal syntax form. `unique`/`priority` qualifiers, `casex`, X-containing `casez` labels, and other previously rejected forms remain out of scope. The product lowerer is unchanged.

Evidence: source-manager formatting, all-target offline `cargo check`, and strict Clippy pass on Windows. Tests, C++ T-IR comparison, and runtime evaluation were not run; therefore this syntax/lowering increment is not behaviorally verified and must not be treated as a product capability gate.

## Wave 15 — Rust build-identity generator

Added `rust/build-identity`, a dependency-light Rust command-line implementation of the existing `scripts/linux_build_identity.py` generator. It scans the same eleven C++ component trees, computes the same path/content fingerprints, collects Git commit/tag/dirty metadata, builds the same sorted JSON input for the build ID, and emits the same `q3a_build_info.hpp` declaration layout. Linux/macOS CMake calls the Rust binary with Cargo and places its target directory under the CMake build directory. Rust source is now the build-identity provenance input. Python is optional at CMake configure time and is used only to register the current Python-authored CTest checks; without Python, the product can configure/build but those checks are not registered. The Python generator remains as a historical/reference implementation.

Evidence: all ten Rust crates pass offline `cargo check`, strict Clippy with warnings denied, and formatting on Windows. The command was not run, no output/header parity was measured, and no Linux/macOS CMake build was performed. The provenance input changed from the Python reference source to the Rust generator, so the build ID is expected to change. This remains an ungated implementation slice, not a completed port. The sourcecheck/proofcheck binaries and all formal semantics remain C++.

## Wave 16 — Restricted packed enum lowering (2026-12-06)

The developer-only single-module `--lower-project` path now resolves local `typedef enum logic|bit [range]` aliases with 1–32-bit packed widths, nonnegative implicit or explicit values that fit the declared base width and signed 32-bit evaluator, and signals declared through those aliases. Enum member names become expression constants for supported equations, case labels, and direct assertions. The current T-IR JSON schema serializes these as bit-vectors/literals and does not preserve enum type names or declarations in the artifact; the internal Rust layout retains the alias only during lowering. Signed enums, non-logic/bit bases, duplicate/colliding names, aggregate enum bases, package/import scope, enum ports, enum casts, and values above the evaluator range remain rejected. The released product lowerer explicitly does not accept enum typedefs, and no product route was widened.

Evidence: source-manager `cargo check --offline`, strict Clippy with warnings denied, and rustfmt pass on Windows. Tests, C++ T-IR differential comparison, and runtime proof were not run. Therefore this is an experimental syntax/lowering increment, not verified SystemVerilog enum semantics; do not route it to product proof until a frozen fixture and independent semantic/parity evidence exist.

## Wave 17 — Flat packed-struct field reads (2026-12-06)

The same developer-only single-module lowerer now resolves flat `typedef struct packed` aliases whose fields are unsigned scalar `logic`/`bit` vectors or previously declared packed enum aliases. It computes declaration-order packed offsets and lowers one-level reads such as `cfg.enable` into fixed T-IR `select` expressions. The Rust transition encoder and independent witness replay now evaluate these fixed slices. Total struct width is limited to 64 bits. Nested structs, unions, field writes, field ranges, arrays, signed fields, inline enum declarations, and product routing remain unsupported. Both experimental enum and struct resolution are gated by the developer lowerer; the product lowerer rejects them.

Evidence: source-manager and transition crates pass offline `cargo check`, strict Clippy with warnings denied, and rustfmt on Windows. No tests, C++ T-IR differential, source-level execution, or proof were run. This is not verified aggregate semantics and must not be promoted to product routing without frozen C++ oracle coverage and independent checking.

## Wave 18 — T-IR sequence shape and horizon utilities (2026-12-07)

Ported the C++ T-IR sequence path validation, term/transition consistency checks, maximum finite sample offset, bounded scalar horizon, and same-sample classification into the Rust model crate. The semantic-key comparison intentionally ignores source locations and lowering-only metadata to match the C++ helper. This supplies shared structural validation for later multi-step SVA lowering and proof work but is not connected to CLI elaboration, BMC, induction, PDR, or product proof routes.

Evidence: model crate offline `cargo check`, strict Clippy with warnings denied, and rustfmt pass on Windows. No tests or direct C++ result comparison were run. Multi-step SVA matching and proof semantics remain unported; this is a data-model utility, not SVA support by itself.

## Wave 19 — Bounded induction property horizon (2026-12-07)

Ported the C++ bounded induction eligibility calculation for standalone sequence properties and overlapped/non-overlapped implications, including the 10,000-sample cap and legacy versus operand-specific history-guard policy. Rust also exposes the C++-compatible antecedent/consequent history-guard selection helpers. These are structural/profile checks only; they do not match sequence attempts, build induction obligations, or produce proof results, and no CLI/proof route was changed.

Evidence: model crate and dependent app pass offline `cargo check`, strict Clippy with warnings denied, and formatting on Windows. No tests or direct C++ comparison were run. Full SVA temporal semantics remain open.

## Wave 20 — Sequence-monitor eligibility helpers (2026-12-07)

Ported the C++ sequence monitor's fixed-horizon recognizer and compact three-term cover-window recognizer into `rust/model`. The cover window matches only a single-path cover with scalar opening/closing terms and a `1'b1` bounded-gap term whose maximum endpoint is at most 1,024 samples. These helpers identify which future monitor lowering strategy may apply; they do not generate monitor equations, proof obligations, or cover results.

Evidence: model and dependent app pass offline `cargo check`, strict Clippy with warnings denied, formatting, and scoped whitespace checks on Windows. No tests or C++ differential have been run; no CLI/proof route was changed.

## Wave 21 — Native product preprocessing route (2026-12-07)

Connected the existing Rust project preprocessor to the `--preprocess-project` product command for the source subset that the Rust parser accepts. The Rust source manager now retains macro expansion metadata while parsing each project unit and emits the same response fields as the C++ command: source-set digest, token kind/text/spacing/location, and expansion invocation/definition records. Inputs with unsupported constructs, library-directory expansion, invalid UTF-8 token payloads, or otherwise incomplete Rust handling decline the native route and continue to the C++ reference.

Evidence: source-manager, frontend and app compile; strict Clippy and formatting pass. The PDR project fixture and a generated included-header macro fixture return JSON payloads identical to the C++ command after newline normalization, with zero Rust fallback. The latter confirms one macro expansion, source-set hash parity, and matching expanded-token spacing. This is targeted CLI differential evidence, not the full preprocessing corpus or general frontend parity. This is one native CLI route, not general preprocessing or product cutover.

## Wave 22 — Native text and legacy inventory CLI routes (2026-12-07)

Connected native Rust output for `--parse-project MANIFEST`, `--elaborate-project MANIFEST`, and legacy `properties MANIFEST`. Parse text is available only when every source unit is handled by the released Rust parser and the report can represent the project without generate blocks or declared temporal sequences. Elaboration text additionally requires a complete accepted Rust lowering, exactly one module with no instances, and scalar, un-ranged ANSI ports without defaults or parameter overrides. A probe confirmed that instance reports contain hierarchy/connection lines; the Rust route was tightened to decline such cases rather than emit an incomplete report. The legacy `properties` route reuses the narrow inventory implementation and emits the older C++ JSON field shape without `status` or `exit_code`; the `--json` form retains its newer explicit fields. Unsupported inputs return to the frozen C++ implementation.

Evidence: offline app binary build and strict Clippy with warnings denied pass; `cargo fmt` and scoped whitespace checks pass. Manual differential checks matched C++ output and exit codes exactly with no fallback for a generated two-source/two-module parse fixture, a one-bit scalar continuous-assignment elaboration fixture, and both direct-property and PDR property inventories. The hierarchy probe now falls back to C++, whose complete instance/connection report matched exactly; the Rust fallback journal confirmed delegation. The accepted elaboration case confirms only the scalar single-module report subset; no broad parse/elaboration parity or full RTL semantics are claimed. Cargo test suites were not run for this increment.

## Wave 23 — Package the standalone proof checker from Rust (2026-12-07)

Changed the Windows checker build script and Unix CMake package path to build `q3aformal-proofcheck` from `rust/app` with the committed lockfile and offline Cargo mode. The C++ `proof_cli.cpp` executable is no longer installed by these paths; the C++ DRAT library remains linked into the C++-backed sourcecheck engine. Windows source builds therefore require Rust/Cargo in addition to the existing C++ toolchain. Linux/macOS build docs now state the Rust requirement and cached offline dependencies; Python remains optional for Python-authored CTest registration.

Evidence: an optimized Rust proofcheck release build passed with `--locked --offline`. Its `--version` output and exit code matched the frozen C++ checker. Both implementations created artifacts for the same UNSAT CNF, and each checker accepted the other's artifact with matching model and query hashes. The Windows checker build script completed successfully when directed to a temporary output path; the static-CRT Rust executable reported the Rust checker identity/schema and imported only `KERNEL32.dll`, `bcryptprimitives.dll`, `ntdll.dll`, and `api-ms-win-core-synch-l1-2-0.dll`. It had no UCRT/VCRUNTIME import. The tested Rust release executable was 399,360 bytes versus 3,271,448 bytes for the frozen C++ checker (87.8% smaller for this executable only). No CMake generation or package build was run on Linux/macOS in this Windows session, and the main sourcecheck/execution engine remains C++.
