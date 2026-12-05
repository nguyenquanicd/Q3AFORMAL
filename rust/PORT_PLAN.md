# Q3AFORMAL Rust Migration Plan

**Status:** Approved for incremental execution
**Branch:** `codex/rust-port-q3aformal`  
**Reference baseline:** commit `623b4769b870d5d82ab74eb618432b6236d8d107`

## Objective

Replace the shipped Q3AFORMAL application with a Rust implementation while preserving the existing RTL/SVA profile, formal-result meaning, command-line behavior, evidence handling, supported operating systems, and Windows debugger behavior. Keep the current C++ implementation as a reference oracle until the Rust replacement passes the full acceptance gates. Do not combine migration with new RTL/SVA features or unrelated bug fixes.

The port is a correctness project first. Rust's ownership model can reduce memory-safety risks; it does not itself prove formal soundness or improve solver speed. Any optimization must retain a measured before/after result and independent proof validation.

## Assessment at the current checkpoint (2026-12-05)

- **Maturity:** this is an early, incremental port, not a Rust replacement. Product no-argument usage, `--help`, `--lex FILE`, restricted `--parse-project MANIFEST --json`, and a narrow scalar `properties MANIFEST --json` subset are native. Seven of eight saved product CLI cases run natively; only `elaborate-pdr-pipeline` remains a C++ fallback. The saved `$past` inventory and separate direct-property, project-local filelist, local-library, and external-root/library fixtures match the C++ executable exactly. The 18/18 aggregate replay includes ten Rust-only SAT diagnostic cases and is not a product-feature percentage; one case still falls back.
- **Functional completeness:** the Rust product path cannot yet parse and elaborate a complete project into its formal model, and it produces no RTL/SVA proof result. Frontend syntax slices, T-IR types, four-state values, SAT and DRAT libraries are useful foundations, but are not end-to-end proof features.
- **Scope:** the repository inventory records 107 C/C++ implementation/header files and 49,262 nonblank lines, plus build, test, packaging, and platform code. Source-line ratios are not a useful completion metric because the Rust work is not yet replacing equivalent product paths. Track completed user-visible commands and semantic obligations instead.
- **Risk order:** (1) SystemVerilog preprocessing, parsing, type/parameter resolution and elaboration; (2) exact transition and SVA semantics, including resets, X/Z and history; (3) bit-blasting and incremental solving; (4) independent proof checking and witness replay; (5) bundle/cache/resource compatibility; (6) GUI, installers and supported-platform delivery. A defect in the first four can make a formal result unsound or incomplete.
- **Recommended port method:** keep the clean C++ baseline as an executable oracle, port one cohesive subsystem at a time, compare accepted/rejected designs and canonical intermediate models, then compare result status, trace and proof artifacts. Keep the DRAT checker algorithmically separate from the prover. Optimize only measured bottlenecks using flat/arena-backed representations, shared immutable source spans, bounded reusable buffers, and streaming for large CNF/proof/trace data; Rust alone does not guarantee lower runtime or RAM.
- **Next product milestone:** connect the exact manifest, filelist, RTL and header snapshots to Rust bundle capture and verification, preserving C++ archive paths and integrity checks. Then extend source-manager parity for remaining profiles/diagnostics and input locking, widen parser coverage, and implement semantic elaboration/T-IR. Broaden property inventory to additional sequence/history forms only after generated-state naming and signal indexing match C++ exactly. Do not count standalone diagnostic commands as migrated product functionality.
- **Cutover condition:** remove the C++ fallback only after every shipped command has a Rust implementation, the established RTL/SVA regression corpus and proof/bundle fixtures pass, every counterexample is replay-validated, every proof is independently checked, resource ceilings and cancellation match, and Windows/Linux/macOS delivery is qualified. No completion percentage or speedup is claimed at this checkpoint.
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
| 6 | Independent DRAT checker, replay, bundles, VCD/trace store, cache, source manager, resource accounting, and batch workers | Old evidence remains readable; proofs are independently checked; cancellation and memory ceilings preserve semantics |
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
