# Q3AFORMAL optimization roadmap and CAN FD qualification

**Scope update (2026-12-10).** The 95-second CAN FD milestone has been removed from the acceptance and release criteria. The timed runs below are historical measurements.

The user approved implementation of milestones 0–4 on 2026-12-03 and selected the Controller Area Network Flexible Data-rate (CAN FD) design as the acceptance fixture. This is tool qualification. The design's Register-Transfer Level (RTL) remains read-only. A release candidate requires reproducible results for the approved matrix and no unresolved correctness regression within its qualified scope.

| Milestone | Implementation | Qualification evidence |
| --- | --- | --- |
| 0 | Freeze the RTL, Hardware Design Specification (HDS), parameters, tool build, clock/reset profile, assumptions and test plan. | Input digests and run records for bit timing and fault confinement, including pass, cover and a deliberate failure. |
| 1 | Share dependency closure and add property-directed Cone of Influence (COI) without changing source-model witness evidence. | Full-model versus reduced-model verdict parity, preserved initial constraints and environment, and independently replayed witnesses. |
| 2 | Retain safe solver state across Bounded Model Checking (BMC) depths and extend active finite SystemVerilog Assertions (SVA) attempts where measured. | Scoped temporary goals, changing verdicts across depths, source replay, and matched performance counters. Keep the Q3A-05 resource case separate. |
| 3 | Qualify multi-clock event semantics, asynchronous reset, simultaneous edges, and sampled SVA. | CAN clock-domain crossing at block level, then Advanced Peripheral Bus (APB) configuration reaching the CAN clock domain. |
| 4 | Add checked engine selection and property-directed memory modeling. | Compare reduced and finite memory on receive/transmit transactions. Check bus-off claims with bounded witnesses and a revalidated proof when available. |

## Baseline specification and cases

- Bit timing block `m_canfd_btl`: the HDS block contract states that `o_timing_cfg_valid` stores the most recent `i_cfg_check` result. Check stability while no check occurs within an uninterrupted reset epoch. Cover a configuration check and use a deliberately restrictive external property as a counterexample control.
- Error management block `m_canfd_eml`: `REQ-ERR-002` and `SVA-007` specify consistency of the warning, error-passive and bus-off states with counter thresholds. Check the thresholds and use external properties for reachability and a counterexample control. A bounded run with unrestricted initial state tests encoding and witness replay. A protocol reachability claim requires an explicit startup and stimulus contract.
- Clock-domain crossing block `m_canfd_cdc`: preserve CAN/BUS process clocks and reset signals in the elaborated fixture. Record unsupported inputs separately from RTL behavior.

The initial qualification calibrates Q3AFORMAL against frozen fixtures. Full-design compliance with the protocol standard requires a separate acceptance plan. Baseline inputs and logs are locally recorded under `q3aformal/build/can-optimization-baseline/`. Pin the HDS by digest because the selected working copy has local specification changes.

For each milestone measure time in elaboration, encoding, solving and replay, and record encoded variables, clauses and peak memory. Compare median values on a fixed workload. Initially target a 20% encoding-and-solving reduction or a 15% peak-memory reduction. Report added and removed executable source lines by component. Target a 10% reduction in the refactored duplicate logic, with feature additions reported separately.


## First candidate evidence

Build `28e6021e68a5b4e1e8ec2ca830e123f1467ac3e68f8b3d999b8c1fdcce72ffc1` adds opt-in `--model cone` for the event-mask bounded command and product `bmc-sweep`. Both use the existing property-directed reachability dependency closure. The bounded projection retains all initial conditions and environment assumptions. The event path also retains the monitors for obligations pending at the search boundary. Possible witnesses go through the full source-model encoding and replay.

| Fixture and check at six transitions | Full and cone result | Retained bits / full bits |
| --- | --- | ---: |
| `m_canfd_btl`, accepted synchronization requires a dominant input | `BOUNDED_COMPLETE` | 288 / 381 |
| `m_canfd_btl`, edge cover and deliberate rejection of edges | `COVERED` and `FAIL`, both replayed | 288 / 381 |
| `m_canfd_eml`, error-state thresholds | `BOUNDED_COMPLETE` | 101 / 135 |
| `m_canfd_eml`, bus-off threshold cover and deliberate rejection of bus-off | `COVERED` and `FAIL`, both replayed | 60 / 135 |
| `m_canfd_cdc`, quiet source and no spurious destination timeout | `BOUNDED_COMPLETE` | 35,034 / 44,663 |
| `m_canfd_cdc`, dedicated timeout event reaches BUS | `COVERED` at global step 4 and replayed | 35,034 / 44,663 |

The bit-timing edge check isolates the dominant part of the edge-filter contract from the separate configuration-validity hold property. The CDC fixture uses the library's existing `VLSIT_SYNTHESIS` define and simultaneous CAN/BUS startup reset steps. Without that define the simulation branch exposes a `real` declaration outside the selected event-mask front-end profile.

Three product startup-reset sweeps matched in both modes. The assertion and cover bundles verified against the full source-derived model in both modes. The pre-existing startup-reset PDR certificate also revalidated. The ratios above measure model bits, with runtime and memory qualification still pending. The planned APB-to-CAN top-level case, persistent SAT state, and memory plus engine selection remain open.

Run records and replay evidence are under `q3aformal/build/can-coi-candidate/evidence/`. The original compiler diagnostic for `disable iff` in an external property is retained with the baseline. This records a front-end limitation, with a separate candidate required to establish a fix.


The first CDC measurement exposed the cost of rooting every initialized state in the reduced model. At six transitions, process peak resident memory was 114.4 MiB for the full quiet-source check and 135.2 MiB for its first reduced counterpart. The first COI candidate therefore established parity but did not meet the memory target on that workload. The refinement keeps the initial values of retained inputs and states, and always roots combinational startup predicates. It permits an independent initialized state to be dropped when dependency closure proves that it cannot affect the query.

The opt-in event-mask candidate also accepted the external `disable iff` BTL hold property that the baseline parser rejected. Full and reduced runs matched at `BOUNDED_INCOMPLETE` because a temporal obligation can remain open at the last sample. The separate four-state evaluator still rejects standalone properties. The complete `m_canfd_top` inventory reached the literal `1'bx` in the default branch of an acceptance-filter `casez` at `rtl/m_canfd_flt.sv:49` and stopped in the two-state event-mask parser. This is a tool-profile blocker for top-level qualification, with no change to the RTL.


## Next candidate checks

The second candidate added a scope-safe optimization to incremental SAT. It can seed the temporary property query with learned consequences of the permanent formula. It discards all consequences learned while the temporary goal is installed. Portable proof logging still uses the original formula. The SAT oracle passed 5,400 queries in each of the compact and ordinary representations. It also checked 1,233 proof logs per representation and exercised a temporary-goal conflict that must be absent from the next permanent solve. Logs are in `q3aformal/build/can-coi-lean-candidate/sat-reuse-test.stdout`. Persistent watch lists and decision phases still require implementation and measurement.

The first paired test used three alternating full and reduced runs per fixture. Without projecting the generated startup equalities, median whole-process wall time was 0.199 to 0.155 seconds for bit timing, 0.113 to 0.116 seconds for fault confinement, and 1.818 to 2.665 seconds for the CDC quiet-source check. Peak memory for the CDC check was 114.36 to 135.79 MiB. Whole-process timing includes source loading and is narrower evidence than separately profiled encoding and solving. That candidate remains opt-in. The revised cone roots a generated startup equality when its constrained original state enters the dependency closure, or keeps the equality unconditionally when it cannot be separated. For an omitted source state with a unique generated startup equality and no direct initial value, the equality assigns the omitted state from the reset-image expression without constraining the retained cone.

Remaining release gates include full APB-to-CAN top-level qualification, safe support for the acceptance filter's unreachable unknown-valued default in the two-state mode or a sound alternative profile, persistent solver state, and memory-abstraction and engine-selection qualification.


### Startup-image projection

The refined build `can-optimization-candidate` revalidated all nine CAN full/reduced comparisons, including the external temporal boundary case and both clock domains. The CDC property retains 69 of 44,663 model bits. In three paired quiet-source runs, the median wall time changed from 2.555 to 1.373 seconds and median peak resident memory changed from 114.57 to 61.18 MiB. The same candidate passed the two startup-image correlation controls. With a shared reset input and an explicit initial value on an otherwise unrelated state, the assertion remains a bounded pass in both modes. Removing the explicit initial condition from that synthetic fixture yields a replayed counterexample in both modes. This distinguishes a real reduction from dropping a reset-time constraint.

Bit-timing wall time in the paired run changed from 0.290 to 0.232 seconds and peak memory from 19.43 to 20.79 MiB. Error-management wall time changed from 0.178 to 0.167 seconds and peak memory from 14.03 to 14.21 MiB. COI remains opt-in. No general speedup or memory reduction is inferred from the CDC result.


### Verified Windows candidate

Build `3682c83f25f5b68ec5001893fd544d7bd6e0bf6ba878dc49e752cc499799040e` was qualified with the Windows system directories as the only entries in `PATH`. The executable SHA-256 is `7188b688f2e66c0c54f3355404bab33fb2b4a8e70ecb5189879267524b8daf87`. Seventeen paired full-versus-projected checks matched and all twenty replay invocations passed. The existing startup-reset property-directed reachability certificate passed verification with the same build.

| Fixture | Full median wall time | Reduced median wall time | Full median peak memory | Reduced median peak memory |
| --- | ---: | ---: | ---: | ---: |
| Bit timing | 0.173 s | 0.123 s | 19.42 MiB | 20.78 MiB |
| Error management | 0.107 s | 0.097 s | 14.05 MiB | 14.23 MiB |
| Clock-domain crossing | 1.519 s | 0.665 s | 114.58 MiB | 61.27 MiB |

The CDC whole-process time decreased by about 56% and peak resident memory by about 47% on this paired six-transition workload. It is acceptance evidence for this workload. Separate encode/solve timing, a net source-line reduction for the refactor, persistent solver watches, full top-level checking, and property-directed memory and engine selection remain open. Evidence is in `q3aformal/build/can-roadmap-m1-verified/evidence/`.


### Remaining qualification

- Q3A-05 reran the pinned timer `a_pwm` query at nine transitions with `--model cone`, a 120-second timeout and a 1,024 MiB limit. The verified candidate returned `TIMEOUT` at bounded search and produced no witness. Peak resident memory was 218,509,312 bytes. This issue remains open. The raw result is in `q3a05-cone.json` under the candidate evidence directory.
- For the top-level parser blocker, the local case-default oracles capture two controls. The exhaustive control has four concrete patterns for a two-bit selector and an unknown-valued default. The other control leaves one encoding uncovered. A two-state front end may remove the exhaustive default after proving the selector domain is covered. The reachable unknown-valued default still requires a diagnostic or explicit four-state semantics.
- M2 still needs persistent watch-state and phase reuse and independent timing of encoding and solving. M3 still needs APB-to-CAN top-level acceptance. M4 still needs the memory comparison and engine-selection acceptance matrix. The roadmap remains open.


### Front-end progress for the complete CAN top

The event-mask front end now defers an unknown-valued `casez` default until lowering. Lowering discards it only when the statically known fully specified labels cover every selector encoding. A reachable default still raises an unsupported diagnostic. The decimal-label oracle passed, duplicates left the default reachable, and the four-state evaluator retained the unknown result. Parentheses-free declarations now work for zero-argument automatic functions in the two development profiles. A non-ANSI input declaration still receives a targeted diagnostic.

Generate-case elaboration selects a named or unnamed arm using constant comparison at the common width and signedness. A four-lane fixture exercised multiple labels per arm, a default, mixed signedness, and an unselected instance with an unavailable definition. The event assertion completed within its bound and the cover replayed. This check exercises elaboration and verification. It does not change the design's generate sources.

The frozen `m_canfd_top` returned `ELABORATED` with the referenced technology-cell models. The initial fixture listed unrelated cells from the common library and encountered a multi-reset primitive that the design does not instantiate. A separate manifest lists the technology-cell files referenced by the source hierarchy. With that manifest, event lowering reached the asynchronous resets produced by `m_canfd_rst`. Top-level APB-to-CAN verification remains open. The tool must model the downstream reset event with the correct ordering when the synchronizer state changes.

The existing event-mask PDR engine proved the error-management threshold assertion `p_eml_fault_confinement` and revalidated all three certificate obligations. This qualifies the block-level invariant. The top-level prohibition against transmitting during bus-off remains a separate property.


### Event-phase evidence

Bounded event results now include `phase_us` for source-model construction, optional property projection, encoding, search and witness replay, as applicable. This retains the existing status and resource-stop fields. Three paired full/reduced runs on the same build produced the following medians for the sum of encoding and search time. Projection time is reported separately.

| CAN fixture | Full encode and search | Reduced encode and search | Reduced projection |
| --- | ---: | ---: | ---: |
| Bit timing | 111.771 ms | 64.529 ms | 7.035 ms |
| Error management | 66.511 ms | 76.892 ms | 4.375 ms |
| Clock-domain crossing | 873.498 ms | 1.285 ms | 17.251 ms |

The CDC case retained the same bounded verdict. The simple error-management assertion showed a regression with reduction enabled, so the reduction option remains explicit. The direct output reset-alias oracle produced a replayed cover. A computed reset remained unsupported because its assertion can be caused by a state update after another event in the same global step. The oracle separates acceptance of a wiring alias from event scheduling semantics.

Phase evidence is under `q3aformal/build/can-event-phase-candidate/evidence-verified/`. Whole-core input snapshots and reports use copies with verified hashes. The CAN design sources were not edited.


### Constant case labels and nested reset port mapping

The event-mask profile accepts a known constant expression in a `casez` label when its elaborated width matches the selector. The named and sized-cast label oracle matched the expected selector value, produced a cover, and replayed it. The dynamic-label and wrong-width controls returned `UNSUPPORTED`. Symbolic labels that would require evaluating unknown data are still excluded from this path. Exact label evaluation does not bypass the earlier exhaustiveness check.

The current qualification uses the frozen CAN RTL snapshot and its manifest hashes. The live CAN worktree now also has changes to `rtl/m_canfd_bsp.sv` and `rtl/m_canfd_stuf.sv`. Those changes belong to the live worktree and are outside these candidate results.

The next reset-scheduling acceptance must distinguish an input alias from a state-produced reset. A state-produced assertion may happen after a clock update in the same global step. It must act on downstream state without allowing an unrelated same-step clock or a synchronized reset release to sample prematurely. A minimal asynchronous assertion and synchronized release fixture is recorded in `q3aformal/build/can-optimization-baseline/derived-reset-oracle/`.


### Nested output alias checkpoint

Build `a2a3a621aee143b102bc8241f87361b715cb9d4e0774f1b569caeba610d8e6f1` maps a reset used inside a submodule through its bound output port. In the nested alias oracle, the input and output reset equality returned `BOUNDED_COMPLETE` and a cover traversing the alias replayed. Startup assertion and cover bundles still replayed at transition 8. The latest paired CDC run measured 874.168 ms versus 1.265 ms for encoding plus search, with 16.887 ms for projection. Median peak resident memory was 114.75 MiB versus 61.38 MiB. The bit-timing and error-management cases also retained their full-model verdicts.

The complete frozen CAN top still returns `ELABORATED`. The latest full-source property inventory exceeded the external 120-second deadline after the nested mapping diagnostic was removed. It returned no tool verdict or witness. The deadline is recorded as `EXTERNAL_TIMEOUT` so it cannot be confused with a Q3AFORMAL result. This changes the next investigation from the direct port mapping to bounded instrumentation of whole-model lowering and the semantics of state-produced resets before APB-to-CAN certification.

The local records are in `q3aformal/build/can-nested-reset-alias-verified/`. Timing runs used the bounded event command on the fixed CAN leaf and CDC fixtures. The complete roadmap remains open.


### Incremental SAT decision phases

Incremental feasibility and temporary-goal solves can reuse the most recent satisfying assignment as a decision-polarity hint. The cache is capped at 1 MiB, cleared when clause storage is released, and excluded from standalone proof logging. A hint never becomes a constraint. The ordinary and compact solver oracles checked a changed goal, an overriding permanent clause, a new variable, an unsatisfiable goal, and storage reset. Each representation also passed 5,400 differential queries, 5,400 incremental queries and 1,233 independently checked DRAT proofs. Evidence is in q3aformal/build/can-coi-lean-candidate/sat-phase-reuse-test.stdout. The integrated Windows build 2a88feac0656d19691b73a68209eb52a760a68a83b4d0365286e216a2b71544a ran 68 product CLI invocations with a system-only PATH. Incremental verdicts matched independent fresh bounded queries at each tested depth, including both startup-reset hits at transition 8. Six bundles passed source-model verification. Evidence is in q3aformal/build/can-phase-integrated/evidence/. Performance measurements and persistent watch lists remain open.

### CAN top lowering and procedural state updates

The instrumented build with the original merge behavior reached the regular processes of m_canfd_bsp and failed to return before the 120-second external deadline. In the event-mask synthesis profile, an if or case whose alternatives compute the same next-state expression now reuses that expression. This avoids repeatedly copying the accumulated assignment through branches that update other registers.

The timed instrumented candidate returned in 3.813 seconds on the same frozen manifest. It advanced through the finite-state machine and reached a different unsupported construct, the variable-base indexed packed write at m_canfd_bsp.sv:1435. This timing ends at a diagnostic. It does not measure full model construction. Trace and input hashes are in the top-profile records under q3aformal/build/can-phase-integrated/ and q3aformal/build/can-procedural-growth/.

The non-instrumented candidate 8c47f2e71d4ef0ea05911757a9672f67da1c845f3de87ea968f703918313d180 retained the bounded verdicts of the four-branch synthetic reference and completed the 33-branch version with the same verdicts. Both cover and deliberately failing witnesses replayed. The CAN block and startup parity suite completed 55 invocations, preserving the full/cone verdicts and replay outcomes. Evidence is in q3aformal/build/can-procedural-growth/. These runs did not edit the CAN design.

### Indexed packed writes

The synthesis event path now reuses the existing indexed-range write lowering for plain vectors. Build 36fe2acfb738dbe57bf515426f1d192cf66eacaafab3248bb059b6dfe6237aba passed six bounded checks with no counterexamples. These exercise descending and ascending declarations, both indexed forms, signed bases, clipping, out-of-range hold, and precedence of a subsequent write. A cover traversing the clipped write replayed. The same build completed the 55-invocation parity suite and proved and revalidated all three certificate obligations for the error-management threshold property.

On the frozen CAN top, the new candidate recognizes the indexed write at m_canfd_bsp.sv:1435. The existing per-lane expansion then reaches its expression-size guard on the payload update. The instrumented run returned this diagnostic in 2.640 seconds. Full top-level acceptance still requires a compact representation of the write, followed by the remaining clock and reset checks. Evidence is in q3aformal/build/can-indexed-write/.

### Compact mask for indexed packed writes

Build 3bf11fc8b10ba2dcd798add84fec7f2a478fb8489164ab317739bbbcbc5e756c uses a shifted mask and payload for two-state nonblocking writes to plain vectors. The shift places the least significant source bit at the position defined by the declared direction and the indexed-select operator. Zero-fill shifts clip at both ends. Signed coordinates are widened before applying the declaration offset. The write preserves the prior value outside the resulting mask.

The coordinate oracle matched a bit-by-bit implementation in 2,030,960 cases. The executable passed eight bounded assertion checks for signed and unsigned bases, both declaration directions, clipping, data wider than storage, hold behavior, and later-write precedence. It also replayed a cover. A separate 512-bit write-only model matched an independently expanded 64-byte reference over one transition, replayed both upper-lane and out-of-range covers, and used 16,855,040 bytes of peak resident memory during the assertion check. In a combined dynamic-read and dynamic-write model with a two-transition bound, source construction completed and bounded encoding reached the 512 MiB private memory budget. This combined case remains open.

The frozen CAN top advances past the indexed payload write to the synthesis-profile restriction on division at m_canfd_bsp.sv:678. In this RTL the dividend is unsigned and the divisor is the constant 8. The next front-end change can replace those quotient and remainder operations with a right shift and a mask after resolving SystemVerilog expression widths and signedness. The 18.625-second diagnostic run ends at that restriction. It supplies no APB-to-CAN verdict. Evidence is under q3aformal/build/can-masked-write/.

The configured host reserve interrupted two broad regression runs on different clock-domain-crossing stages. On isolated retries, the full and reduced quiet-source checks matched the prior build, the timeout cover was found in both modes and both witnesses replayed. The targeted startup-reset checks retained the failure, cover and bounded-pass verdicts. The reserve-triggered outcomes are retained alongside the successful retries. No full-matrix completion is inferred from these targeted runs.

### Constant power-of-two division and checked payload reads

Event-mask synthesis now lowers unsigned quotient and remainder with a known nonzero power-of-two divisor to a logical right shift and a bit mask. Existing constant folding still handles signed constants. Unsupported signed runtime operands, zero, variable divisors and non-power-of-two divisors produced diagnostics in the negative controls.

Build 12048481a50c3101cdcd866f223e2e49b118d721e74d3b65cee4031b31f8ae31 passed the seven bounded assertions and replayed the quotient cover. The checks include the CAN bit-order expression, divisor one, mixed operand signedness, an 80-bit expression and signed constant folding. The frozen CAN top advanced through m_canfd_bsp to the generated continuous array-element driver at m_canfd_rxh.sv:297.

The 512-bit combined read/write model now completes its independent reference check over two transitions when the local manifest selects option event_cnf compact-v7. The run peaked at 52,879,360 resident bytes, and both covers replayed. This uses the checked packed-read representation selected before source lowering. The legacy encoding still has the earlier 512 MiB budget result. Evidence is in q3aformal/build/can-pow2-division/.

### Generate-time continuous array drivers

Build ec7386d22360b9a0fc6f428bf01f0de3955e93c20a24e7cea01bcfebe1669aee lowers a constant-index continuous assignment to an unpacked memory word through the existing packed-slice driver checks. The bounded tests covered both declared array directions and negative indices. A cover that samples a generated word replayed. Duplicate word drivers, a runtime destination index, an out-of-range destination and a conflicting sequential driver produced diagnostics. The seven bounded arithmetic checks and the quotient cover also passed on this build. Both startup-reset bundles independently verified the source model and replayed at transition 8.

The frozen CAN top passed the receive-handler generated array drivers and reached a module-scope signal read inside f_first_uncached_request in m_canfd_txh.sv:388. The product executable reported that i_cfd_txb_req_req was unresolved in 8.375 seconds. The RTL declares this input and connects it at the top level. A separate four-bit reproduction with a zero-argument function reading an enclosing module port produces the same diagnostic. This is a front-end scope issue. Whole-top verification remains open. Evidence is in q3aformal/build/can-array-net-driver/.

### Lexical scope for module function reads

Build 229318cf8c64fde83e3e5f04162ce1f4dd876604c231c3d95f94fcaf7d08db06 allows read-only module references in regular module functions in the event-mask synthesis profile. The internal capture binding keeps a nested function tied to its declaration scope. The caller substitutes the current procedural value when an earlier blocking assignment changed that module variable. Function formals, local variables and loop variables can shadow captured module names. A function side effect and an implicit wildcard process with a surviving module function read receive diagnostics.

Six bounded checks covered module inputs, nested lexical shadowing, blocking assignment order and generated or plain continuous callers. A priority-scan cover replayed. Both startup-reset bundles independently verified the source model and replayed at transition 8. Evidence is in q3aformal/build/can-function-scope-verified/.

The instrumented full-source run reached m_canfd_txh.sv:593 and then exceeded the 120-second external deadline. This is the transmit request scan process that calls the priority and occupancy functions. The verified build inventories a four-entry priority scan and exceeds a separate 12-second external deadline for the 32-entry reproduction. These runs identify expression growth during repeated procedural accumulator updates. They provide no whole-CAN proof or counterexample. The trace and the small reproducer are retained in q3aformal/build/can-function-scope/top-profile/ and q3aformal/build/can-function-scope-verified/priority-scan/.

### Compact transmit request and FIFO statistics expressions

The two-state synthesis path factors guarded additions and subtractions and appends new priority candidates after existing candidates known to set the priority flag. It also merges nested updates with the same hold arm. This keeps the old accumulator in one branch and preserves the original request order and bit widths.

The 32-entry priority and count fixture previously exceeded a 12-second external inventory deadline. The first optimized build took 0.109 seconds. The final build 1fe8fc75e833e3e033ac20c8b1dfa9cc791fbd7d2f3cefbab8f39aeae18f7f67 inventoried it in 0.484 seconds and matched the independent priority and count models within two transitions. Its upper-index cover replayed. The 32-entry FIFO statistics fixture previously exceeded the same deadline and now inventoried in 0.265 seconds. Its count, pending-request flag and next pointer matched the independent model. A pointer-wrap cover also replayed. Evidence is in q3aformal/build/can-procedural-priority/ and q3aformal/build/can-procedural-nested-update/.

The earlier function trace ended in f_fifo_request_stats at the external 120-second deadline after both first-request scans had completed. The latest product executable advances to the expression budget inside f_fifo_head at m_canfd_txh.sv:483. The frozen manifest returned that diagnostic in 12.937 seconds. A separate copy selecting compact-v7 returned the same diagnostic in 6.688 seconds. The whole-CAN proof remains open. The traces and both manifests are retained in the candidate build directories. No CAN RTL was edited.

### Shared function values and aligned packed writes

Build 418da705ca5cbb50c6575ede011698c06af7a8bdd4ec897ccf9071a8267e56ee retains large runtime function values in a call-local table and emits only referenced definitions as combinational equations. It keeps static expressions available for constant evaluation. The packed merge aligns slice boundaries before combining alternatives. A fixed array element update accounts for its new value without charging the unchanged words again. Expression and iteration limits retain their configured numeric ceilings.

The checked 32-entry FIFO-head fixture uses the actual frozen functions and ten independently calculated input/output vectors. Earlier builds stopped first at the index computation, then at the array word write, then in tree reduction. The final executable inventoried the fixture in 3.563 seconds, checked all selected input vectors within one transition and replayed the stale-pointer wrap cover. Separate tests also matched the overlap and function-call snapshot reference models and replayed the overlap cover. Startup-reset bundles produced before these changes revalidated against their source at transition 8.

The sequential event path now applies the same alignment to conditional nonblocking writes to packed slices. The independent 32-bit fixture checks a whole-register load, per-bit conditional clears, a subsequent byte write and an overlapping final clear. The prior build hit the procedural size limit. The current build inventoried the fixture in 0.140 seconds, matched the vector reference over three transitions and replayed the last-write-priority cover.

The whole CAN design remains open. The legacy manifest stops in the FIFO tree at m_canfd_txh.sv:490. The checked manifest proceeds past that function and stops at the m_canfd_txh.sv:1009 sequential transmit cleanup loop in both of the latest candidates. The passing isolated sequential fixture does not resolve the integration case with earlier writes and multiple state targets. Evidence is in q3aformal/build/can-function-array-accounting/ and q3aformal/build/can-sequential-slice-merge/. The checked run used a separate manifest without rewriting the design.

### CAN transmit cleanup, candidate selection and generated memory writes

An instrumented run with packed-slice accounting disabled identifies reg_ttb_miss_set as the state reaching the cumulative loop limit at m_canfd_txh.sv:1009. The cleanup loop does not write that register. The event synthesis compiler now reuses accounting for unchanged packed subtrees while still checking the physical tree size, depth and existing cache limits. The 32-lane cleanup check found no counterexamples within one transition, and the same-cycle write-priority cover replayed. The earlier single assertion comparing the full cleanup state reached the 35-second search limit and remains recorded.

Nested call arguments in the event synthesis path can reuse a large caller value after the caller's current procedural bindings are substituted. The extracted 32-way transmit candidate selector matched eight independent ranking vectors and replayed a highest-index cover. The old executable stopped in the comparison tree at its expansion limit.

Build 7e468df7d6c59957ced1edbb0d73fd57ba7a96f0b7244e532db0815400e46a77 accepts same-width runtime casez labels in the two-state synthesis profile, applies common comparison signedness, and retains wildcard matching and branch priority. The timestamp-mode, wildcard-overlap and mixed-signedness regressions matched their reference expressions. The overlap cover replayed. Wrong-width dynamic labels and a reachable unknown default were rejected.

The same build reserves the addressed word for a generated nonblocking write to a fixed unpacked-memory index. The four-word fixture matched the independent model for every lane in both declaration directions, checked the sampled read for each lane, and replayed a parallel-write cover. It rejected both a repeated fixed destination and a potentially overlapping dynamic destination. A single whole-array assertion reached its search time limit. Startup-reset bundles built before these changes revalidated at transition 8.

On the frozen CAN top with the checked packed-read manifest, the run passed the transmit, timestamp and DMA cases and reached the derived clock at m_vlsit_csr_canfd.sv:1183 in 18.687 seconds. The actual CSR clock at line 2172 is a parameter-selected mux. The derived-clock validator has yet to resolve its selected source before clock and reset alias checks. No whole-CAN verdict was produced. Records are in q3aformal/build/can-sequential-budget-diagnosis/, q3aformal/build/can-sequential-slice-accounting/, q3aformal/build/can-function-argument-sharing/ and q3aformal/build/can-generated-memory-writes/. The frozen CAN RTL was unchanged.


### Parameter-selected clocks and registered asynchronous resets

The Windows development build f5e73a25590b97fcbbd37ee3d63b7e5ee25d7d0c7c535b930da64d8948209f45 resolved both parameter-selected clock and reset branches in the focused fixture. Each branch matched a directly wired reference over five transitions and produced a replayed capture cover. The runtime clock-mux control and the startup reset on the unselected input were rejected. The frozen CAN top advanced to the locally synchronized reset at m_canfd_top.sv:333.

Build 254796693a28bb74de1e6b74bbc1a0af4cfc2efdbd3af2f000a5843d27b3c5e0 adds event lowering for an asynchronous reset driven by a register or a static bit of a register. Initial clocked updates see the old reset level. A subsequent active reset edge applies the reset image in the same global step. A held generated storage slice retains its value from the initial update. Computed reset logic, cascaded late resets and reset assignments that read potentially changing RTL data still require further scheduling support.

The scalar and packed controls checked separate and shared clocks and both reset polarities. Four bounded assertions completed, nine covers and one deliberate counterexample replayed, and a standalone trace evaluator matched the cover transitions. The directed traces exercised asynchronous assertion without an edge in the destination domain and reset release concurrent with a destination edge. The transition-8 product startup-reset FAIL and COVERED bundles revalidated with source-model checking.

The frozen CAN top returned PROPERTIES in 18.250 seconds on compact-v7 with its default configuration and the selected technology-cell sources. No original design source was changed. The separate APB fixture uses a bound monitor and an explicit two-edge startup reset for both CAN and BUS domains. The property inventory accepted the monitor. Property verdicts are tracked independently from model construction. Local records are under q3aformal/build/can-static-clock-reset-mux/ and q3aformal/build/can-registered-reset-slices/.


### CAN APB workload and startup-image allocation

The APB monitor includes a protection assertion, a cover for the protected access, a deliberate assertion failure and a reachability check from APB writes to the CAN-domain MON field. The first protection and reachability runs hit RESOURCE_LIMIT during source modeling under the 768 MiB configured cap. They supplied no APB verdict. The revised manifest inserts a no-rising-edge step between the two simultaneous rising-edge startup steps to reflect physical clock levels.

The startup-image builder now copies each required original equation directly into the generated image, removing the full working snapshots of original combinational and next-state equations. On a paired registered-reset fixture with explicit multi-step startup, both builds returned the same assertion and cover outcomes and produced byte-identical event schedules and indexed traces. The new build also replayed the earlier transition-8 product bundles with source-model verification.

With a configured cap of 1,280 MiB, the revised CAN protection run still stopped during source modeling on both builds. The baseline peaked at 1,224,540,160 resident bytes and the allocation candidate peaked at 1,014,108,160 resident bytes. Available host memory differed, so the effective private caps were 1,170,257,920 and 769,734,656 bytes respectively. These are stop observations, not an apples-to-apples speed or memory measurement. Source-model construction, especially repeated expansion of the startup image before property projection, is the next resource investigation. Neither run reached bounded encoding or search. Records are under q3aformal/build/can-reset-image-memory/.


### Demand-driven startup image

The event-mask synthesis manifest can select `option startup_image sliced-v1` with an explicit reset schedule. This image substitutes scheduled reset and edge values in startup data paths, keeps the actual clock-edge predicates as frame-zero feasibility constraints, and copies only source equations demanded by the post-reset states or schedule. The option is recorded in the source identity. Existing manifests and witness identities remain on their original encoding.

The paired legacy and sliced checks covered pass, failure, cover, shared reset-data constraints, and a physically impossible pair of consecutive clock edges. Six cases ran in both startup modes with full and cone checking. The verdicts matched at all 24 combinations and all 12 witness checks replayed. The existing transition-8 product FAIL and COVERED bundles also revalidated with source-model verification.

Windows development build 7353670d406aafa916cdad2f7029b5dfbb8c1c6e7de79a96f57cfec73b5f4f33 reached property-cone construction on the APB protection query under a 768 MiB configured cap. It stopped there on the memory budget, after 30.721 seconds of source-model work and 21.112 seconds in cone construction. This establishes progress past source modeling for that run. It supplies no APB verification verdict. Local records are under q3aformal/build/can-sliced-startup/.


Build 240a59e99bcb4ef047c5a10a420efb092f16aac2ada642dffc591cb3eb0cf4cc also releases parsed and elaborated source before constructing the startup image. Cone validation now walks equations and initial constraints in order and compares expression trees without serializing them to temporary strings. In the single fixed-input pair at the 768 MiB cap, the recorded cone stage decreased from 21.112 to 6.204 seconds, and wall time decreased from 52.219 to 42.625 seconds. Both runs stopped at the property-cone memory check. Their peaks were 1,082,261,504 and 1,131,363,352 resident bytes respectively. The time result does not establish a peak-memory improvement. Records are under q3aformal/build/can-sliced-startup-lifetime/.

A separate retry configured for 1,280 MiB was limited to about 600 MiB of private memory by the host reserve and stopped during source modeling. It is a host-limited observation. After the first CAN run released its memory, the 24 small parity checks and all 12 witness replays passed sequentially on build 240a59e99bcb4ef047c5a10a420efb092f16aac2ada642dffc591cb3eb0cf4cc.


### In-place property cone

For the event-mask sliced startup profile, `--model cone` computes the retention mask before moving equations in place. A bounded result can return directly from the reduced model. If the reduced run finds a witness or the run requires full-model fallback, Q3AFORMAL releases the reduced model and rebuilds the original model from the same loaded project. Published witnesses still use the full encoder and source-model replay.

On build 084acf7cfe39bba31487e5a27eb81a0bd51abd2463280d1a5fc4e1e4bb0eae8f, the frozen ten-transition APB protection run reached bounded encoding under the same effective 768 MiB private-memory cap. Its resident peak was 769,830,912 bytes, down from 1,131,363,352 bytes in the preceding build, a reduction of about 32% in this single pair of resource-limited runs. The property-cone stage decreased from 6.204 to 0.936 seconds. The new run stopped after 5.148 seconds of bounded encoding. These measurements quantify resource use before the stop. The APB assertion still awaits a verdict. Records are under q3aformal/build/can-inplace-cone/.


The 42-transition APB-to-CAN MON cover also reached bounded encoding and stopped on the 768 MiB private cap, with a resident peak of 709,644,288 bytes. It produced no witness. The next resource work is the per-frame SAT allocation, including the frame-zero startup image and reuse of storage across depths.

Seven paired controls ran with both startup images and with full and cone checking. Verdicts matched across all 28 invocations. The 16 witness replays matched, including traces with a pending assumption. For each startup image, the full and cone runs produced byte-identical witness schedules and traces. Both existing transition-8 product bundles passed source-model replay. No design RTL was edited.


### Frame-zero SAT startup storage

The reduced event synthesis query with the sliced startup image now encodes private startup signals and equations only at frame zero. A dependency pass retains any startup-named signal reached from runtime equations, property predicates, clocks or history. The frame-zero equalities and clock schedule constraints remain active. Full fallback, witness rebuild and persisted proof obligations keep their original frame encoding.

Windows development build 9d63a442dd37fbb50eebbd15d585ced47f093f078e3e01c6b758bd79cba85811 passed 36 paired query executions and 20 witness replays. The controls include contradictory clock events, shared startup data, a pending assumption, and a bounded assertion and cover with runtime-visible startup-named wires. Full and cone witness files match byte for byte for each startup image. Both transition-8 product bundles passed with source-model replay. Records are under q3aformal/build/can-frame-zero-startup/.


A paired startup-heavy microbenchmark used a 160-bit accumulator, 24 startup events and a 40-transition unreachable cover. All six invocations completed under the same effective 256 MiB cap. Across three runs per build, median bounded encoding time fell from 1,683,388 to 67,440 microseconds and median peak resident memory fell from 127,533,056 to 18,948,096 bytes. These are microbenchmark results for a repeated startup image.

The frozen 42-transition CAN cover passed the initial frame-storage preflight at an effective 768 MiB cap. It advanced from a 120,694,292-byte preflight request in the preceding build to a 262,144-byte allocation request after 5.645 seconds of bounded encoding in this build. Resident peak was 769,933,312 bytes. No CAN witness was produced. The ten-transition assertion's first attempt stopped during source modeling at a lower effective host cap, despite the configured 768 MiB limit.

A retry of the ten-transition assertion started with about 3.68 GiB of OS-visible available memory. It reached bounded encoding under the full 768 MiB cap and stopped there after 5.871 seconds of encoding. Its resident peak was 769,744,896 bytes. Both CAN checks remain open. The next target is memory used by runtime frame bindings and accumulated SAT clauses.


### Working storage for bounded frames

The sliced event cone now allocates only the current frame and its successor as working frames. After their outgoing transitions are encoded, older frames retain property predicates, guards and pending-obligation signals. A lookup for a missing old-frame binding fails explicitly. The reduced query publishes evidence only after full-model reconstruction and replay.

Development build 6bfe77c43208fbfc189ce6eeff0d127a4ac985bae09ed33e5da27372179a640c matched all 36 parity results and 20 witness replays, including pending assumptions. Witness artifacts matched byte for byte within each startup image. Both transition-8 product bundles passed source-model verification.

The paired 80-transition benchmark uses a 320-bit register and a chain of 72 named datapath vectors. All six runs returned the same bounded verdict with 24,005 cone bits and an effective 256 MiB cap. Median peak resident memory decreased from 34,467,840 to 26,128,384 bytes, about 24%. Median encoding time increased from 108,407 to 115,515 microseconds. These results cover working-frame storage on a fixed datapath fixture. Records are under q3aformal/build/can-retired-frame-bindings/.

The frozen 10-transition APB protection assertion and 42-transition APB-to-CAN cover both stopped in bounded encoding at the same 768 MiB private-memory cap. Their resident peaks were 770,387,968 and 770,371,584 bytes. The failing reservation was 262,144 bytes in both runs, the size of a standard compact SAT clause page. The next target is accumulated clause storage and reducing the amount of logic sent to SAT. No CAN RTL was edited and no CAN verdict was produced.


### Compact SAT clause page index

The solver records a page anchor every 128 compact clauses and resolves page boundaries within that block. It still records each clause's 16-bit in-page offset. Literal values, insertion order, DIMACS, and the rules for temporary-clause rollback remain equivalent to the prior storage. Clauses larger than a standard page still occupy dedicated pages.

On Windows development build 6c9ee3f2ef16db191d6fd862ef7495290f74872a35b4ee0543ffddec1eee7227, an independent flat-storage oracle matched the compact DIMACS byte for byte over exact-fit pages, oversized pages, blocks spanning multiple pages, and rollback after an injected allocation failure. The differential and incremental oracles passed 5,400 queries each per representation. The independent checker validated 1,233 DRAT proofs per representation. All 36 event-query parity results and 20 witness replays matched, and both transition-8 startup bundles revalidated against their source model.

The paired six-million-binary-clause benchmark emitted matching DIMACS digests in all six runs. Median peak resident memory fell from 92,098,560 to 66,945,024 bytes, about 27%. Median loading time fell from 356.877 to 335.857 milliseconds. Median DIMACS traversal time increased from 351.268 to 358.123 milliseconds. The benchmark isolates clause storage and traversal. Records are under q3aformal/build/can-clause-page-anchors/.


The ten-transition APB assertion and 42-transition APB-to-CAN cover both reached bounded encoding and stopped at the effective 768 MiB cap. Their peak resident measurements were 769,392,640 and 770,547,712 bytes. The smaller clause metadata did not yield an APB verdict at this cap. The cover observes bit 6 of the 306-bit CAN configuration vector. That use is the next bit-level dependency target, with full-model witness replay retained.


### Bit dependencies in the sliced event cone

The reduced sliced event query follows individual bit dependencies through static selects, concatenations, resizes, conditionals, and same-position Boolean operators. Operators outside those rules retain their operands conservatively. The projector preserves T-IR widths and types on retained signals and zeros unused data paths before SAT encoding. A generated startup equality retains the demanded state and image bits. Explicit initial constraints and schedule feasibility predicates remain roots. Full-model witness reconstruction and replay use the unmodified projection source.

Windows development build 08cc7d33e701264208fa1721d7de95db22ae80b4f79601463fd8a01bfdba72b2 matched 52 paired query executions and 28 witness replays, including two disjoint observed bits, sign extension, and a shared startup seed with and without an explicit initial constraint. Both transition-8 product bundles passed source-model verification.

On the paired 80-transition, 320-bit datapath fixture, the width counted over retained signals decreased from 24,005 to 645 bits. The three-run median encoding time fell from 194,613 to 2,131 microseconds, and median peak resident memory fell from 24,834,048 to 11,898,880 bytes. All six runs returned the same bounded result with the effective 256 MiB cap. Records are under q3aformal/build/can-bit-cone/.


The 10-transition CAN assertion and the 42-transition APB-to-CAN cover both reached bounded encoding and stopped at the effective 768 MiB cap, with resident peaks of 770,670,592 and 770,162,688 bytes. A separate frame-zero diagnostic on the cover also stopped at the cap during bounded encoding while requesting 33,554,432 more bytes. This shows that the CAN case reaches the ceiling before multi-frame growth is required. The next priority is to compute the selected dependency cone before expanding the startup image. Keep all physical startup edge constraints and explicitly initialized states in that projection, and retain full-model replay for evidence. No CAN verdict was produced or RTL changed.


### Projection before constructing the startup image

The sliced event query first projects the live RTL model and then builds the startup image for the retained logic. Every physical clock event, reset declaration input, and explicitly initialized state is rooted during this projection. A projected image without observed RTL state still retains the startup schedule constraints. If top-level RTL uses a name in the generated startup namespace, the ordinary construction order preserves name-collision diagnostics. Full-model fallback still rebuilds from the same source project.

Windows development build 279b92f1e8ffa73a99ad4fa41f6a945c9ff345a220f7d896109d5b0902a29cb2 passed 64 paired verdict checks and 32 witness replays. The controls include an impossible schedule in a clock domain outside the property, a conflicting pair of explicit initial values coupled by a shared startup seed, and an input-only property. Both transition-8 bundles passed source-model verification.

With 88 unrelated 96-bit registers and 16 startup events, both orders returned the same bounded result in all six runs. Post-startup cone widths were 36 bits in both versions. Median peak resident memory fell from 15,425,536 to 12,009,472 bytes. Median wall time was 0.047 seconds for both. Local evidence is under q3aformal/build/can-pre-startup-cone/.


For the frozen CAN cover, the live source cone before startup measured 37,703 of 52,589 source signal bits. The original schedule reached bounded search at frame zero and returned INCONSISTENT. Both CSR clock pins connect to the bus clock, and the derived `u_csr.w_clk_reg` edge follows `i_clk_bus`. The original fixture requested the bus edge without its CSR alias. A separate corrected manifest, `can-top-apb-can-csr-startup.q3a`, lists both rising edges on the same startup steps. No RTL was edited.

At the same effective 768 MiB cap, the corrected frame-zero cover reached bounded search and returned BOUNDED_COMPLETE with a 693,407,744-byte resident peak. This shows the startup environment is feasible and the transfer cover has no hit at frame zero. It is an initialization check. The complete transfer cover still uses 42 transitions.


With the corrected schedule and the 768 MiB configured cap, the 10-transition protection assertion completed encoding and stopped when bounded search requested 208,398,860 bytes of solver working storage. The corrected 42-transition cover stopped during encoding at the host physical-reserve floor. Neither full-bound check produced a verdict. The next optimization target is reducing allocated SAT variables for already-masked bits and the corresponding search working storage.


### SAT slots for inactive bits

The reduced sliced event encoding binds inactive bits of inputs, initial state, and sampled history to the shared false literal. It keeps the declared packed widths and positions. Explicit startup constraints remain in the cone, and full-model encoding and replay continue to check evidence.

Windows development build be162d04535178d851722b57737997705ef0d18798787b8cd567df60d58c9a9b matched 72 full/cone and legacy/sliced test executions and replayed 36 witnesses. Controls include an arithmetic carry into the only observed output bit and independent retained input bits. Both existing transition-8 product bundles revalidated against their source model.

The corrected CAN startup fixture used 4,441 inactive bit positions in both selected cones. The 10-transition APB assertion encoded 3,226,949 SAT variables and 11,137,583 clauses. Search stopped with 726,638,592 bytes of private memory in use while requesting 208,184,330 bytes of working storage. The 42-transition cover stopped during bounded encoding when a 262,144-byte clause page would exceed the same effective 768 MiB private-memory cap. These runs produced no CAN verdict. Local records are under q3aformal/build/can-masked-sat-slots/. The original RTL remains unchanged.

The paired eight-transition control reads just one bit of a 2,048-bit input. All six runs returned BOUNDED_COMPLETE at the effective 256 MiB cap. The candidate used 55 SAT variables and 92 clauses. Median peak resident memory moved from 12,435,456 to 11,530,240 bytes, and median encoding time moved from 341 to 306 microseconds. Whole-process medians were 0.031 and 0.062 seconds respectively. Run time at this scale is sensitive to process launch. The original 80-transition baseline control exceeded its search timeout and is outside this comparison.


### Release the reduced transition equations before search

Windows development build 2f3e29766652abdc642271af18318d325168e6cce95c86f78dfe0da2ded6122f drops the owned reduced combinational and next-state equations after encoding legal transitions and assumptions. It retains the properties and SAT frame bindings for classification. Only the consumed development event cone uses this lifetime. The full-model fallback still reconstructs the source transition relation. All 72 paired regression runs and 36 witness replays passed again. The existing transition-8 FAIL and COVERED bundles revalidated with source-model checking.

The 10-transition APB assertion retained 3,226,949 variables and 11,137,583 clauses and completed reduced search under the effective 768 MiB cap. It entered full-source reconstruction and stopped while encoding that full model, with 766,087,168 private bytes in use and a 56,461,537-byte allocation pending. This supplies no independently checked assertion verdict. The 42-transition cover still stopped while encoding its reduced query and requesting the next 262,144-byte clause page. The two stops now require separate work: reduce full-model evidence construction for the short query and reduce retained encoding storage for the longer cover. Local records are under q3aformal/build/can-released-search-tir/.

A separate 1,152 MiB diagnostic on the 10-transition assertion also reached full-model encoding. It stopped when private memory reached 1,207,709,696 bytes and the next 262,144-byte clause page would exceed the cap. The qualification limit remains at 768 MiB. Elapsed time and resident peaks from these two caps do not establish a matched performance gain.


### Full witness encoding without repeated startup equations

Windows development build d042e5daf2b24034cfdc20e9b84612153a6b765102104107cd37be472ddca93a classifies non-state startup signals by dependency before encoding a rebuilt full event model. It encodes the startup subgraph at frame zero and keeps any startup-named signals needed by runtime equations, clocks, outputs, properties, or pending assumptions in later frames. It fills deferred free signals with zero in later trace frames and evaluates the deferred combinational equations in dependency order. The trace still contains every full-model signal. Existing event replay checks all equations and the original property before publishing the trace. The JSON field reduced_window_outcome records the internal reduced classifier result separately from the public verdict.

The 76 paired regression executions matched expected outcomes. All 40 event witness replays passed, including a post-startup cover of bit 119 in a 130-bit value. The prior build also replayed all 10 sliced cone witnesses and both transition-8 product bundles passed source-model verification. This checks trace validity across the builds while allowing a different satisfying assignment. Local records are under q3aformal/build/can-deferred-startup-trace/.

The paired 14-transition witness benchmark uses 56 registers with 128-bit data-dependent reset expressions. All six queries returned COVERED and all six complete traces replayed with the prior source checker. Median peak resident memory fell from 136,265,728 to 71,524,352 bytes. Combined reduced/full encoding time fell from 671,160 to 262,841 microseconds and combined search time from 610,349 to 256,069 microseconds. The effective private cap was 512 MiB. These measurements are specific to the startup-heavy fixture.

On CAN, the new diagnostic identifies the reduced 10-transition result as BOUNDED_INCOMPLETE. The window ends with a possible open obligation, so there is no reduced witness to publish. Full fallback still hit the 768 MiB cap on this intermediate build. The 42-transition cover again hit the cap while encoding the reduced query.


### Pending assertion at the end of the bounded window

Windows development build f585f85f208d03925658f918d87a7dbcdc7edace03a7aabd61c9676e5f0256e3 reports BOUNDED_INCOMPLETE directly from the consumed sliced cone when a retained pending-obligation predicate can still hold at the boundary. This path creates no evidence bundle. An actual assertion counterexample or cover still requires the full-source path and replay, and unknown reduced results still fall back to the full search.

The final build matched 80 test executions and replayed 40 event traces. A dedicated pending-assertion test matched BOUNDED_INCOMPLETE across full and cone queries in legacy and sliced modes. The prior checker accepted 10 candidate artifacts, and both saved transition-8 product bundles revalidated with source-model verification.

At 768 MiB, the 10-transition CAN APB protection check returned BOUNDED_INCOMPLETE in 23.219 seconds with a 699,613,184-byte peak resident working set and no model rebuild. Its 11 frames leave a feasible open sampled obligation. This is a finite-window result without a counterexample or completed proof. The original RTL and 10-transition acceptance depth were preserved. Local records are under q3aformal/build/can-projected-pending/.

The same final build stopped on the 42-transition cover in bounded encoding after 20.781 seconds. Its reduced query reached 805,072,896 private bytes and requested one 262,144-byte clause page at the effective 768 MiB cap. Search was not entered and no cover trace was produced. This remains the top-level acceptance blocker.


### Per-page dictionaries for reduced SAT queries

Windows development build ec7073df84f5b69becc3609e31352cf3952595244220ff5c25d5ca5d9f9e0aca seals compact clause pages using localized variable dictionaries. Each compressed entry encodes a dictionary index and polarity. A page stays in ordinary storage when its literal distribution would save less than one eighth of the bytes or when an oversized clause needs its own page. Clause IDs, per-clause literal order, and normalized DIMACS are preserved. The consumed sliced event cone uses this storage. Ordinary product and full-source proof searches retain the original storage policy.

The storage oracle compared normalized DIMACS with an independent flat arena across regular, compressed, exact-fit and oversized pages. Temporary-clause rollback also passed following an injected allocation failure. Brute force matched 144 compressed-page SAT queries, 48 temporary goal verdicts, and the independent checker accepted 48 compressed-page DRAT logs. The existing SAT oracle also passed 5,400 differential and 5,400 incremental queries per original arena, with 1,233 independent proof checks each. The final build passed 80 event comparisons, 40 event witness replays including 10 accepted by the prior checker, and two source-verified startup-reset bundles.

A paired test of six million binary clauses kept the same DIMACS digest in all six runs. Median live literal capacity fell from 48,234,496 to 24,295,168 bytes. Median peak resident memory fell from 67,203,072 to 43,528,192 bytes, or 35.2%. Median loading time rose from 257.917 to 269.180 milliseconds. Median DIMACS traversal rose from 283.377 to 293.424 milliseconds. This isolates storage and traversal for a workload with frequent variable reuse. Records are under q3aformal/build/can-literal-page-dictionary/.

The actual 42-transition APB-to-CAN query completed 33 of 43 frames at the effective 768 MiB cap. It stopped during encoding with 7,353,395 variables, 25,930,052 clauses, and 71,116,270 stored literals, including the partially encoded next frame. Of those literals, 71,105,605 used dictionaries. Total live literal capacity was 179,134,806 bytes. The RESOURCE_LIMIT result contains no CAN cover verdict.

The separate 10-transition cover diagnostic completed with 11,143,446 clauses, 30,135,968 stored literals and a 649,814,016-byte peak resident working set. It found no hit or open cover attempt through the diagnostic bound. The 10-transition protection assertion retained its BOUNDED_INCOMPLETE result. Its resident peak was 650,031,104 bytes, compared with 699,613,184 on the previous run with the same cap. These are single CAN runs. The full qualification bound remains 42 transitions.


### Consume startup-only equations during encoding

Windows development build 8b7b4e6e61e0e101bd30546b6317e1bc81aef406f8420f99c8e7625141671f0e releases the expression payload of each owned startup-only equation immediately after encoding it in frame zero. Dependency order and SAT literal bindings are preserved. Runtime equations are kept for later frames, and a potential witness still reconstructs the full model from source. All 80 event comparisons, 40 event witness replays, and both transition-8 startup-reset bundle checks passed again.

Under the 768 MiB cap, the actual 42-transition CAN cover encoded all 43 frames, including 8,820,586 variables, 31,174,998 clauses and 85,617,952 stored literals. Live literal capacity was 215,635,824 bytes. Search preflight stopped because private memory was already 435,392,512 bytes and the solver estimated 576,367,590 additional bytes for watch and variable storage. The peak resident working set was 606,433,280 bytes. Qualification still requires a cover verdict and replay when reached.

The 10-transition CAN protection result remained BOUNDED_INCOMPLETE at the same clause and variable counts. The resident peak was 558,321,664 bytes, down from 650,031,104 in the preceding dictionary-only run. This is a comparison of two individual CAN runs. The original RTL sources, properties, and approved bounds were preserved. Records are under q3aformal/build/can-consumed-startup-equations/.

A separate diagnostic at 1,024 MiB reached SAT search with the same variables, clauses and literal counts. The host physical reserve stopped the run at 536,690,688 available bytes against the 536,870,912-byte reserve. It returned no cover verdict. At the qualification cap, closing the initial search preflight gap requires reducing the sum of committed private bytes and estimated search workspace by about 197 MiB. The current hot allocations are watch links, watch heads, clause positions and per-variable search state, so a clause-only storage change cannot establish closure by itself.


### Temporary backing store for SAT watch links

The consumed reduced event path can store compact permanent-clause watch links in a temporary file when the link arena reaches 192 MiB. A 16 MiB write-back cache keeps the recent blocks in private memory. The SAT search retains the original watch IDs and update order. The process memory and host reserve checks remain active, and the preflight charges the resident cache and block metadata. Scratch I/O failure becomes RESOURCE_LIMIT with the sat_watch_scratch reason. The file closes automatically on normal return and controlled failure. The Windows implementation uses exclusive creation and delete-on-close in the OS temporary directory. Other hosts use the C runtime temporary stream.

The block oracle checked eviction, reload, rewrite and reads of untouched links across more than twice the cache capacity. With scratch forced on small inputs, the solver matched the in-memory representation for 144 SAT queries and exact assignments, checked 48 temporary goals against brute force, and emitted 48 proof logs accepted by the independent DRAT checker. Each Windows oracle confirmed that temporary files were gone after return. Records are under q3aformal/build/can-watch-scratch/.

The first Windows scratch build was 2c4d0ee29258bd27091754755272581755c52bb456f6eb4b7d26f89b6d1ecb8c. It passed the 80 event comparisons, 40 witness replays, and two source-verified startup-reset bundles. On the CAN 42-transition retry the Windows host reached its physical-memory reserve during encoding, after 21 fully encoded frames. That run did not exercise the scratch search because the encoder stopped first. The separate 10-transition CAN assertion still returned BOUNDED_INCOMPLETE with 560,906,240 resident bytes, and both runs left their temporary directories empty.


### Sparse decision activity for scratch-backed SAT

Windows development build 0bdefd4ecbbcf987d7a87c58bfd02bc2307c801b78325bd8a44179e47e4dd3ee records nonzero conflict scores on demand when the permanent watch links use scratch. Its ordered candidate set contains only scored unassigned variables. It selects the greatest score and resolves ties by lowest variable ID, as in the dense strategy. Backtracking restores candidates and rewinds the cursor for unscored variables. The large CAN query avoids reserving the dense table of 8,820,587 scores, or 70,564,696 bytes, before accounting for scores actually used. Trail boundaries now use 32-bit indices, which can represent every position in the supported DIMACS variable range.

On the forced scratch oracle, result status, SAT assignments, decision counts, conflict counts and propagation counts matched in all 144 comparisons with in-memory watches. The 48 temporary goal checks and 48 independent DRAT checks passed again. The 30-variable pigeonhole contradiction with restarts matched decisions, propagations, conflicts, restarts, and the emitted proof exactly, and the independent checker accepted the proof. Records are under q3aformal/build/can-sparse-sat-activity/.

The integrated build matched 80 event comparisons, revalidated 40 event traces including 10 in the prior checker, and verified both transition-8 startup bundles. Its first CAN cover run reached 40 of 43 frames before the host physical reserve stopped encoding at 533,942,272 available bytes against a 536,870,912-byte reserve. The resident peak was 592,621,568 bytes. The result does not exercise scratch-backed search. The 10-transition protection check remained BOUNDED_INCOMPLETE with 541,888,512 peak resident bytes at the effective 768 MiB cap. Both temporary directories were empty after the runs.

A sequential retry at the qualification cap encoded all 43 frames and entered scratch-backed SAT search with the same 8,820,586 variables and 31,174,998 clauses. The logical watch scratch capacity was 249,399,984 bytes. Search ran for 2.865 seconds before the host reserve stopped it at 531,857,408 available bytes just below 536,870,912 bytes. Peak resident working set was 603,963,392 bytes. The 768 MiB private-memory preflight had succeeded. No cover verdict or witness was produced, and the scratch file was cleaned up after return. The remaining observed stop is the machine-wide physical reserve during search. The qualification bounds and the RTL are unchanged.


### Temporary backing store for sealed clause pages

The sliced event path keeps its first 128 compact literal pages resident and stores eligible later dictionary-compressed pages in a temporary stream. During SAT search and DIMACS traversal, it reloads individual pages through a cache bounded to 64 entries. A page whose dictionary would yield too little compression and an oversized clause still use the original representation. The watch-link and literal stores share the platform temporary-file implementation. Query limits, the physical memory reserve, and independent source witness replay remain in force. The JSON field reduced_literal_scratch_bytes records the active sealed clause payload placed in scratch.

The page oracle matched normalized DIMACS across flat, resident dictionary and scratch-backed pages, including injected allocation failure and rollback of a temporary clause. With both scratch mechanisms enabled, 144 SAT decisions and assignments matched the independent oracle, 48 temporary goal verdicts matched brute force, and the checker accepted 48 DRAT logs. The sparse-priority restart case matched the resident search and proof. All tested scratch files were removed on closure.

The six-million-clause control placed 7,223,040 literal bytes in scratch. This fit in the read cache, so peak resident memory was essentially unchanged across the three paired runs. A larger workload tests the benefit after the cache fills.

Build 9dfdc5329024a48e597f5f79816ee5f7e15a219f510321753875b5359a7d7ef4 was used for the Windows integration run. In the paired 18-million-binary-clause benchmark, all six DIMACS digests matched. Median peak resident memory fell from 117,358,592 to 70,483,968 bytes (39.9%). The median allocated literal capacity after traversal fell from 72,361,216 to 25,477,120 bytes and the temporary payload was 55,289,088 bytes. Median load time increased from 1.932 to 2.044 seconds, while median DIMACS traversal changed from 2.028 to 2.014 seconds. This benchmark isolates sequential storage and traversal. It does not measure random-access SAT search time. Records are under q3aformal/build/can-clause-scratch/.

The 42-transition CAN integration run encoded all 43 frames and searched under the effective 768 MiB cap for 38.389 seconds before the 95-second command deadline. It returned TIMEOUT with 561,344,512 peak resident bytes. The exact query contained 31,174,998 clauses. Active literal capacity at the end of encoding was 21,333,220 bytes, with 194,302,604 literal bytes in scratch. The watch file was sized for 249,401,024 bytes. This run produced no cover trace. The 10-transition assertion remained BOUNDED_INCOMPLETE in 26.047 seconds at the same cap. Both scratch directories were empty after completion. The build passed all 80 event comparisons, 40 witness replays and both source-model startup bundle checks.


### Search the cover goal before checking base feasibility

Windows development build fbf18399ec80e1a9cd1ed7abca6e405b2b65f67159dfeb7468b241fefece632f can search a sliced event cover's goal before solving the base model alone. A satisfying witness already satisfies the base constraints. After a goal miss, the classifier still solves the base model to distinguish an infeasible schedule from a feasible window without a hit. The full-source fallback can also use dictionary-backed clause scratch and still replays any published witness against the source model.

The final CAN cover run encoded 43 frames at the same 768 MiB cap and reached the 95-second deadline in search. It returned TIMEOUT with 560,410,624 resident bytes, 194,302,604 bytes of clause scratch payload and 249,401,024 bytes of logical watch scratch capacity. Its 20.967 seconds in search came after 25.394 seconds of source modeling and 44.943 seconds of bounded encoding. The machine load differed from the previous run. These runs do not establish a timing comparison for the new search order, and the 42-transition cover still has no independently replayed trace.

The final build passed 84 event comparisons, 40 witness replays (including 10 with the prior checker), and both startup bundle checks. The extra comparison covers a feasible window with an impossible cover, complementing an infeasible schedule and the existing successful cover and open-assumption cases. The first 10-transition CAN run stopped in cone construction at the host physical-memory reserve. The first paired synthetic timing run was interrupted by the same host reserve, so it supplies no median for the changed search order. Both CAN runs confirmed cleanup of their temporary files.

On a repeat of the paired 14-transition synthetic witness benchmark, all six runs produced COVERED and all six traces revalidated with the prior checker at the same 512 MiB effective cap. Median search time fell from 740,667 to 353,074 microseconds. Median encoding time increased from 894,648 to 1,128,027 microseconds, and peak resident memory went from 71,680,000 to 64,667,648 bytes. These are separate phases on the deterministic startup-heavy fixture. The repeat CAN 10-transition run also encountered the Windows reserve, this time while the first frame was being encoded. The preceding clause-scratch build had returned BOUNDED_INCOMPLETE on the same CAN assertion. No assertion result is claimed from either final-build run.


### Cover-directed SAT decisions and short-clause insertion

The sliced event cover path uses the existing temporary disjunction to choose a SAT decision. While no candidate holds, it prefers the last unassigned literal in the goal's order, with the polarity needed to satisfy that candidate. Once a candidate holds, ordinary SAT decision order resumes. The disjunction, transition relation, assumptions, backtracking and full-model witness replay are preserved. Clause insertion now normalizes initializer lists of up to four literals in a stack buffer. Larger clauses and vector callers share the same normalization and arena-writing logic.

An independent brute-force oracle matched 96 results with prioritized temporary goals. The prior base-query result matched after each rollback, and the checker accepted all 45 UNSAT proof logs. Additional controls checked decision polarity, the order of tied and repeated literals, tautology elimination, the empty clause, and rejection of an undeclared variable. The previous differential, incremental, and scratch-backed proof checks also passed.

In a paired benchmark of 18 million ternary clauses, all six DIMACS digests matched. Median insertion time fell from 3,105.57 to 1,937.32 milliseconds (37.6%). Median DIMACS traversal was 3,575.80 and 3,596.39 milliseconds, respectively, and median peak resident memory remained about 146 MiB. This comparison isolates clause insertion and traversal. Records are under q3aformal/build/can-cover-goal-decisions/.

Windows development build d521439607725d840489cd3c254b3f7dcb9e4a34ceb6d6e2de50838334f79bdc encoded all 43 frames of the frozen 42-transition CAN cover under the effective 768 MiB cap. The reduced query retained the previous counts of 8,820,586 variables and 31,174,998 clauses. Encoding took 27.148 seconds and search took 42.770 seconds before the original 95-second total deadline. The preceding implementation spent 44.943 seconds in encoding and 20.967 seconds in search on its CAN run. Host availability differed between runs, so this is a stage observation rather than a controlled timing ratio. The new run returned TIMEOUT at a peak of 558,686,208 resident bytes. Both temporary SAT stores were removed on exit.

At the same 768 MiB effective cap, the 10-transition APB protection assertion returned BOUNDED_INCOMPLETE in 32.390 seconds with 559,087,616 peak resident bytes. The build matched 84 event checks, replayed 40 traces (10 also revalidated by the prior checker), and reverified both startup reset product bundles against their source models.

In a second paired 14-transition synthetic witness benchmark, all six results were COVERED and all six traces revalidated with the preceding build. All runs used a 512 MiB effective cap. Median encoding time went from 371,607 to 292,877 microseconds and median search time from 198,884 to 177,262 microseconds. Peak resident medians were 64,876,544 and 64,917,504 bytes. The comparison measures both short-clause insertion and the new branch order on that fixture only.

A separate 180-second diagnostic used the same final build, original CAN sources, goal, 42-transition bound and effective 768 MiB cap. It encoded the identical query in 17.275 seconds and spent 149.128 seconds in SAT search. It returned TIMEOUT with a 560,607,232-byte peak resident working set and no witness. The temporary files were removed on exit. The unchanged 95-second qualification run and the longer diagnostic both show that search is still open after encoding. A future acceleration must find a legal witness that replays against the original model, and any restricted search must preserve the ordinary exact fallback.


### Independent cover witness from restricted input patterns

Windows development build e698ed4362b30c4a5306a0dda98236f4f3af7d3b9f172322797801cb6cfb4762 supports an explicit witness search with the synthesis-profile dev-check-events option `--cover-input-pattern NAME=LEVELS[,NAME=LEVELS...]`. Each one-bit model input gets a repeating sequence from global frame zero. A level is 0, 1, or ? for an unconstrained sample. Clock-pin names can be fixed when the source model derives edges from clock levels. Free event models expose event inputs in place of physical clock levels.

The encoder substitutes the fixed input literals before emitting gates. The reduced model retains named inputs even when the property does not otherwise reference them. A positive trace still comes from the rebuilt full model and is checked by the original source replayer. PATTERN_MISS means the restricted query supplied no completed witness and creates no proof or trace. The ordinary unseeded command remains the exact query for unrestricted absence or feasibility results.

Twenty-two pattern controls exercised full and cone search, including repeating clocks, symbolic samples, a stopped clock, an unused input, and malformed or inapplicable requests. Six successful observations independently revalidated with the preceding build and original manifest. Records are under q3aformal/build/can-cover-input-patterns/.

The frozen original 42-transition cover returned PATTERN_MISS with both synchronous and offset bus/CAN clock phases under the 768 MiB cap. The same-phase search encoded 25,600,502 clauses and finished in 83.172 seconds. The offset search encoded 25,659,795 clauses and finished in 69.250 seconds. These are outcomes for the tested schedules. No unrestricted reachability conclusion is inferred.

The HDS wait-state table and waveform WF-012 specify that PREADY is low in the first ACCESS cycle and high in the second in the synchronous CSR configuration. The top selects PARA_ASYNCHRONOUS equal to zero. The CSR captures at SETUP and registers PREADY after the delayed operation. The frozen cover required PREADY on the sample immediately following each SETUP, omitting that wait. An adjacent diagnostic manifest and monitor, can-top-apb-can-csr-waitstate.q3a and can_top_apb_waitstate_checks.sv, retain the original RTL, reset schedule, register, four ordered data values and the original one-to-six-sample CAN-side window. They insert the specified first ACCESS wait and hold the write controls and payload through completion. The old property source and manifest remain available as controls.

The revised manifest differs from the frozen manifest only in its property-source directive. Both use the same ordered 55 RTL source entries, with combined source digest c7395042f3f5e7d5b4dc472d44984861ff992420cc8d2a9a06d707e61e076751. The corrected 42-transition cover returned PATTERN_MISS for the same two schedules in 69.469 and 71.859 seconds. The one-write checkpoint found a witness in the reduced model at both 24 and 18 transitions, then stopped during full-model encoding at 768 MiB. The directed 50-transition four-write diagnostic likewise found a reduced witness and stopped before full-model replay. The full encoder's advance reservation requested 70,739,396 bytes while private use was already 767,062,016 bytes. No trace from these three reduced witnesses was published. The 50-transition diagnostic extends the window by the four BUS wait samples missing from the older cover under the alternating clock pattern. The 42-transition acceptance bound remains separate.

The build also preserved 84 unrestricted event comparisons, 40 witness replays and both source-model startup bundle checks.


### Full-model replay memory for a directed witness

Build d8810ed4ead1443828adc20abb8626d48261005a94c9eedd7284a395c33df6e9 consumes frame-zero startup expressions in the full patterned encoder and stages the later frame-storage preflight after that release. If search returns a witness, the tool retains decoded frame values and reloads the original source equations before replay, checking the source identity and deferred equation order. On the CAN one-write and four-write diagnostic runs, this moved the stop from full encoding to full SAT search. The one-write search requested 425,895,670 prospective bytes while 551,661,568 were in use. The four-write search requested 388,504,013 prospective bytes while 578,486,272 were in use. No trace was published on either stop.

The following candidate releases the remaining encoded full-model expression payloads before search and uses the watch spill path earlier. The original equation positions stay available for the replay reconstruction. Neither optimization removes obligations from the final source-model replay.

Final build eaea48eb69b0210a8b9c43a30c2a68bf002affb5e48462e2ab6d2df6e11782b1 passed 22 pattern cases with six prior-checker replays, 84 unrestricted event comparisons, 40 event replays and both startup-reset product checks. On the 18-transition one-write checkpoint at the 768 MiB cap, full SAT found an assignment and completed the source reload. Replay preparation then reached 822,476,800 private bytes, about 16.4 MiB over the cap. The 50-transition four-write diagnostic stopped in full search preflight at 426,278,912 private bytes plus an estimated 388,504,013 bytes of search storage. Its sum exceeded the same cap by about 9.0 MiB, compared with the earlier 154.2 MiB gap. Neither stop supplied a revalidated CAN trace. All scratch directories were empty after return.

A separate run of the same corrected 50-transition goal at an effective 1,024 MiB cap entered full search and stopped at the 240-second command deadline. Combined reduced and full search took 153.597 seconds, median timing was not measured, and the resident peak was 797,761,536 bytes. The reduced candidate was found again. No final trace was produced, and all temporary files were removed. This diagnostic isolates a second cost in the full witness stage after admitting the SAT scratch reservation. The next verification step is to reuse a candidate's retained input and startup values for full-model checking while preserving the unrestricted search when candidate completion fails.

### Input-guided full checking and packed trace frames

For a directed startup cover, the reduced search retains the sampled values of surviving external inputs. The checker tries those values on the rebuilt full model. A failed or resource-limited seeded search can retry with the original input pattern alone under the same command deadline. The original model and replay still determine whether a trace can be published. A candidate from the reduced query has no verdict by itself.

The witness path stores decoded frames in packed words while reloading the source model. It reconstructs the deferred startup equations against one decoded frame at a time and emits the same indexed trace format. Verification accepts numerically fitting values even when their intermediate packed representation has a different width. This preserves the existing replay contract for startup equations.

Build dfbf29e50d99ec51a49598529c3399281dc04da3337b111603043b0dd14626f0 passed 22 input-pattern cases and the same 22 cases with a 130-bit input sampled at bits 0, 64 and 129. The previous independent checker revalidated six traces from each set. Asserted seed counters confirmed the seeded path on the directed cone cases. The 18-transition CAN case captured 58 input signals from a reduced witness. The host reduced the requested 768 MiB cap to 762,998,784 bytes, and full-model reconstruction stopped at 766,578,688 private bytes before seeded search. It produced no trace and left the scratch directory empty.

Build 9bcef85c9bc0e773db753e4c611de1e44f6f1d907c91a198b982ee5a66967aa1 streams canonical transition JSON into the schedule digest. The verifier also tries permitted encoding labels through the serializer without copying the transition model. This preserves the schedule bytes accepted by the previous checker. Both 22-case input-pattern suites passed on this build, including 12 prior-checker replays in total. Both eight-transition startup-reset product bundles returned REVALIDATED.

The 18-transition one-write checkpoint returned COVERED after 77.953 seconds with a configured and effective private limit of 805,306,368 bytes. The seeded full query completed using 58 input signals without fallback. The source replay confirmed global step 17, BUS sample 8, with no open assumption. The process peak resident memory was 792,297,472 bytes (approximately 756 MiB). It published the indexed trace and schedule and removed its SAT scratch files. The separate prior executable returned REVALIDATED and exported an 8,491,303-byte Value Change Dump waveform. That executable reported 1,279,102,976 bytes of peak resident memory despite the configured private limit. Its replay demonstrates trace compatibility. The measurement does not qualify the prior checker for the same memory target.

The evidence directory is `q3aformal/build/can-bounded-witness-final/apb-u_q3a_can_apb.c_one_write_wait-candidate-768-1796326401967136900/`.

The same build passed 84 unrestricted event comparisons and 40 witness replays. At 50 transitions the corrected four-write diagnostic found a reduced candidate and completed the seeded full-model search and source reload. It stopped during schedule publication at 808,980,480 private bytes, about 3.5 MiB over the effective 768 MiB cap. Total elapsed time was 176.609 seconds. Its partially written bundle is diagnostic data and carries no verdict, and its scratch directory was empty after the stop. This run moved the limiting phase from full SAT preflight into output publication.

The streaming checker in build 9bcef85c9bc0e773db753e4c611de1e44f6f1d907c91a198b982ee5a66967aa1 revalidated the same one-write bundle in a separate process with a peak resident memory of 782,004,224 bytes (approximately 746 MiB), 38.9% below the earlier checker's single-run peak on the same bundle. This is a trace-verifier comparison, with no median runtime claim.

### Bit-packed witness storage and four-write CAN cover

Build 1fd06000fd4a74e0b77309699b97add8be5ad87fc3a001d8daf5d5a006e49441 packs signal fields across word boundaries and stores one presence bit per signal and frame. The indexed trace and schedule formats are unchanged. A publication error removes the witness files created by that attempt. Both 22-case pattern suites passed again, with 12 cross-build replays.

The corrected four-write diagnostic returned COVERED at 50 transitions under the effective 768 MiB private limit. The run used the original frozen CAN RTL with the corrected external APB monitor and five input patterns. Checked source replay reached global step 49 and BUS sample 24 with no open assumption. Elapsed time was 180.609 seconds and peak resident memory was 802,787,328 bytes (approximately 766 MiB). No SAT scratch files remained. The four-write bundle is under `q3aformal/build/can-bitpacked-event-replay/apb-u_q3a_can_apb.c_apb_to_can_mon_wait-candidate-768-1796326790972108800/`. The 50-transition result demonstrates reachability for the tested schedule. The separate 42-transition acceptance case stays open.

A separate invocation of the bit-packed build returned REVALIDATED for the complete four-write bundle without the input-pattern argument, using the same frozen source and 768 MiB configured and effective limit. It reported 787,337,216 peak resident bytes (approximately 751 MiB). Value Change Dump export succeeded and produced a 20,702,727-byte waveform. The same build passed 84 unrestricted event comparisons and 40 witness replays. Fresh startup-reset product runs emitted the expected eight-transition counterexample and cover, and both new bundles passed source-backed verification.

The bit-packed build also found an unrestricted reduced witness for the corrected 42-transition case. Full encoding then stopped with 764,436,480 private bytes plus a 60,243,252-byte reservation against the effective 805,306,368-byte cap. The run took 207.796 seconds. The reduced witness alone did not produce evidence. The next build applies input hints to covers without an explicit input pattern. If the hint cannot complete the cover, the original full query remains the fallback. Both 22-case pattern suites and the 84 unrestricted event comparisons passed, with 40 replays in the unrestricted matrix.

A separate waveform parser checked the four APB writes at address 0x10. The setup, wait and completion steps were (15, 17, 19), (21, 23, 25), (27, 29, 31) and (33, 35, 37), respectively. Write data was 0x3, 0x7, 0x5 and 0x4. The CAN monitor bit was active at the replayed witness step 49. The parser independently checked BUS clock rising edges and the wait/completion levels.

### First source-validated unrestricted CAN cover at 42 transitions

Development build d5ec8403138d59367d19f8cd081ce6a1a97b99e09f2f2d14f44ae558880c05eb returned COVERED for the corrected four-write fixture at 42 transitions with no input-pattern argument. The reduced solve supplied values for 58 retained inputs and the full solve completed without fallback. Source replay confirmed global step 42 and BUS sample 16 without open assumptions. Peak resident memory was 798,339,072 bytes (approximately 761 MiB) with a configured and effective private limit of 768 MiB. Elapsed time was 269.703 seconds under the separate 360-second diagnostic deadline. Search occupied 190.583 seconds across the reduced and full stages, including both time-limited solving passes. Scratch cleanup passed.

The prior bit-packed executable independently returned REVALIDATED for the same bundle under the 768 MiB effective limit. Its peak resident memory was 786,300,928 bytes (approximately 750 MiB). Evidence is under `q3aformal/build/can-unrestricted-cover-seed/apb-u_q3a_can_apb.c_apb_to_can_mon_wait-candidate-768-1796327299117954500/`. The result closes the functional reachability question for the corrected 42-transition fixture. It leaves the original 95-second performance qualification open.

The exported 42-transition waveform independently confirms setup, wait and completion at (15, 17, 22), (24, 26, 28), (30, 32, 34) and (36, 38, 40). The unrestricted waveform reasserts the CAN reset input and toggles the clock-stop request during the runtime window. It therefore establishes the monitor's stated reachability under unrestricted support inputs. The 50-transition directed run remains the separate evidence with both resets deasserted and the clock-stop request held inactive.

A separate 95-second diagnostic fixed the two clocks, two resets, clock-stop request and three one-bit APB controls to their values in the verified 42-transition waveform. All other inputs remained free subject to the model. This cut reduced encoding from 31,179,286 to 20,983,065 clauses and combined SAT search from 190.583 to 35.939 seconds in these single runs. Full search found a candidate, then the command reached its deadline during bounded replay. It reported TIMEOUT, produced no complete witness bundle and cleared SAT scratch. Peak resident memory was 761,479,168 bytes. The result diagnoses the remaining startup-model reload and replay cost under the original deadline. It does not qualify unrestricted search time.

### Compiler and replay diagnostics at the 95-second limit

Build 077f2f74351de7414f63ffbc33fb537408a95f4aa4e1dc5f514f0ededb50628e reuses gate definitions when compiling a same-sample event assertion. The associated standalone-event replay changes stream recursive transition expressions into the canonical schedule identity and use the packed value reader for the schedule. The prior checker accepted the unchanged schedule format in the regression matrix.

The separate native `-O2` build 6d64947699aee0261a9172775c69267be6c1d7c24617c9fbdcdcda6cd10b29ec reran the directed eight-input, 42-transition diagnostic under 768 MiB. All 20,983,065 reduced clause counts matched the comparable `-Os` run. It reduced bounded encoding from 35.768 to 28.931 seconds and property search from 37.129 to 32.888 seconds in these single samples. Full search found a candidate. Replay reached the wall-time limit, and the command exited after 96.282 seconds with no published bundle. Peak resident memory was 763,994,112 bytes. The measurement identifies the remaining replay work without qualifying the original unrestricted deadline.

The first startup reconstruction change evaluates frame-invariant deferred initialization equations once and populates each subsequent packed frame with the result. Dynamic equations are reconstructed in source dependency order. Build 1179638ff7f0c63b9faf7d43f33fd6648e40171f200dab0a8c946eee32f4221f still reached the 95-second deadline during replay. It exited after 95.516 seconds and left no published trace.

Build bf00a3c25179f1bfd99553775196f2b279cc46ef76c61481a708bfd6c99f79f5 additionally validates each decoded frame in one pass. It carries the evaluated next-state values to the next frame and checks signal widths, startup constraints, combinational equations, transition equations, and assumptions. The eight-input diagnostic returned COVERED at global step 42 under the internal 95-second deadline. The external harness measured 95.078 seconds. Peak resident memory was 760,516,608 bytes (approximately 725 MiB), with 4.552 seconds in bounded replay. An earlier executable independently returned REVALIDATED under the same 768 MiB cap, peaking at 740,618,240 resident bytes (approximately 706 MiB). The exported waveform passed the independent four-write APB check. This distinguishes internal deadline completion from the still-open external-wall-time criterion.

Records are under `q3aformal/build/can-o2-streamed-replay/apb-u_q3a_can_apb.c_apb_to_can_mon_wait-candidate-768-1796328916939977500/`. The final build passed 84 event comparisons, 40 replays, both 22-case pattern suites, and source-backed startup assertion, cover, induction and Property-Directed Reachability (PDR) checks. The unchanged Q3A-05 fixture also returned BOUNDED_COMPLETE in this build.

The unrestricted 42-transition qualification was rerun on the same build at the original 95-second deadline and 768 MiB effective limit. It encoded all 43 frames and 31,179,286 reduced clauses in 13.752 seconds. The property search reached the deadline after 71.570 seconds of solver time before it found a reduced witness. Peak resident memory was 560,762,880 bytes. The command exited after 95.125 seconds, cleared temporary SAT files, and published no evidence. The unrestricted acceptance path therefore remains limited by property search, separate from replay performance.

The experimental `-O2` executable was 9,892,888 bytes before stripping and 6,828,544 bytes after stripping. The stripped copy retained the resource section and reported the same build identity. The compact comparison executable was 4,383,232 bytes.

### Conflict analysis and scratch locality

An experimental polarity preference gave the SAT solver a starting phase for clock and reset decisions without adding constraints. The unrestricted CAN query still reached the 95-second deadline with no reduced witness. The temporary preference was removed. The exhaustive SAT oracle matched all 96 temporary-goal cases and accepted 45 DRAT logs for that experiment.

Conflict analysis now reuses the variable-mark array within each solve. Resolving a variable clears its current-level mark. The remaining marks correspond to the lower-level literals in the learned clause and are cleared before the next conflict. This removes a full variable-array allocation and zero-fill per conflict without changing the branch order. In three paired synthetic runs with 8,000,000 variables and a fixed unsatisfiable pigeonhole core, median solve time was 910.445 milliseconds before and 35.441 milliseconds after. Both builds returned UNSAT with exactly 732 conflicts, 931 decisions and 9,150 propagations in every run. The synthetic workload isolates conflict analysis and does not predict the CAN runtime.

The conflict-mark build passed exhaustive solver, incremental, sparse-rank, compressed-clause and independent DRAT oracles. It passed 84 event comparisons, 40 replays and both 22-case pattern suites. The original unrestricted 42-transition CAN query still timed out after 71.902 seconds of property search under the effective 768 MiB limit. Its result did not publish a witness. The benchmark and solver logs are under `q3aformal/build/can-o2-conflict-marks/`.

The four-way scratch cache keeps the same number of data pages and avoids evicting recently used pages solely because their indexes collide. With the same eight observed input levels, source, 42-transition window, 768 MiB private limit and 120-second deadline, the direct cache returned COVERED in 98.500 seconds and the four-way cache in 87.672 seconds. Windows counted 187,110,481,062 requested read bytes and 18,479,282,030 requested write bytes before, versus 93,837,292,757 and 8,681,191,278 afterwards. These process I/O measurements include cached operations. The earlier executable independently replayed the four-way result. Its evidence and both readings are under `q3aformal/build/can-o2-scratch-locality/io-*/`.

A separate 45-second unrestricted profile measured watch initialization at 0.907 seconds and the end of root propagation at 2.237 seconds into the property query. At timeout it had executed 54,266,859 propagations, 118,208 decisions and 185 conflicts. This points to the propagation path on the unrestricted case. The four-way build still reached the 95-second deadline without a reduced witness.

### Error-management bus-off evidence

The frozen error-management RTL was exercised by bounded full and cone models. Both returned BOUNDED_COMPLETE for the warning/passive/bus-off threshold assertion, COVERED for the threshold cover, and FAIL for the intentionally false negative control. The latter two witnesses reopened with source replay. The event PDR engine returned PROVEN for the threshold assertion, and the source-backed checker revalidated initiation, consecution and safety certificates.

A separate reset-rooted fixture uses the identical RTL and a one-cycle startup reset. Each runtime sample enables a counted transmit error and holds the other transmit increment and decrement sources inactive. The 31-transition window returned PATTERN_MISS for that stimulus. The 32-transition window returned COVERED and an earlier binary revalidated the bundle. The exported waveform independently showed the Transmit Error Counter advancing from 0 to 256 in increments of eight, with bus-off first asserted at step 32. This qualifies error-management behavior for the specified stimulus. The full-controller frame-error stimulus and the reduced-versus-finite receive/transmit memory comparison remain open. Evidence is under `q3aformal/build/can-o2-conflict-marks/eml-m4/` and `q3aformal/build/can-o2-conflict-marks/eml-reset-root/`.

### SRAM collision and engine evidence

The SRAM unit fixture copies the exact CAN build's common `VLSIT_CELL_SRAM_1W1R` macro (SHA-256 41374812261e1ba667b87db789d86b3d6966f7a9ca04594c71682638bfcea133). The external harness ties the write and read clocks together and maintains an independent reference word at address 2 after reset and a full write. It checks the active-low read enable, masked write behavior reflected in the reference word, and the documented old value on a simultaneous read and write.

At five transitions, BMC full and cone models agreed on the two assertions (both BOUNDED_INCOMPLETE with open temporal attempts at the last sample), the collision cover (both COVERED), and a deliberately false read comparison (both FAIL). An earlier executable independently replayed the collision and failure bundles in both modes. The collision cone uses 314 of 318 source signal bits, so the case makes no substantial memory-reduction claim. PDR separately proved the read-hold and read-old assertions. All three source-backed proof obligations were revalidated for each assertion.

This evidence compares bounded witness search with checked unbounded safety on the frozen SRAM unit. Automatic engine choice, dual-clock traffic, and receive/transmit memory at controller integration remain open. The fixture and evidence are under `q3aformal/build/can-o2-conflict-marks/can-sram-check/`.

The four-way 64 KiB scratch cache is the retained implementation. Shrinking the watch block to 4 KiB still reached the unrestricted deadline. Adding the current other watched literal to every disk link preserved the CDCL differential and proof-oracle results, but the guided run took 89.515 seconds and required 99,018,280,242 read bytes and 14,826,567,534 write bytes. This compared unfavorably with the retained cache and doubled the watch entry size. Both experiments were dropped. A fresh regression of the retained build passed the two 22-case pattern suites, 84 event comparisons, 40 replays, and the original nine-transition Q3A-05 case.

## Checked engine selection and CAN message RAM

The development command `prove --engine auto` selected bounded checking for an explicit frame window, induction when its options were present, and Property-Directed Reachability (PDR) for an unbounded request. Nine positive CLI and manifest cases passed. The three mixed-option pairs were rejected before evidence creation. The checked fixtures exercised bounded assertion failure, bounded cover miss, induction proof, safety proof, cover, and unreachable cover. Proof and witness revalidation used the existing checker. An earlier executable reopened compatible explicit-option bundles. A manifest declaring the new `auto` value requires a build that recognizes this manifest option. Logs are under `q3aformal/build/can-engine-selection/checked-selection-v2/`.

A separate integration fixture used the unchanged CAN message RAM arbiter and two external memory models under the same service contract. One kept sixteen 32-bit words. The other retained the target word at address 2 and allowed arbitrary values on untargeted reads. With eight transitions, both models returned `BOUNDED_COMPLETE` for the receive-write/transmit-read scoreboard and acknowledgement separation, `COVERED` for the target transaction, and `FAIL` for the deliberately false read comparison. All four witness bundles were reopened by the earlier executable. This qualifies one addressed transaction through the real arbiter. Multiple tracked addresses, byte enables, collisions and dual-clock integration remain open. Inputs and logs are under `q3aformal/build/can-engine-selection/mram-integration/`.

## Second-chance watch-cache qualification

The experimental watch scratch cache uses a reverse page index for direct hits and second-chance eviction for the existing resident page count. Page reload and dirty-write checks passed. The SAT differential and independent proof checker passed 5,400 incremental queries and 1,233 checked proof logs in the recorded oracle configuration.

The original 42-transition CAN FD query ran without input guidance. At the configured 768 MiB limit it returned `TIMEOUT` after 95.281 seconds. Windows recorded 71,191,167,852 requested read bytes and 3,440,820,207 requested write bytes, including cached operations. Scratch cleanup passed. The run published no witness. Evidence is under `q3aformal/build/can-o2-watch-clock/io-unrestricted-clock-1796333527971370500/`.

### Budgeted watch cache and two-address memory qualification

The adaptive watch cache can reserve up to 64 MiB of pages when the process and host memory checks allow it. It uses the 16 MiB capacity when the larger reservation fails, and allocates at most the number of required pages. Both sizes passed eviction, reload, dirty rewrite, and untouched-link checks. The SAT oracle exercised 240 accepted and declined growth checks, 144 dictionary brute-force comparisons, 48 independent proof logs for the compressed fixtures, and 5,400 incremental queries. The integrated build passed the startup event matrix, both input-pattern suites and the original nine-transition Q3A-05 check.

At 42 transitions with unrestricted inputs and the effective 768 MiB limit, the adaptive candidate returned `TIMEOUT` at 95.281 seconds. Encoding took 22.957 seconds and property search took 59.921 seconds. Peak resident memory was 572,428,288 bytes. Windows recorded 77,540,607,586 requested read bytes and 1,777,057,773 requested write bytes, including cached operations. No witness was published. The follow-up four-way control run had only 466,300,928 bytes available on the host at startup. Its effective private limit was 235,063,296 bytes and it stopped in source modeling. That run does not establish a matched speed or input/output comparison. Evidence is under `q3aformal/build/can-o2-watch-grow/io-unrestricted-grow-1796342886798258200/` and `q3aformal/build/can-o2-watch-clock/io-unrestricted-associative-1796342680673827400/`.

The expanded CAN message RAM fixture compared the finite 16-word memory against references for addresses 2 and 13 at eight transitions. Each model completed three bounded assertions, covered both addressed receive-write/transmit-read transactions, and found the deliberate read-comparison failure. An earlier build reopened all six witness bundles. The unchanged arbiter drives all four byte enables on a bus request, which is confirmed by the additional assertion. Partial byte masks require the SRAM unit or an interface supporting masked writes. These two address covers establish independent transactions under the one-clock arbiter contract. A sequence that writes distinct data to both addresses before reading both in one execution, and dual-clock integration, remain open. The fixture and logs are under `q3aformal/build/can-o2-watch-grow/mram-two-addresses/`.

The cross-design I2S regression caught a short-window encoding regression in the combined development build. Automatic compact-v6 selection stayed in the isolated patch for 97238a1. The combined build retained its previous default. It returned BOUNDED_COMPLETE on the unchanged I2S one-transition word-count assertion after 2.261 seconds in property search.

### Ordered memory transactions in one reset epoch

The unchanged message RAM arbiter was driven through four accepted transactions in one trace. Both models wrote `FFFFFFFF` to address 2 at step 4, wrote `7FFFFFFF` to address 13 at step 7, then read address 13 at step 10 and address 2 at step 13. Transmit acknowledgments carried the expected data at steps 11 and 14. Both 14-transition covers were revalidated with an earlier build. A separate Value Change Dump (VCD) audit reconstructed the memory contents from accepted bus requests and checked transmitted responses independently of the assertion monitor.

The unconstrained bounded search for the ordered-read assertion timed out at 25 seconds on both models at the 14-transition horizon. The same assertion was also checked by a source-level inductive invariant. It relates the two initialized memory words to the monitor's reference values, ties an active read to the transmit client, and constrains the matching response. Q3AFORMAL returned `PROVEN` for the full sixteen-word model and the two-address model, and the checker revalidated initiation, consecution and safety for each. Both cover witnesses also replayed with the invariant observation wires present. The dual-clock integration case remained open at the time of these runs.

The mutation swapped the two read addresses only in the external verification memory. Its counterexample returned `FFFFFFFF` when address 13 should have returned `7FFFFFFF`, and the earlier checker replayed it. The invariant checker independently refused the same mutant because consecution was satisfiable. Design source SHA-256 is `54b76df42138757b1041930d2b7e715b51904aee719043d9b7e9ca45c5824088`. The local bundle, waveform and proof directories are under `q3aformal/build/can-o2-watch-grow/mram-ordered-pair/`.

### CAN/BUS round trip through the real clock-domain crossing and memory arbiter

A verification adapter connects the unchanged `m_canfd_cdc` and `m_canfd_mram` modules. It sends two distinct payload words from CAN, writes addresses 2 and 13 using the receive client, and reads them in reverse through the transmit client and the actual BUS-to-CAN handoff. The adapter models the surrounding clients, with two payload records, watchdog disabled, and the chosen eight-byte frame width. It is a subsystem test of the crossed data path and memory, not a qualification of the complete transmit and receive handlers.

Each 16-word and two-address memory model returned `COVERED` at global step 64 with 33 CAN-only and 32 BUS-only steps and no simultaneous edges. The earlier verifier reopened both bundles. An independent waveform checker reconstructed both writes, both reads and both CAN responses. The aliased-memory mutant returned the wrong first payload and its counterexample replayed. The default free schedule also produced replayed round-trip witnesses. Both models produced revalidated covers with reset sources that release once per domain and cannot reassert.

The 32-transition unrestricted receive-data assertion found replayable counterexamples at step 32 under the sampled reset assumptions. Waveform audit showed the BUS reset asserted at step 30 when neither clock sampled the assumptions. The assertion therefore exercised an asynchronous reset during a transaction, outside the intended reset-stable contract. With a structurally one-shot reset in the harness, the tracked assertion still timed out under 30 seconds and supplies no safety verdict. This evidence qualifies the observed round trips and the fault-detection control, while the general multi-clock data-safety proof remains open.

Using source clock names with `--cover-input-pattern` and cone reduction originally rejected the free event-mask run with a missing-root diagnostic. Q3AFORMAL now resolves source clock names to their modeled event inputs before building the cone. Physical clock-level patterns retain their input names. The source-alias round-trip covers, prior-build witness replay, a full-model cover, alias-collision and unknown-input controls, the two pattern regression suites and startup replay passed. Records are under `q3aformal/build/can-o2-watch-grow/dual-clock-mram/coordinated/` and `q3aformal/build/can-o2-watch-grow/clock-pattern-alias/`.


The Windows follow-up ran Property Directed Reachability (PDR) on the original one-shot-reset, two-address tracked fixture and the unchanged `p_returned_data` assertion. The free event schedule reached the 12,000-query limit during proof search with five formula builds and a 72.9 MiB peak resident working set. The run returned RESOURCE_LIMIT and produced no safety verdict. All 25 input digests matched. A follow-up verification harness split the property into reply count and the first and second reply payload at bit 0. All three state-refinement runs stopped at the query limit. They leave the proof open even for the control-only reply-count obligation. The RTL and original manifest and assertion remain unchanged.

A separate transmit-clock-domain crossing cut used the original 231-bit `m_canfd_sync_hsk` and the original synchronizer modules. The first wrapper let one domain become ready before the other had sampled reset. The resulting witnesses start from unconstrained destination monitor state or a stale source request. At global step 4 the stale-request witness reaches `reg_valid_dst=1` and presents a transfer without a previous accepted source transaction. This is a startup-contract counterexample in the standalone test fixture. The frozen top connects both CDC readiness ports to `m_canfd_rst` outputs at `m_canfd_top.sv:1157–1166` and `1222–1226`. The standalone fixture does not establish reachability through that top-level reset controller.

With a verification-only reset that stays active until both domains have sampled it, all schedules passed the PDR property for payload bit 0 of the CAN word (bundle bit 128). Source regeneration reproduced its initiation, consecution and safety obligations, and the standalone checker accepted each DRAT certificate. A cover reached the full 231-bit transfer at global step 6 and replayed. The full-width data and exclusivity proofs remain open after stops at the query limit. No design RTL was modified.

The full-width transmit cut then passed with a source invariant. An independent Boolean model enumerated 587 reachable control states and compressed their exact set into 27 cubes. The invariant couples those control states with the held source and destination data. Q3AFORMAL checked the candidate against the unchanged Verilog design with the two-domain clock scheduler. It proved both `p_full_bundle` (all 231 bits and no stale read) and `p_no_overwrite` for the coordinated-reset fixture. The standalone DRAT checker accepted all six initiation, consecution and safety obligations after source regeneration. All 12 original RTL files matched by bytes. The full-width cover replayed at global step 6 with waveform SHA-256 `3d740afcfdbd65091f5d8f882bd1f1ced34ea8c73ebce0cfa0fee8aba66f33e3`. This discharges the transmit-handshake part of the round trip. The receive FIFO, message RAM service composition and top-level reset contract remain separate obligations.

The receive FIFO cut used the original depth-two, 192-bit asynchronous FIFO and allowed any schedule after both domains had sampled reset. The monitor accepted up to two frames, tracked the synchronized Gray pointer ordering, and asserted full data equality at each read. The monolithic consecution query hit its SAT decision limit. Decomposing the next-state invariant discharged the same full-width property. Source regeneration and standalone DRAT accepted all three obligations. The new checker reopened the archived transmit and receive-bit certificates. A one-bit mutation produced INCONCLUSIVE at consecution and no certificate. The independent waveform scoreboard matched two distinct 192-bit frames in order at steps 6 and 10. Waveform SHA-256 is `76d8010e72ee1a9dc56820c53877836532fb98ee61a1efe57d801417be898ac4`.

The original `m_canfd_rst` wired to the transmit handshake passed 24 checked transfers in Icarus Verilog with BUS-first and CAN-first reset release and periodic backpressure. The prior Event Mask build rejected the equivalent formal harness because the registered external reset drives the synchronizer and its registered output drives further asynchronous resets. The new Event Mask reset lowering reopens a checked intermediate-pulse witness and rules out the lost-pulse control under the fixed event pattern. Independent Icarus Verilog observes the same one pulse and final cleared register. The frozen reset-controller cut now elaborates. Its two ready assertions fail at frames 14 and 16, and independent simulation replays the same results. The archived code in `m_canfd_rst.sv:47–70` feeds each synchronizer from its own reset pin. With skewed assertion after one domain is running, the other domain can retain a synchronized peer-ready value while the peer is still in reset. The current RTL implements DEC-182 and REQ-RESET-002 by feeding both synchronizers from the AND of the two raw reset pins. Both exact archived counterexample schedules replayed against that current RTL with zero ready/reset violations. This is an archived RTL finding whose two reproducers are already fixed in the live source. The frozen cut reaches the transfer cover at frame 13, while its full data-safety query remains inconclusive.

For the current DEC-182 reset controller, a separate formal cut reused the original reset synchronizer and peer-ready logic. It reached both ready outputs at step 10, asserted just one physical reset pin at step 12, and observed both reset outputs active and both ready outputs low at step 13. The bus-pin and CAN-pin cases both replayed. Under the same input masks the frozen controller left a domain out of reset or ready, while the current controller missed both such violation covers.

The Message RAM cut used the current `m_canfd_mram.sv` unchanged. A source invariant tracked legal request owners and addresses, and related the reference words to the finite 16-word memory and the smaller two-address memory. Both models proved that an acknowledged transmit read after a preceding write returns the last written 32-bit value at addresses 2 and 13. Source regeneration and the standalone DRAT checker accepted all six proof obligations. The deliberate address alias failed the bounded data check and the guided invariant was rejected at consecution. Both storage models reached the reverse-order read cover. These results qualify the Message RAM service cut with the monitor's watchdog, ECC and TTCAN settings.

The combined verification harness retained the receive FIFO, memory arbiter and transmit handshake RTL. With the finite memory model and coordinated startup reset, an independent Icarus scoreboard verified both clock ratios under periodic memory backpressure. It observed writes of `0x11223344` and `0xEEDDCCBB` to addresses 2 and 13, reads in reverse address order, and both matching replies at the CAN endpoint. The two waveforms have SHA-256 `6a0e2a48dd69c9b4a59daab1f26291a5af7758625dba396c41cfe7e7a6acd234` and `bc16753382b81bf45b46ab730c54c11ab4f08df6e1fe8751b4b3481facbc02b6`. The initial composed invariant failed induction for both memory models. A separate one-transition diagnostic reopened a state permitted by the candidate: Message RAM was in WAIT_ACK while an old TX completion remained asserted. That impossible protocol combination allowed the adapter to advance its phase while the arbiter processed a different completion. The candidate now constrains completion pulses to the arbiter's BUBBLE phase. No reachable RTL failure is implied by this induction counterexample.

The strengthened combined invariant proved `p_returned_data` on the tracked-memory round trip with coordinated reset and unrestricted binary event scheduling. The same model includes the original receive FIFO, Message RAM arbiter and transmit handshake. Source regeneration reproduced the full certificate, and the standalone checker accepted all three DRAT obligations. The 16-word finite-memory model also proved the same property and regenerated its three independently checked DRAT obligations. On both models the cover reached the second CAN reply at global step 33 and revalidated. A waveform audit matched writes to addresses 2 and 13 at steps 7 and 11, reads in reverse order at steps 14 and 18, and the matching CAN replies at steps 20 and 33. This closes data safety for the approved two-record CDC/Message RAM adapter with coordinated startup reset. The startup/reset scenarios at the actual reset controller were checked separately. The adapter substitutes monitor logic for the full receive/transmit handlers.

### Single-pass root clause initialization

The solver now attaches watches and assigns base unit clauses in one pass. A base unit keeps its reason index and does not allocate a watched-list entry because it stays assigned at decision level zero. Learned-clause handling, assumptions, and proof serialization retain their established paths.

Three paired solves of an 8,000,002-clause scratch-backed control had the same assignments, zero decisions and two propagations. Median solve time was 396,880 microseconds before and 349,992 microseconds after. The difference was 11.8% on this setup-dominated control. The candidate passed the SAT differential and incremental oracle, 1,233 checked proof logs, scratch eviction and growth controls, startup parity and replay, both input-pattern suites, and the nine-transition Q3A-05 workload.

The current-tree CAN control and the root-initialization candidate both ran the unrestricted 42-transition query at 768 MiB. The control timed out after 95.281 seconds, including 55.306 seconds of property search. The candidate timed out after 95.328 seconds, including 57.271 seconds of property search. Peak resident memory was approximately 547 MiB on each. The two runs produced no witness. Evidence is under `q3aformal/build/can-o2-watch-grow/root-watch/` and the sibling `io-unrestricted-base-1796344262134167600/` and `io-unrestricted-root-watch-1796344427539782700/` directories.

### Latest-frame witness probe

A bounded experiment tried the last candidate frame as a root SAT assumption before returning to the complete property query. The experiment used unrestricted design inputs. On the frozen 42-transition CAN FD workload, it spent 14.794 seconds probing and 48.183 seconds in the complete property search. It returned `TIMEOUT` in 95.234 seconds under the effective 768 MiB limit. Peak resident memory was 581,373,952 bytes and Windows counted 118,537,647,442 requested read bytes, including cached file operations. No witness bundle was emitted. The probe was removed because it increased requested reads compared with the retained implementation and did not meet the milestone. The saved patch and run record are under `q3aformal/build/can-o2-watch-grow/last-frame-probe/` and `q3aformal/build/can-o2-watch-grow/io-unrestricted-probe-1796390097041789300/`. SHA-256 validation passed for all 107 files in the frozen input manifest.

### In-memory watch-link experiment

With the same unrestricted query, the budget permitted 249,435,328 bytes of watch links to remain in memory. The run wrote 194,297,805 bytes, down from 1,784,135,661 bytes in the retained root-initialization control. It still requested 112,371,073,610 read bytes, including cached operations, and reached `TIMEOUT` at 95.266 seconds. Peak resident memory rose from 573,800,448 to 756,887,552 bytes. The experiment was removed from the source tree. Its code and evidence are under `q3aformal/build/can-o2-watch-grow/resident-watch/` and `q3aformal/build/can-o2-watch-grow/io-unrestricted-resident-1796390315923705800/`.

### Bounded-event deadline overshoot (CAN-FD-TOOL-01)

**Original failure** The unrestricted 42-transition run with the clause-page cache found a cone witness and then returned `TIMEOUT` after 104.125 seconds with a 95,000 millisecond limit. The JSON reports `stop_detail.stage=source_model_rebuild` and 9.874 seconds spent in that stage. The command provided no input pattern. The run used the frozen `can-top-apb-can-csr-waitstate.q3a` manifest and `u_q3a_can_apb.c_apb_to_can_mon_wait`. To reproduce the measured case, run `python q3aformal/build/can-o2-watch-grow/clause-page-cache/measure.py clause-cache unrestricted` from the repository root. The exact command and output are preserved in `q3aformal/build/can-o2-watch-grow/io-unrestricted-clause-cache-1796390490130696300/run.json`. Timing depends on available host memory and whether the reduced solve enters source-model reconstruction just before the deadline.

**Source and cause** In [`rebuild_model`](../prototype/source/source_manager/main.cpp#L5251), `rebuild_model` invokes `lower_event_project(project)` before checking the budget. [`lower_event_project`](../prototype/source/source_manager/main.cpp#L4286) parses, elaborates, lowers and constructs the startup image without polling the command deadline. When the earlier solve finishes close to the deadline, the first poll can be delayed until this whole operation returns.

```cpp
enter_stage("source_model_rebuild");
model = {};
model = lower_event_project(project);
model.transition.cnf_encoding = encoding;
memory.check();
```

**RTL evidence** The scenario uses the four Advanced Peripheral Bus (APB) writes and cross-domain monitor observation in `can_top_apb_waitstate_checks.sv:33`. There is no failing RTL line or counterexample in this run. The suspicious code is in the tool excerpt above. The diagnostic checked the reconstruction deadline separately from successful witness replay.

### Budgeted clause-page cache

The retained candidate keeps the spilled compressed clause pages in a direct-index cache when the projected private-memory use and host reserve permit it. It retains the smaller mutable watch-link cache in that mode. If the reservation is declined, the existing watch-cache sizing remains available. Window clauses, input domains and proof rules stay the same. The solver oracle passed 5,400 differential queries and 1,233 independently checked refutations. The compressed-page branch passed 144 brute-force checks, 48 independent DRAT (Deletion Resolution Asymmetric Tautology) logs and 264 cache-policy calls across accepted and declined reservations. Both input-pattern suites, startup-reset parity and replay, and the nine-transition Q3A-05 case passed.

At 95,000 milliseconds, the unrestricted CAN FD run found a cone witness but published `TIMEOUT` while rebuilding the full model, as recorded in CAN-FD-TOOL-01. In a separate run with a 180-second deadline, the same build completed `COVERED` in 160.343 seconds at global step 42 and BUS sample 16, with no open assumption. Peak resident memory was 756,973,568 bytes and the effective private-memory limit was 805,306,368 bytes. The earlier unrestricted diagnostic took 269.703 seconds. These are two observed diagnostic runs with different deadline settings and available host memory.

The immediately preceding `root-watch` build returned `REVALIDATED` for the completed bundle. The waveform audit independently found writes of `0x3`, `0x7`, `0x5` and `0x4` to `0x0010`, each with an APB wait state and a completed transfer, and CAN monitor entry at step 42. The older `can-cover-goal-decisions` verifier rejected the new bundle because its source model identity differed. The compatible earlier build, waveform, audit, and run record are under `q3aformal/build/can-o2-watch-grow/io-diagnostic-clause-cache-1796390610363031400/`.

The diagnostic recorded 87.852 seconds in the two property searches, 34.991 seconds in bounded encoding, and 18.269 seconds across the two full-model reloads. A forward extension from the reduced witness could avoid the second SAT encoding if it supplies every required state value and validates the complete trace. Keep the full SAT fallback for unextendable traces or unsupported cases. The next section records the separate cooperative deadline fix.

### Cooperative source-model deadline checks

The source model now polls the same command deadline and cancellation state during initial construction, full-model reconstruction and replay reconstruction. Polling occurs between source files and through selected hierarchy and event-lowering loops. The original error in CAN-FD-TOOL-01 was reproduced through the same reconstruction stage on the fixed build with a diagnostic deadline of 105,000 milliseconds. The command found a cone witness and returned `TIMEOUT` at 105.312 seconds of external wall time while in `source_model_rebuild`. This closes the reproduced multi-second overrun at the stage boundary. The elapsed time can still include a single non-interruptible operation, cleanup and Windows process overhead. The measurement does not establish a hard real-time deadline.

| Frozen top-level control | Earlier build | Candidate |
| --- | ---: | ---: |
| 7-second timeout during source construction | 8.860 s wall | 7.297 s wall |
| Cancellation during source construction | 1.656 s response | 1.313 s response |
| Unrestricted historical run with a 95-second deadline | 104.125 s wall, timeout during model rebuild | 95.250 s wall, timeout during bounded property search |

The acceptance runs stopped in different stages, so the wall times measure enforcement and cannot establish a solver speedup. The fixed 95-second run used the full effective 768 MiB private limit. Peak resident memory was 698,683,392 bytes. Neither fixed deadline run wrote a witness. Both pattern suites, startup-reset parity and compatible earlier-build replay passed. Q3A-05 returned `BOUNDED_COMPLETE` at nine transitions. The candidate reopened the previously recorded unrestricted CAN FD bundle and returned `REVALIDATED` at step 42 with no open assumption. All 107 frozen input digests matched. The controls and logs are under `q3aformal/build/can-o2-watch-grow/deadline/`, `io-unrestricted-deadline-1796391119628056800/` and `io-rebuild-deadline-1796391268601522300/`.

### Smaller watch pages and separate bounded-window timings

The compact SAT propagation loop reads the existing watch-slot bit from the watcher link. Binary clauses use their fixed two literal positions. The watch scratch cache uses 16 KiB pages with the same 16 MiB and 64 MiB data budgets. The independently checked SAT oracle passed 5,400 differential queries, 1,233 DRAT refutations and 48 compressed-page proof logs. The input-pattern suites, startup-reset replays and Q3A-05 also passed.

The frozen unrestricted CAN FD run with a 95-second limit found the cone witness. Cone encoding took 17.523 seconds and cone property search took 55.090 seconds. The run stopped in full-model encoding after 95.360 seconds of external wall time. No completed witness was published. The 768 MiB limit remained effective. The read volume reported by Windows was 18,297,418,460 bytes, including cached operations. The record is `q3aformal/build/can-o2-watch-grow/io-unrestricted-watch-slot-1796391521954649900/run.json`.

The separate 180-second diagnostic returned `COVERED` at step 42 after 137.406 seconds, compared with 160.343 seconds for the earlier completed diagnostic. Peak resident memory was 756,129,792 bytes under the effective 768 MiB limit. Cone encoding/search took 16.760/53.041 seconds. The full seeded encoding/search took 20.067/16.042 seconds, followed by 7.263 seconds for the replay-source reload and 3.959 seconds for replay and publication. These are observed runs on the same fixture with differing available host memory. The completed diagnostic is in `q3aformal/build/can-o2-watch-grow/io-diagnostic-watch-slot-1796391707381645700/`.

The forward-evaluation oracle used the previously verified frame-zero state and the trace's inputs, then evaluated the same transition model without a SAT search. It matched 984,915 signal values across all 43 frames in 2.608 seconds of forward evaluation. This qualifies the evaluation step on this trace. Startup solving from the projected witness and fitting the complete replacement path under the original memory limit require separate evidence.

A second oracle used the stored input sequence and 960 frame-zero state values from the same projected source cone. It solved the full-model initialization for a single frame, computed the remaining frames by forward evaluation and validated the reconstructed cover under the original source model. The frame-zero solve encoded 2,194,640 SAT variables and took 3.921 seconds. Startup solving, forward evaluation and validation together took 10.072 seconds after loading the fixture. This was a 1,024 MiB diagnostic. The 768 MiB run declined a 5,138,496-byte allocation at 801,480,704 bytes of private memory. The prototype is outside the normal tool path and uses an existing trace to supply its input and retained-state values. It does not change either acceptance result. The next implementation needs to limit the initialization Boolean formula to the startup dependency closure and supply the input and state seeds directly from the cone solve. Evidence is under `q3aformal/build/can-o2-watch-grow/watch-slot/`.

The preceding `deadline` build independently reopened the 137.406-second bundle and returned `REVALIDATED` at global step 42, BUS sample 16, with no open assumption. The final telemetry build emits the startup-sliced cone and seeded timings under `window_phase_us` while retaining the existing aggregate `phase_us` output. The four-transition retained-bits cover checked both timing fields. The nine-transition Q3A-05 run returned `BOUNDED_COMPLETE`. All 107 frozen input digests matched.

### Forward completion from the actual reduced witness

For unrestricted startup-sliced covers using `compact-v7`, the encoder retains the first sample's state bindings. It keeps the previous retention policy for later samples. Q3AFORMAL reads the input sequence and the retained bits of the initial state from the reduced SAT result. It solves only the combinational closure of frame-zero constraints. Generated reset equalities for unconstrained states can be completed after the solve when the retained constraints do not read those states. The tool computes the trace forward, then checks the initialized state, every equation, assumptions and the cover against the unchanged full model before publishing the normal witness bundle. Unsupported cases, replay rejection or temporary resource limits can fall back to the full seeded SAT search.

The diagnostic startup formula for the frozen CAN FD trace fell from 2,194,640 Boolean variables to 404,342, with 1,417,698 clauses. Its closure used 6,756 of 17,735 combinational equations. The first integrated 95-second run reached its limit in the reduced property search. The separate 180-second run reached the forward path but the startup SAT preflight requested 26,332,566 bytes while the process used 784,384,000 bytes. The full seeded fallback completed the cover after 178.843 seconds. The runs are in `io-unrestricted-startup-cone-1796392603445286900/` and `io-diagnostic-startup-cone-1796392711731398900/` under `q3aformal/build/can-o2-watch-grow/`.

The follow-up selects a smaller scratch watch cache for the frame-zero SAT solve. The cache reservation is at most one quarter of its base watch links, rounded down to whole pages with a minimum of one page and the existing cache ceiling. This avoids reserving the large-query cache for a small initialization formula. These changes leave the full cone query's watch-cache limits intact. The small masked-state cover used the forward path and published a bundle that the preceding executable reopened. The two pattern suites, startup-reset parity and Q3A-05 passed on the follow-up build.

The follow-up's unrestricted CAN FD diagnostic stopped at 42.719 seconds during the cone run. Windows available physical memory dropped to 532,983,808 bytes, below the configured 536,870,912-byte host reserve. Its effective process cap at startup was 768 MiB, and peak resident memory was 562,675,712 bytes. No witness was published. The run therefore did not exercise the new startup watch policy on the full CAN design. Its diagnostics are under `q3aformal/build/can-o2-watch-grow/io-diagnostic-startup-watch-1796392963775743100/`. The final solver passed the 5,400-query SAT differential suite, the 1,233 independently checked refutations and the 264 cache-policy checks. All frozen input hashes were rechecked.

### Two-clock SRAM read-data qualification

The external checker uses the frozen SRAM macro with sixteen 32-bit words. A bit is eligible for comparison only after the reference observes an enabled write to that bit. The monitor samples the reference data and mask at each enabled read. Read and write clock events are independently selectable, including simultaneous events. An observation-only SystemVerilog `bind` reads the tracked word inside the macro. The proof invariant connects that word to the independently maintained write reference and relates the read register to the sampled reference. This permits arbitrary initial payloads and unrelated writes. All sixteen address instances returned `PROVEN`, and the preceding Q3AFORMAL executable revalidated the initiation, consecution and safety obligations for each. A separate explicit hold monitor proved that all 32 read data bits hold after a disabled read, under the same two-clock event model. That certificate also revalidated.

The directed clock test recorded simultaneous read and write events at global step 2 on address 2. The waveform audit checked that the active-low mask `0xFFFFFF00` preserves the upper 24 bits, the same-step read produces `0xA5A5A5A5`, and the next enabled read produces `0xA5A5A55A`. An inverted-mask control at the verification adapter returned `FAIL` at step 4. The preceding executable reopened both witness bundles. The matrix, certificates, waveform and mutation evidence are in `q3aformal/build/can-o2-watch-grow/dual-clock-sram-proof/`. All 107 frozen inputs matched their SHA-256 digests. These proofs qualify the SRAM macro under the stated digital event model. The end-to-end CAN message data safety proof remains open.

A separate retry of the unrestricted 42-transition controller query used the final startup-watch build, the 95-second command limit and an effective 768 MiB process cap. It returned `RESOURCE_LIMIT` at 53.188 seconds in the reduced property search. Windows available physical memory dropped to 493,056,000 bytes, below the 536,870,912-byte reserve, while Q3AFORMAL reported a peak resident set of 560,410,624 bytes. It published no witness. The retry record is `q3aformal/build/can-o2-watch-grow/io-unrestricted-startup-watch-1796393319153810300/run.json`.

### Bus-off pin behavior at the EML/BSP boundary

The bounded interface harness reproduced a dominant primary transmit output after bus-off while INIT had not reached the Bit Stream Processor (BSP) and no transmit point occurred. A second fixture used the unchanged Error Management Logic (EML) with externally injected transmit-error events. The EML counter reached 256 at global step 35. An independently audited waveform confirmed that the primary pin remained dominant at steps 35 and 36 while the secondary pin stayed recessive. The previous Q3AFORMAL executable replayed both fixtures. The unbounded proofs separately validated that bus-off suppresses new frame acceptance and that sampled INIT releases the pin. The stimulus does not establish top-level protocol reachability. Source locations, conditions and reproduction evidence are under `CANFD-RTL-001` in [the RTL defect report](Q3AFORMAL_RTL_BUG_REPORT.md).

The CAN FD performance retry with a 150-second diagnostic deadline and an effective 768 MiB process cap stopped after 93.563 seconds at the host reserve while searching the reduced model. Windows reported 533,778,432 bytes available against the 536,870,912-byte reserve. Evidence is `q3aformal/build/can-o2-watch-grow/io-diagnostic-startup-watch-1796393567425878100/run.json`.

### Sampled bus-off and INIT path on the full controller

A completed `m_canfd_top` system simulation used the frozen RTL and the existing bus-error stimulus. An observation-only testbench addition captured 128 Controller Area Network (CAN) clock samples from bus-off, 1 ns after each rising edge. The actual Bit Stream Processor (BSP) transmit-error pulse preceded the Transmit Error Counter (TEC) transition from 248 to 256 after 32 injected bus disturbances. Both transmit outputs were recessive before the transition and at all 128 samples from bus-off. Relative to the first bus-off sample, the configuration register INIT was observed after 75 ns and effective CAN-domain INIT after 100 ns. This scenario adds sampled full-controller evidence and leaves the dominant-at-entry scenario and behavior between samples open. The boundary finding remains documented in [CANFD-RTL-001](Q3AFORMAL_RTL_BUG_REPORT.md#canfd-rtl-001--chân-phát-giữ-mức-dominant-sau-khi-eml-báo-bus-off).

Make returned Windows DLL initialization error `0xC0000142`. Direct GNU C++ compilation of the 64 generated Verilator translation units produced the executable used for this run. The waveform, audit, run log and input hashes are in `q3aformal/build/can-o2-watch-grow/busoff-top-system/`. No simulation or benchmark was rerun to complete this report.

### Startup schedule clock alias regression

The frozen 42-transition APB-to-CAN cover manifest lists `u_csr.w_clk_reg` alongside the bus and CAN clocks on startup steps 0 and 2. The instrumented build rejected the alias in `apply_startup_reset_constraints` before SAT encoding. Edge canonicalization had merged the alias with its source clock, but startup validation and reset-duration counting still used the names from the manifest.

The correction retains the alias-to-edge mapping in the Event Mask model and applies it to both `reset_step` entries and the domain that releases each reset. Direct aliases share their root edge. Inverted aliases select the opposite root edge. A step listing the same physical edge under two names counts once. The manifest text and its digest are preserved.

On a clean Windows build, 24 controls exercised direct and inverted aliases in the full and sliced startup images. Twelve expected covers replayed. Twelve invalid schedules were rejected, including unknown domains, missing edges, and a duplicated alias/root pair that could only satisfy one of two required edges. The preceding executable rejected the formerly valid alias fixture.

The unchanged 42-transition CAN FD cover passed startup and encoded 43 frames, 8,759,286 SAT variables and 30,931,597 reduced clauses. The clean build reached the 95-second limit in the property search, with 95.282 seconds external wall time, 26.861 seconds of encoding and 54.215 seconds in property search. Its effective private-memory limit was 768 MiB and peak resident memory was 663.96 MiB. All 107 frozen inputs, the test manifest, and the bind source matched their hashes after the run. Temporary SAT storage was empty after exit. The tool published no witness.

### Short SAT clause normalization

Gate encoders generate many clauses of up to four literals. Fixed compare-and-swap steps order those clauses by variable and polarity. A single scan drops duplicates and detects tautologies. Larger clauses still use the same comparison with the general sorter. Normalized clause order, SAT variables and certificate formats are preserved.

An independent oracle compared 111,974 normalized DIMACS records per build, covering every ordered clause of length zero through six over three variables in compact and regular storage. The CDCL tests passed in both storage modes, with 5,400 differential queries, 5,400 incremental queries and 1,233 independently checked DRAT refutations per mode. An isolated append workload of 16 million two- and three-literal clauses had median time 0.430 seconds before and 0.367 seconds after in three sequential pairs.

The unchanged 42-transition CAN FD case produced the same 43-frame encoding size in both builds, with 8,759,286 variables and 30,931,597 clauses. A single measured encoding run changed from 26.861 to 25.686 seconds. Both timed out during property search at the 95-second deadline and produced no witness. The end-to-end improvement is therefore unverified.

A separate diagnostic requested a 180-second deadline and returned TIMEOUT while the chat was paused. Its 4,630.563 seconds of external elapsed time include the interruption and are excluded from performance comparisons. The same 107 frozen files, manifest, and bind source passed digest checks.

### Unrestricted 42-transition CAN FD witness within 95 seconds

The Windows x86-64 executable SHA-256 `71185532876a3d99ab16cd3523894bf6dbc6f9b0766b7aa7f3bfd88b64f8f142` returned `COVERED` in 88.593 seconds on the frozen APB-to-CAN cover. The run used the unchanged manifest, property and bound with `--model cone --memory-mib 768 --timeout-ms 95000`. No input pattern was supplied. The full source replay accepted the published witness at global step 42 and BUS sample 16 with all assumptions closed. A separate `dev-verify-events` invocation returned `REVALIDATED`.

| Measurement | Value |
| --- | ---: |
| Source modeling and startup construction | 8.455 s |
| Encoding | 13.705 s |
| SAT property search | 49.267 s |
| Full source model rebuild, forward completion and replay | 15.561 s |
| Peak resident memory | 734.19 MiB |
| SAT decisions / propagations / conflicts | 243,083 / 259,105,774 / 632 |

The reduced query encoded the same 43 frames, 8,759,286 variables and 30,931,597 clauses as the timed-out controls. The solver published no unbounded proof for this cover. All 107 frozen inputs, the manifest and the bind source matched their digests after the run. Temporary solver storage was empty on exit. Windows recorded 17.39 GB of requested reads and 2.78 GB of requested writes, which include cached operations. This run satisfies the numeric target on the recorded host. It does not isolate the speed contribution of the clause normalization change.

An independent Value Change Dump (VCD) audit confirmed four accepted writes to address `0x0010`, each with the required setup, wait and completion, carrying data `0x3`, `0x7`, `0x5`, and `0x4`. The last write completed at step 40. The end condition held on the next BUS sample, at step 42, with both INIT indicators clear and both MON indicators set. The waveform SHA-256 is `6eaf4366d6611004070a9d3a5099d02fef5d8fe3f08a34625b4c11f91bc42f47`.

A repeat on the same executable and input digests found the reduced witness with identical SAT counters. Forward completion then reached the 768 MiB private-memory cap: 805,158,912 bytes were committed and the next reservation needed 165,608 bytes. The seeded fallback also reached the cap. It returned `RESOURCE_LIMIT` in 94.735 seconds with no published witness. The result establishes one qualifying run and isolates the repeatability problem to full-model witness completion under the memory cap for this pair of runs.

Bounded diagnostics now retain the active SAT query's partial decision, propagation and conflict counts when a resource checkpoint throws. A deterministic checkpoint injection recorded 2,942 decisions and propagations before interruption, verified rollback of the temporary clause, and confirmed that normal SAT and returned decision-limit outcomes did not emit interruption data.

### Memory pressure during full witness completion

Frame-zero witness completion now substitutes each known bit of a partially fixed state before encoding the startup image. Unfixed bits still receive independent SAT variables. This avoids creating a variable and a unit clause for each fixed bit and lets gate simplification use the constant. Initialization-only lookup tables are released before startup search. An independent exhaustive check compared all 4,096 combinations of a four-bit seed, mask and completion.

A candidate with the masked binding alone again found the reduced CAN witness, with the same SAT counters. Forward completion still reached the private-memory cap, and the final fallback reached the wall deadline. It therefore did not establish a stable 95-second outcome by itself.

When a decoded clause-page allocation reaches the configured memory limit, the solver now releases other decoded pages and retries the reservation once. Temporary pages can be reconstructed from their scratch copies. A persistent memory limit still stops the command. A directed fault-injection check compared 170,000 normalized DIMACS clauses against the regular arena after one denied allocation and confirmed that repeated denial was propagated. The first CAN run with this change reached the deadline during reduced SAT search before witness completion, so it could not measure the recovery path on a full-controller witness. Both final runs used the effective 768 MiB cap and kept all 107 frozen files, the manifest and the bind source byte-identical. They reached the wall deadline during reduced property search at 95.234 and 95.203 seconds. The second run completed 259,040,468 propagations and 632 conflicts before the deadline. The earlier qualifying run completed 259,105,774 propagations and the same number of conflicts. The final executable has no new full-controller timing qualification.

### Shared clause and watch cache budget

When spilled clause pages fit in memory, the SAT solver now checks whether 64 MiB or 32 MiB of mutable watch pages also fit before falling back to the original cache. The estimate includes both caches, SAT workspace, and the existing 32 MiB search reserve. The fallback and expanded branches agreed on SAT and UNSAT in a one-million-clause scratch-backed control. The CDCL suite, incremental solver comparisons and independent DRAT refutations also passed in both storage representations.

| Frozen CAN FD 42-transition run | Result | Reduced search | Requested reads | Requested writes |
| --- | --- | ---: | ---: | ---: |
| Earlier qualifying control | COVERED in 88.593 s | 49.267 s | 17.389 GB | 2.776 GB |
| Joint-cache candidate, first run | TIMEOUT during full source rebuild | 55.851 s | 7.835 GB | 1.713 GB |
| Joint-cache candidate, second run | TIMEOUT during full source rebuild | 58.003 s | 7.835 GB | 1.713 GB |

All three found the reduced witness after 243,083 decisions, 259,105,774 propagations and 632 conflicts. The two candidate runs reduced requested reads by about 55% and writes by about 38% relative to the qualifying run. The Windows counters include cached operations and cover the entire process, including the earlier run's completed replay. These runs demonstrate a repeatable change in I/O volume; they do not demonstrate a reduction in end-to-end elapsed time. Both candidate stops were at the 95-second command deadline, before witness publication. Peak resident memory was 710.16 and 712.45 MiB against the effective 768 MiB private limit. All 107 frozen input digests and the manifest and bind digests matched after both runs.

### Batched propagation checkpoints for scratch-backed SAT

The scratch-backed propagation loop now uses the same 16-operation batching as the existing tuned resident search. Watch links and the propagation trail are preallocated. Scratch-page growth and changes to wide watch positions retain direct memory checks. The numeric SAT propagation limit is still evaluated for every propagation.

A 200,000-variable implication chain changed from 587 resource callbacks to 221. Both runs propagated all 200,000 assignments with zero decisions and stopped at exactly 501 propagations when given that limit. The retained build passed the differential, incremental and independent DRAT oracles in both clause storage modes.

The frozen CAN FD 42-transition run reached the reduced witness using the same 243,083 decisions, 259,105,774 propagations and 632 conflicts as the two joint-cache controls. Reduced SAT property search took 54.313 seconds, versus the two previous observations of 55.851 and 58.003 seconds. The process returned TIMEOUT during full source-model reconstruction after 96.531 seconds of external wall time. Peak resident memory was 710.50 MiB and the effective private cap was 768 MiB. All frozen input digests matched, and the run published no trace.
