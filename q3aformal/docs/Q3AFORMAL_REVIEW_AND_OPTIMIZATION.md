# Q3AFORMAL Review and Optimization Record

## Current disposition

The owner accepted **R151** on **2026-12-02** as the Windows development-build closeout for the verified functional issues. The baseline and Event Mask command-line regressions passed. All 191 product model-lowering comparisons matched, and prior Event Mask certificates and witnesses revalidated. R151 adds read-only property discovery to the Event Mask development build. Proof and replay for that profile continue through the development commands. [Finding status and R151 closeout](#finding-status-and-r151-closeout) · [User Guide](../USER_GUIDE.md)

**Current status.** The pinned nine-transition Q3A-05 check now returns `BOUNDED_COMPLETE` on the current Windows candidate. The earlier resource stops remain part of the historical record. The CAN FD 95-second target is outside acceptance. The owner removed the earlier 30% source-line reduction target from the functional closeout scope. [Q3A-05 evidence](Q3AFORMAL_INCREMENTAL_BMC_PLAN.md#current-windows-requalification) · [Resource optimization](#resource-optimization-plan-and-targeted-results) · [Footprint measurements](#source-and-package-footprint-measurements)

### Product startup reset and BMC bundle review (2026-12-03)

The retained R151 build reproduced both reported failures at the eight-transition boundary. Compact Bounded Model Checking (BMC) allocated aliases for combinational targets after it processed the initial-value list, so generated startup-reset predicates were skipped. Independent replay rejected the resulting counterexamples and cover witnesses. The fixed encoder constrains those predicates once their frame-zero literals exist.

The bundle verifier rebuilt bounded queries using ordinary frame allocation at all depths. It now uses the same clause storage and frame aliasing policy as the producer for both witness and no-witness queries, and still compares the exact Conjunctive Normal Form (CNF) hash. The CLI option `--frames N` denotes N transitions and N+1 sampled frames. Regenerate affected startup-reset bundles with the fixed build.

The existing `proof_artifact_schema` field continues to identify the standalone proof record format (2). `pdr_invariant_schema` identifies the Property Directed Reachability (PDR) property-cone invariant format (3). The SAT core notes now list restart encodings `compact-v2` through `compact-v6`. The conformance matrix lists division, remainder and integral power for the opt-in two-state profile and retains baseline rejection.

Windows validation on the fixed build covered 4, 5, 7, 8 and 9 transitions, with and without startup reset. The bounded and PDR counterexamples and cover witnesses replayed, and the PDR proofs of safety and unreachability revalidated. Native debugger smoke tests loaded both eight-transition reset witnesses. Strict source verification regenerated the exact saved query for a retained eight-transition R151 bundle and reopened the seven-transition startup-reset bundle. The product CLI and packed arithmetic regression suites passed.

### RV32IM CSR counter proof follow-up (2026-12-05)

A Windows development build ran a reconstructed suite of 17 assertions and five covers against the unchanged `RISCV_24_08_2026` `rv32im_csr_file` snapshot. The suite preserves the design's default parameters. The SystemVerilog wrapper uses a package-qualified static enum cast at the device-under-test boundary. After retries, 15 assertions were proven and all five covers were reached. The two low-word counter assertions remained open.

| Counter | Original result |
| --- | --- |
| `mcycle[31:0]` | Property Directed Reachability (PDR) stopped first at the Windows physical-memory reserve and then at the search-query budget. Bounded Model Checking (BMC) with `--frames 8` reported an incomplete result with a pending boundary obligation. |
| `minstret[31:0]` | PDR stopped at the Boolean satisfiability (SAT) propagation budget. BMC stopped at the Windows physical-memory reserve. |

The original queries coupled clock-sampled read data and assertion history with the control and arithmetic of each update. Splitting the comparison into byte and nibble slices closed some slices and still encountered a resource limit. A separate read-mapping proof and update proof closed both assertions. The read mapping establishes that the selected Control and Status Register (CSR) read returns the low 32 bits of its counter. The update monitor captures the predicted low word at a qualifying read with write disabled. It checks the prediction at the next active clock sample and clears validity asynchronously on reset. The prediction is the prior value plus one modulo 2³² for `mcycle`. For `minstret`, it increments only when the prior sample retires an instruction. Connecting the update proof to the read mapping at both samples implies the original consecutive-read assertions.

| Obligation | Q3AFORMAL result | Proof time | Certificate revalidation |
| --- | --- | ---: | --- |
| `cycle_step` | `PROVEN` | 1.375 s | `PROOF_REVALIDATED` |
| `cycle_read` | `PROVEN` | 1.906 s | `PROOF_REVALIDATED` |
| `retire_step` | `PROVEN` | 2.015 s | `PROOF_REVALIDATED` |
| `retire_read` | `PROVEN` | 0.969 s | `PROOF_REVALIDATED` |

The proof run uses the free-event-mask synthesis development profile with `compact-v6`. For each update, `dev-prove-events --invariant-signal` checks initiation, consecution and safety against the wrapper predicate. A separate `dev-verify-event-proof` invocation revalidated each certificate and its three Delete Resolution Asymmetric Tautology (DRAT) obligations. Two cover witnesses replayed successfully. One showed that `mcycle` wraps from `0xffffffff` to zero. The other showed that `minstret` holds at `0xffffffff` without retirement and wraps after retirement. SHA-256 checks confirmed the original package and CSR RTL were unchanged.

For this reconstructed suite, the combined evidence closes 17 assertions and five covers. The counter results apply to the low word under the original consecutive-read guards and do not establish high-word or simultaneous software-write behavior. The timings describe these four local obligations.

### December 5 campaign issue review

The archive reports a false verdict, syntax and profile restrictions, and resource limits from dirty macOS development builds. The Windows comparison uses the current C++ line. The archived labels identify the fixtures and the report does not transfer the macOS timings to Windows.

| Finding | Disposition |
| --- | --- |
| C1 | Corrected the false failure on an assigned clock alias and a net declaration assignment. Both share the root clock history and event. The direct-child control remains proven. A wrong-edge negative control fails and its witness replays. |
| R01–R03 | Constant-select folding was already present. The remaining GPIO mux failure came from the selected branch keeping a separate event domain. The clock fix resolves it and handles one-bit inversion and falling-edge assertion sampling. A runtime clock mux remains rejected. |
| R04, R09, R13, P1 | The current baseline already passes the supplied generated-array writer, zero-argument function, case-generate and function-loop reproducers. These results qualify the reduced cases. They do not cover the full designs named in the archive. |
| R05 | An exact-width child output can drive a fixed in-range unpacked element in event-mask synthesis. Existing ownership and overlap checks still apply. |
| R06–R07 | A complete plain case may discard an unreachable X-valued default, as an exhaustive casez could already do. The archive uses `t.p_ok`, but this top-level property is selected as `p_ok`. Reachable X remains a four-state operation. The R07 stimulus passes the bounded four-state run for six steps with binary asynchronous reset. |
| R08 | The baseline accepts variable-base part-select writes. Replacing the dynamic readback assertion with four fixed-lane obligations proves all four input selections. The monolithic proof remains resource-sensitive. |
| R10 | Module-local names shadow wildcard imports, including a compilation-unit import. An explicit same-scope import conflict remains invalid. |
| R11 | The event-mask latch subset now accepts a single nonblocking write to the fixed destination. Product and sampled four-state latch support remains outside the qualified profiles. |
| R12 | The event-mask limit of 64 cells and 4096 bits per inferred memory remains. The experimental exact-memory path is selected with `dev-prove-memory`, not by setting `Q3A-EXACT-MEMORY-DEVELOPMENT` as a manifest profile. |
| R14 | A fixed part-select of a simple packed vector supplies its own width to `$bits` and size casts. Width bounds are evaluated in the query scope. Elaboration and a functional truncation proof pass. |
| R15 | The sampled-value development profile now accepts an integral size cast with `$stable` in the same non-event project. Released R0.10 sampling semantics remain separate. |
| R16 | Function-local aggregate support remains a profile limitation in the P0 reproducers. The vector control and event-mask unpacked control pass. |
| R17 | A one-bit reset expression formed from non-clock inputs works both at a child reset port and through a named wire. Independent assertions check that either input can reset the child. The model observes settled levels and does not represent sub-step glitches. |
| P2–P3 | The small Gray encoder still hits a PDR propagation limit or a bounded search timeout. An explicit cone and encodings `compact-v7` and `compact-v8` did not close that query in the measured run. SAT search time need not increase monotonically with the bound. |
| P4 | The archived Windows baseline check stayed below 35 MiB of sampled private memory under an external watchdog. The source-lowering checkpoint now checks the configured memory budget in addition to polling timeout and cancellation. With a 12 MiB budget, the archived project returns RESOURCE_LIMIT in source_model. The Windows trace starts with reset deasserted and reports a response mismatch from unconstrained startup state. This leaves the reset-rooted RTL behavior and the old macOS resource result unqualified. |

The clock regressions check both edge polarities, revalidate the two proof certificates, and replay a deliberately incorrect opposite-edge assertion. Dynamic clock selection and reachable X in the two-state profile remain fail-closed. The work uses copies of the archived fixtures and changes no design RTL.

### December 5 P2 and P3 follow-up

The P2 and P3 Gray encoder reproducers have byte-identical source, checker and manifest
files. The comparison used the installed Windows executable from source commit
`30c83eb` and a separate optimized Windows candidate on the same host, with a
12-second deadline, a configured private-memory cap of 192 MiB and the default
10,000 Property Directed Reachability (PDR) search queries. The adaptive host-memory
cap can be lower. The candidate executable SHA-256 was `ad4b6ccf0197937fe8726e479f54cd3a955c218c33bfe3c8c70baa2594c5a84b`.

| Workload | Installed, first run | Candidate, first run | Installed, repeated | Candidate, repeated |
| --- | --- | --- | --- | --- |
| Gray 32-bit, PDR | `RESOURCE_LIMIT` (sat_propagations), 6.23 s | `PROVEN`, 3.48 s | `RESOURCE_LIMIT` (sat_propagations), 6.30 s | `PROVEN`, 3.11 s |
| Gray 32-bit, BMC 3 transitions | `RESOURCE_LIMIT` (memory_budget), 2.50 s | `BOUNDED_COMPLETE`, 0.67 s | `TIMEOUT` (wall_time), 12.36 s | `BOUNDED_COMPLETE`, 1.05 s |
| Gray 32-bit, BMC 8 transitions | `BOUNDED_COMPLETE`, 3.05 s | `BOUNDED_COMPLETE`, 1.59 s | `BOUNDED_COMPLETE`, 5.53 s | `BOUNDED_COMPLETE`, 2.62 s |
| Gray control without XOR, PDR | `PROVEN`, 2.16 s | `PROVEN`, 2.09 s | `PROVEN`, 4.70 s | `PROVEN`, 3.31 s |
| Conditional sum, PDR, original manifest | `RESOURCE_LIMIT` (sat_propagations), 0.58 s | `RESOURCE_LIMIT` (sat_propagations), 1.25 s | `RESOURCE_LIMIT` (sat_propagations), 1.39 s | `RESOURCE_LIMIT` (sat_propagations), 1.55 s |

The event-model PDR search projects a guarded positive word equality into bit
obligations, preserving the original transition relation and assumptions. It
combines inductive clauses in the original state numbering and independently
checks initiation, consecution and safety. Safety retains the original violation
query and adds an equivalent disjunction of bit failures. Each lane proof uses
Reverse Unit Propagation (RUP), with the temporary failure negated in the
emitted clauses so the independent Deletion Resolution Asymmetric Tautology
(DRAT) checker validates a single certificate. The original guarded word
comparison stays in the design assertion. The proof revalidated, and a
certificate generated by the installed build for the no-XOR control also
revalidated with the candidate. Bounded Model Checking (BMC) searches the
finite-window bit failures and replays witnesses against the original assertion.

For the conditional-sum P2 case, add `option event_cnf compact-range-v1` to a
copy of the manifest. The encoding derives a conservative unsigned upper bound
for combinational sums and conditional operands, including declared-width
wraparound. This version is opt-in, so existing manifests retain their prior
encoding. The optional encoding proved the archived sum of 32 conditional
terms with `PROVEN`, the certificate
revalidated, and BMC completed at three transitions. The unchanged-manifest PDR
run still reached the propagation limit. On the installed build the three-transition
BMC run was variable, with both a bounded completion and a wall-time limit observed.

Fault-injection copies changed the Gray reference at bit zero and tightened the
conditional-sum bound from 32 to 31. Both engines reported `FAIL` on each copy
and both BMC witnesses replayed. The archives, RTL, checker and original manifests
used for the before-and-after runs were preserved. No design RTL defect was
observed in the Gray case.

| Remaining P3 probe | Installed | Candidate |
| --- | --- | --- |
| Asynchronous FIFO, 10 transitions | `BOUNDED_INCOMPLETE`, 11.31 s | `TIMEOUT` (wall_time), 12.48 s |
| Asynchronous FIFO, 16 transitions | `TIMEOUT` (wall_time), 12.66 s | `TIMEOUT` (wall_time), 12.88 s |
| Timer, 3 transitions | `BOUNDED_INCOMPLETE`, 0.83 s | `BOUNDED_INCOMPLETE`, 0.53 s |
| Timer, 6 transitions | `BOUNDED_INCOMPLETE`, 0.50 s | `BOUNDED_INCOMPLETE`, 0.36 s |

The asynchronous FIFO capacity issue remains open. The ten-transition result
was sensitive to available host resources in this run, and neither build
completed 16 transitions within the deadline. The candidate also timed out at
30 seconds with the reduced cone at 16 transitions. The timer queries report an
open bounded obligation. Their wall-clock order remains depth dependent.

### Asynchronous FIFO P3 follow-up

The archived four-entry first-in, first-out (FIFO) case checks that the read
interface cannot report valid data when the independent checker occupancy is
zero. The rooted antecedent observes two reset samples on the receiving
clock with activity on the other clock, then allows 0 to 48 more receiving
clock samples. The event model contains 81 next-state equations and 50
initial-history chains. The baseline at 16 transitions reached the deadline
during the Boolean satisfiability (SAT) search for a violation. Source
analysis, encoding and feasibility had already completed. An instrumented
10-transition baseline performed about 34 million propagations and 13,321
conflicts. Splitting the query by end frame and replacing the range-monitor
prototype with a smaller monitor did not close the 16-transition case.

The new witness-query preprocessor propagates unit clauses and eliminates
variables by bounded resolution. It caps clause growth and checks its
transient memory budget before allocating. A satisfiable reduced query is
expanded back to the original variable numbering and checked against all
original clauses before assertion replay. Compact in-memory clauses also
reuse stable views, and eligible search windows give more weight to recent
conflicts. Proof-recording queries retain their original clause set.

| Transitions | Variables before | Variables after | Clauses before | Clauses after |
| --- | ---: | ---: | ---: | ---: |
| 10 | 18,579 | 2,774 | 64,064 | 18,480 |
| 16 | 36,055 | 5,650 | 126,390 | 39,308 |

The paired Windows runs used the same rooted manifest, SystemVerilog Assertions
(SVA) checker, register-transfer level (RTL) files, 20-second deadline and configured
192 MiB private-memory cap. The fixture file hashes matched before and after.

| Transitions | Prior Gray/P2 build | FIFO candidate |
| --- | --- | --- |
| 10 | `BOUNDED_INCOMPLETE`, 9.83 s, 21.2 MiB peak resident | `BOUNDED_INCOMPLETE`, 2.84 s, 30.7 MiB peak resident |
| 16 | `TIMEOUT`, 20.06 s, 31.8 MiB peak resident | `TIMEOUT`, 20.12 s, 62.0 MiB peak resident |

The 10-transition query ran 3.46 times as fast in the paired run.
`BOUNDED_INCOMPLETE` records a completed search with no finished violation
and pending temporal obligations at the boundary. An extended candidate run
with a 120-second deadline returned `RESOURCE_LIMIT`, 26.72 s, 61.2 MiB peak resident when the
Windows host reached the physical-memory reserve.
A repeat with a 90-second deadline returned `TIMEOUT`, 91.12 s, 72.3 MiB peak resident.
The reduced model (cone option) also timed out during SAT search with a
30-second deadline. The 16-transition rooted assertion remains unqualified.

An exhaustive truth-table oracle agreed with 44 satisfiable and 36
unsatisfiable reduced queries and checked every reconstructed satisfiable
assignment. The archive's separate unrooted FIFO control reported `FAIL`
and its witness replayed. The Gray regression retained the bounded results
at 3 and 8 transitions, as well as the independently revalidated PDR proof.

The baseline executable SHA-256 was `ad4b6ccf0197937fe8726e479f54cd3a955c218c33bfe3c8c70baa2594c5a84b`. The FIFO candidate executable
SHA-256 was `54084460f633adb06601f05e66e9bae1eedaa5b167834d209a20a560b3921524`.

### SAT search follow-up for the asynchronous FIFO

The same archived rooted FIFO query was re-run with a 192 MiB configured
private-memory cap and a 90-second deadline. All original register-transfer
level (RTL) sources, the SystemVerilog Assertions (SVA) checker and the project
manifest matched byte for byte. The baseline already includes bounded
variable elimination and the earlier model-construction improvements.

The conflict-driven clause learning (CDCL) path now minimizes learned clauses
using the implication graph. At a root restart, it retains binary clauses,
low-glue clauses and any learned clause that explains a live root assignment.
The remaining store is pruned and rebuilt with root reasons remapped.
Preprocessor occurrence lists are released before reduced search. The tuned
ordinary search batches hot propagation checkpoints, and proof recording
keeps its established search path.

| Transitions | Earlier FIFO build | New search build |
| --- | --- | --- |
| 10 | `BOUNDED_INCOMPLETE`, 3.14 s, 31.0 MiB | `BOUNDED_INCOMPLETE`, 3.22 s, 26.6 MiB |
| 16 | `TIMEOUT`, 90.23 s, 104.0 MiB | `TIMEOUT`, 90.20 s, 38.1 MiB |

Times are wall-clock seconds and memory is peak resident process memory.
At 16 transitions the paired queries both exhausted the 90-second limit in
SAT search. The extended four-minute run returned `TIMEOUT`, 240.58 s, 38.2 MiB. The fixed limit remains 192 MiB.

Diagnostic end-frame sweeps discharged the first 13 candidate frames in a
16-transition formula. A separate partition by the reset-prefix completion
also discharged its residual and earliest branches. Later frames and a branch
rooted early in the window still required substantial SAT search. Those
partition experiments do not change the delivered model or assertions.

The search regressions covered 80 formulas checked by exhaustive enumeration,
a satisfiable pigeonhole formula, an unsatisfiable 9-to-8 pigeonhole formula
with 36,793 conflicts, the Deletion Resolution Asymmetric Tautology (DRAT)
proof path, the FIFO witness replay and the Gray bounded checks and proof
revalidation.

Baseline executable SHA-256 `54084460f633adb06601f05e66e9bae1eedaa5b167834d209a20a560b3921524`. Candidate executable SHA-256
`d4bdbd8e0ed1b9a3d23b340e2d3775394dfcbc90ed35ef6c499889309d9b73af`.

### Incremental Event Mask BMC qualification

The opt-in `--search incremental` path appends transition frames and local
constraints in the same encoder and solver. Supported temporal assumptions
are represented by Event Mask monitor state and same-sample constraints.
The requested final boundary still checks their pending flags. Prefix UNSAT
discharges only the goals in the tested prefix because any admissible
extension projects to that prefix. A scoped SAT or unknown prefix keeps its
goals live. Selector-scoped queries may use the unconditional learned cache
and discard their scoped learned clauses. Decoded witnesses use the existing
full-model replay. The solver rebuilds watches and a trail for each solve.

The comparison used the installed `ca893a9` canonical executable and the
candidate built from that commit plus the incremental patch on Windows x86-64.
Both used a 240-second deadline and a 192 MiB private-memory cap. The RTL,
assertion and manifest matched the same 25 archived fixture hashes.

| Transitions | Canonical before | Incremental after | Incremental encoding telemetry |
| --- | --- | --- | --- |
| 10 | `BOUNDED_INCOMPLETE`, 1.47 s, 25.97 MiB | `BOUNDED_INCOMPLETE`, 0.84 s, 20.30 MiB | 2 prefix queries, 5 closed goals, 8,559 variables, 27,800 clauses |
| 16 | `RESOURCE_LIMIT`, 85.31 s, 38.62 MiB | `BOUNDED_INCOMPLETE`, 29.61 s, 23.53 MiB | 3 prefix queries, 5 closed goals, 13,312 variables, 43,516 clauses |

Memory is peak resident set size. The canonical 16-transition run stopped
during SAT search when the Windows physical-memory reserve was reached.
Its elapsed time is the time to that stop. A `BOUNDED_INCOMPLETE` result
reports a finished check of completed violations in the requested window
and reachable pending obligations at the boundary.

| Qualification scope | Observed evidence |
| --- | --- |
| Event Mask assertions and covers | 40 canonical/incremental pairs matched at depths 0, 1, 3, 5 and 8. |
| Source-backed witness replay | 36 generated witnesses revalidated, including two-clock and temporal scenarios. |
| Independent finite trace oracle | 30 engine results matched the exhaustive oracle for simultaneous clock events, a temporal assertion and a temporal assumption. |
| SAT selector isolation | A satisfiable scoped conflict and an unsatisfiable scoped query left a following base query satisfiable. |

Candidate executable SHA-256 `2ed215c46eb70a394b1f480e79afbe99ab58ff07aca14acf8f76afb2beb11d50`.

### M2.1 finite sequence operators in Event Mask

The Event Mask synthesis development profile accepts finite sequence `or`,
`and`, `intersect` and `first_match(sequence)`. Every operand uses the
assertion's sampling event. `first_match` excludes later endpoints of the
same attempt while retaining ties. Its generated history advances on the
property's sample enable. Aborted attempts are cleared by the existing
`disable iff` guard, including global steps without a sampling event.
The monitor shares identical prefix gates and delays for the newly
accepted compositions only, preserving the layout of prior Event Mask
monitors. Existing finite lowering limits and the bounded boundary
classification still apply.

An independent trace evaluator matched 1,773
endpoint queries across 197 trace-and-endpoint selections,
including tied endpoints, skipped samples, asynchronous abort, overlapping
starts and an intersection with disjoint endpoint sets. Canonical and
incremental results matched in 66
additional pairs. The candidate revalidated 267 newly
generated witnesses and reopened 36 previous Event Mask witnesses.

The standalone property-source path also produced a cover witness. Match items and the next-stage within operator were rejected with source diagnostics.

Boundary reporting remains conservative. The disjoint intersection fixture had no matching endpoint in the trace checks and still reported BOUNDED_INCOMPLETE in the unrestricted three-transition run. That status describes pending monitor states and does not establish that they can complete.

The FIFO comparison used the installed `33f2e4a` baseline and a Windows
development source build based on `8002060` with the M2.1 changes.
Each row has three independent processes at a 192 MiB configured private
memory cap and a 240-second deadline. All 25 input hashes matched before and
after each run. The source RTL, assertions and manifest were unchanged.

| Configuration | Transitions | Status | Median wall seconds | Maximum peak resident MiB | Sequence monitor state bits |
| --- | ---: | --- | ---: | ---: | ---: |
| before-canonical | 10 | BOUNDED_INCOMPLETE | 1.03 | 26.12 | — |
| before-incremental | 10 | BOUNDED_INCOMPLETE | 0.64 | 20.39 | — |
| after-incremental | 10 | BOUNDED_INCOMPLETE | 0.58 | 20.28 | 49 |
| before-canonical | 16 | TIMEOUT | 240.05 | 39.66 | — |
| before-incremental | 16 | BOUNDED_INCOMPLETE | 19.69 | 23.63 | — |
| after-incremental | 16 | BOUNDED_INCOMPLETE | 19.02 | 23.40 | 49 |

A resource-limited or timed-out row measures time to stop. A
`BOUNDED_INCOMPLETE` result indicates reachable pending obligations at the
boundary and no completed violation within the checked window. The M2.1
state counter is collected before projection. The installed baseline did
not emit that counter. Per-run evidence includes time for model
construction, encoding, feasibility, property search and boundary search.

### M2.2 Event Mask containment and hold operators

The Event Mask synthesis development profile now accepts `throughout` and
`within` through the finite sequence matcher. Containment considers every
inner start that fits inside the outer match and returns the outer endpoint.
A throughout guard is checked on every sample in the selected interval.
The lexer and compiler continue to isolate the operators to the eligible
development profiles.

The independent trace evaluator matched 985 endpoint checks over 197 trace
and endpoint selections. Coverage included an inner start at a later sample,
a throughout guard failing between samples required by its operand, mixed
operator precedence, asynchronous abort, and nested first_match.
Canonical and incremental Event Mask matched on 42 paired runs.
The candidate replayed 132 witnesses.

The original AXI2TLUL skid buffer was copied byte for byte. Its stall and
accept-to-release covers each returned COVERED in canonical and incremental
Event Mask, and all four witnesses returned REVALIDATED. The test covers
were added in a scratch property source.

#### Full AXI2TLUL read path lowering issue

Both the M2.1 baseline and this candidate reject the original full bridge
read-burst setup during transition encoding. The baseline reproducer is
`dev-check-events example/axi2tlul-read-burst.q3a --property u_sva.c_tl_a_stall --frames 4 --search incremental`.
The candidate also rejects canonical and cone runs with the protocol
covers in a scratch copy. The source location is
`example/design/rtl/m_vlsit_axi2tlul_rd_req.sv:161:27`. The RTL statement
`aligned = f_align(addr, size);` passes the `f_next` formal `addr` to
`f_align`. The resulting intermediate representation references a signal
named `dut.u_rd_req.addr`, which is absent from the elaborated signal set.
This points to nested function argument binding or substitution during
lowering. A targeted fixture should compare nested calls against a
directly inlined expression before a compiler fix is applied. No design
defect was established by these runs.

The failure also reproduces with the unchanged read-request module as top,
a scratch cover checking only reset deassertion, and two transitions.
Both canonical and incremental searches reject the unqualified formal
name addr at the same source line. This isolates the issue from bridge
hierarchy, the new sequence operators, and the incremental search path.

The compiler now captures a substituted nested-call argument before a
callee can retain it in a shared local expression. When that binding
changes, even a small runtime value is bound outside the callee's local
namespace. A four-bit equivalence fixture with a shadowed `addr` name
returned FAIL on the previous build and BOUNDED_COMPLETE on the fixed
build in both searches. An intentional one-bit mutation still returned
FAIL and its witnesses reopened. A separate eight-bit equivalence stress
run on the fixed build exceeded its 25-second budget.

The original read-request module returned COVERED in both searches. The
unchanged full-bridge manifest and existing `u_sva.c_tl_a_stall` cover also
returned COVERED at four transitions. The scratch request/response cover
returned COVERED and REVALIDATED at twelve transitions. The unrestricted
backpressure cover produced a replay-backed WITNESS_PENDING_ASSUMPTION.
A separate cover run used a documented input pattern with consecutive
clock samples, idle write inputs, and release of TL request backpressure
at sample 6. It returned COVERED and REVALIDATED with no open assumption.
All original RTL and published manifest hashes were preserved. The final
candidate also reopened the 36 previous Event Mask witnesses.

#### Event Mask occurrence repetition

The monitor holds active states by occurrence count instead of unrolling
the gaps between hits. Goto emits a match only on an occurrence.
Nonconsecutive repetition can emit a match on a subsequent nonmatching
sample while the count remains in range. A finite count does not bound
the gaps. The supported development slice includes covers, concatenation,
union, and implication antecedents with finite consequents. The
subsequent per-attempt monitor extends this to counted consequents.
The extensions below add earliest-endpoint selection and endpoint
correlation for compound counted sequences.

The independent evaluator matched 1,182 endpoint queries across 197 trace
and endpoint selections. The two Event Mask search modes matched in all
48 paired cases, and 442 new witnesses replayed. The long-gap case replayed
with 135 samples from the first hit to the second. Five negative cases
checked invalid bounds and source diagnostics. The candidate reopened
36 prior Event Mask witnesses.

The two full AXI2TLUL backpressure covers using `[->2]` and `[=2]`
reached sample 6 and replayed with all assumptions closed under a fixed
input schedule. All twelve input source files were byte-identical.


The unchanged asynchronous FIFO returned BOUNDED_INCOMPLETE at both 10
and 16 transitions under the 192 MiB cap. The one-run timings were
0.58 s and 13.42 s, with peak resident memory 20.20 MiB and 23.34 MiB.
All 25 source, assertion and manifest hashes matched the original cases.

##### Counted implication consequents

The Event Mask monitor tracks each triggered consequent as a set of live
alternatives. A successful alternative discharges that attempt. The
monitor reports a finite violation when its alternatives have all died.
It merges attempts with identical remaining alternatives because they
have the same future behaviour. Sampling holds monitor state between
events, and `disable iff` aborts open attempts. The monitor retains up to
256 distinct live sets and explores up to 2,048 predicate decision nodes
per property before issuing a source diagnostic.

The independent trace evaluator agreed on 335 assumption cases
with 67 covered, 92 rejected by the assumptions and 176 pending
assumption witnesses. All 243 available witnesses replayed. Another
50 paired assertion cases agreed in canonical and incremental bounded
model checking, including 28 counterexample replays across both modes.
The directed cases exercised gaps longer than 128 samples, both counted
implication operands and the count limit of 128. The 136-transition gap
cases each used three monitor state bits.

For a directed Property-Directed Reachability (PDR) safety case, the
source-backed verifier reopened the proof and the standalone Deletion
Resolution Asymmetric Tautology (DRAT) checker accepted initiation,
consecution and safety. A deliberately unsafe companion produced a
replayed counterexample. The candidate also reopened 36 legacy Event
Mask witnesses and the original AXI2TLUL stall cover.

The unchanged FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions
under a 192 MiB cap. Candidate one-run timings and peak working sets
were 0.828 s / 21.11 MiB and 32.187 s / 24.07 MiB. The prior build
reported 0.657 s / 21.36 MiB and 16.250 s / 24.22 MiB. All 25 input
hashes and both sets of encoding counters matched. These single runs
record observed timing variation without estimating a speed change.

##### First match with counted operands

In Event Mask, each invocation of a counted `first_match` body tracks its
own live alternatives and discards later endpoints once the earliest
endpoint is reached. Suffix terms begin at the selected endpoint.
Alternatives outside the `first_match` group remain active independently.
Equal live state sets can share one state bit. Module-scope named
sequences with zero parameters can be referenced from the same module.

The independent endpoint evaluator agreed on 423 cases across inline,
nested and named bodies. The runs produced 128 replayed witnesses,
including 47 with an open assumption. Seven paired canonical and
incremental assertion cases agreed, including six counterexample
replays across the two modes. The case where only a later endpoint
satisfied the suffix failed as expected. The 128-occurrence case replayed
with 129 monitor state bits. Separate named-child, standalone
single-occurrence and single-term named covers replayed. Four unsupported
inputs produced diagnostics for recursion, parameters, match items and
counted intersection. The candidate reopened 36 prior Event Mask
witnesses and the original AXI2TLUL stall cover.

The unchanged asynchronous FIFO reported `BOUNDED_INCOMPLETE` at 10 and
16 transitions under 192 MiB. One-run wall time and peak working set
were 0.750 s / 21.20 MiB and 26.032 s / 24.18 MiB, respectively. The
prior measured values were 0.828 s / 21.11 MiB and 32.187 s / 24.07 MiB.
All 25 input hashes and the encoding counts matched in both runs.

##### Pairing and interval operators on counted operands

Event Mask preserves each attempted start while matching `and`,
`intersect`, `within` and `throughout` on counted operands. A shorter
`and` match remains eligible for a later endpoint from the same start.
`intersect` requires both operands to end on the same sample. `within`
can start a fresh inner match on each sample of the outer interval.
`throughout` checks every sample in its interval, including gaps.
A nested `first_match` discards later endpoints for its own invocation.

The independent evaluator agreed on 427 cover queries and replayed
68 cover witnesses. It included a trace with coincident endpoints from
different starts that must not match `intersect`. Eleven directed
assumption cases exercised completed, rejected and pending matches.
Seven paired assertion cases agreed across canonical and incremental
bounded model checking, with eight counterexample replays. A
136-transition `throughout` and `intersect` composition replayed with
five monitor state bits. A Property-Directed Reachability (PDR) safety
case produced a revalidated proof with all three standalone Deletion
Resolution Asymmetric Tautology (DRAT) checks accepted. Its unsafe
companion produced a replayed counterexample.

The 423 earlier first-match queries still agreed with their oracle.
The candidate reopened all 36 legacy Event Mask witnesses and the
original AXI2TLUL stall cover. The unchanged asynchronous FIFO
returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions with a 192 MiB
cap. Candidate wall time and peak working set were 0.906 s / 21.16 MiB
and 20.313 s / 24.40 MiB. The corresponding prior single-run numbers
were 0.750 s / 21.20 MiB and 26.032 s / 24.18 MiB. All 25 input
hashes and both sets of SAT encoding counters matched.

#### Event Mask module assertion defaults

The frontend resolves module `default clocking` and `default disable iff`
after parsing the module, including forward references to a named clocking
block. Inline and named properties use explicit clocking and disable
conditions first. Generated checks inherit module defaults, and each
instantiated child uses its own module's defaults. Clocking items and skews
remain outside the supported syntax.

A direct trace evaluator matched all 72 clock/reset checks and 30
source-backed witness replays. It covered explicit overrides, forward
declarations, generated checks, module boundaries, asynchronous
`disable iff` between clock edges, and two-sample `$past` on the inferred
falling edge. The five invalid declaration cases emitted source
diagnostics. The candidate also reopened 36 existing Event Mask witnesses.
The verified published full-bridge stall cover uses the original
AXI2TLUL RTL and manifest.

#### Event Mask gated sampled history

Scalar Event Mask checks can use `$past(value, N, gate)`. Each data
stage advances on a gated sampling edge and otherwise holds its value.
A separate zero-initialized pipeline records which stages are ready.
The same preponed gate controls data and readiness. The first observed
value remains unavailable until the requested number of prior enabled
samples exists. Covers require readiness, and assert and assume
obligations start once the relevant history is ready.

An independent trace evaluator matched 320 comparisons with 41 cover
witness replays across parent and child modules, both clock edges,
multi-bit data, sparse enables and reset. All twelve canonical and
incremental assertion runs matched expectations, including two replayed
counterexamples after history became ready. A separate assumption check verified
that the constraint starts applying only after history is ready. The startup and dual-gate
checks matched before and after readiness, and the 128-sample case
produced a replayed witness. Five unsupported inputs emitted diagnostics.

The candidate reopened 36 prior Event Mask witnesses and replayed the
original AXI2TLUL stall cover. The unchanged FIFO fixture returned
BOUNDED_INCOMPLETE at both 10 and 16 transitions under a 192 MiB limit.
The 25 original input hashes matched. One-run wall time and peak
resident results were 0.89 s / 21.28 MiB and 35.13 s / 24.39 MiB,
respectively. The incremental encoding counters matched the previous
qualification at both bounds. Timing of individual runs is not a
performance regression gate.

This qualification originally covered single-sample checks. The
temporal extension below adds dynamic readiness at each sequence sample.
The nested-history extension below adds independently clocked value and gate operands.

##### Explicit clock for scalar sampled history

Event Mask can bind a scalar `$past` data and readiness pipeline to its
own named one-bit sampling clock, including a clock used only in that
expression. The edge and gate select eligible samples. A check reads
the pre-update history when its evaluation edge coincides with a sampling
edge. The binding follows child port mappings and generated clock aliases.

The independent evaluator agreed on all 245 comparisons across 35 traces
and seven cover checks. It modeled separate host and sample edges, default
arguments, sparse enable, abort, coincident edges and startup. Q3AFORMAL
revalidated 103 cover witnesses and two assertion counterexamples from
12 canonical and incremental assertion runs. Two more cases exercised
the free event mask without edge-to-level conversion. Four directed
assumption cases checked the readiness boundary with three witness replays.
Five out-of-scope inputs were rejected. The build reopened 36 prior Event Mask witnesses
and revalidated the original AXI2TLUL stall cover.

The asynchronous FIFO fixture retained all 25 input hashes. Incremental
bounded model checking reported `BOUNDED_INCOMPLETE` in both candidate
runs. The configured memory limit was 192 MiB. The comparison uses one run
per build and bound. The two builds encoded identical SAT variable and
clause counts.

| Transitions | Prior wall time / peak working set | Candidate wall time / peak working set |
| ---: | ---: | ---: |
| 10 | 0.687 s / 21.23 MiB | 0.875 s / 21.12 MiB |
| 16 | 23.235 s / 24.46 MiB | 26.203 s / 24.48 MiB |

##### Gated history in temporal operands

Event Mask tests readiness at the sample where a live sequence path reads
the history, including delayed consequents, counted repetition and nested
sequence alternatives. The property and sampling clocks can differ.
If a live attempt reads unavailable history, the profile cancels that
attempt and records the missing coverage for bounded checking. A later
attempt can still produce a violation. A disable event clears the
guarded attempt state and its pending flag without resetting the
sampled-value pipeline. This uses the Event Mask guarded startup policy.
An unbounded safety proof covers the eligible attempts.

The trace oracle agreed on 200 assumption queries and 50 cover queries.
It revalidated 70 closed-assumption witnesses, 88 witnesses with
pending assumptions and four direct cover witnesses. Eleven pairs
of canonical and incremental assertion runs agreed and produced ten
replayed counterexamples. The scalar explicit-clock oracle still
matched 245 queries. The Event Mask safety proof revalidated and the
standalone checker accepted its three DRAT obligations. An unsafe
companion returned a replayed failure once the required history was
available. All 36 legacy Event Mask witnesses and the original
AXI2TLUL stall cover reopened.

The 427 earlier counted-composition cover queries still matched their
oracle. A separate assertion without implication produced incomplete
bounded coverage when history was absent, while its deliberate mutation
failed after the sample became available and replayed. The original
asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions
under 192 MiB. The prior single-run timings and peak working sets were
0.906 s / 21.16 MiB and 20.313 s / 24.40 MiB. This build recorded
0.860 s / 21.27 MiB and 17.000 s / 24.12 MiB. All 25 input hashes and the
SAT encoding counters matched.

##### Nested sampled history in values and gates

Nested calls sample each stage on that call's explicit or inferred event.
A known true outer gate advances its position even when the inner value
is unavailable. The new position carries that unavailability. An
unavailable gate invalidates the positions that may have shifted.
Known eligible samples then refill the history. All simultaneous
updates read the pre-update snapshots of the nested histories.

The independent trace evaluator agreed on 400 queries over eight
properties, with 110 witness replays. It covered gated and ungated
nesting, three clock domains, rising and falling sample edges, packed
data, and history across assertion abort. Eight pairs of temporal
assertion runs agreed in canonical and incremental bounded checking
and replayed eight counterexamples across both modes. The previous 250
temporal history queries retained their verdicts. The equivalence of
two nested one-sample calls and a single two-sample call on the same
gated clock was proven. The source-backed verifier and three standalone
DRAT checks accepted the proof. The deliberate inequality produced
a replayed failure after the history was ready.

The build reopened 36 older Event Mask witnesses and the original
AXI2TLUL stall cover.

The unchanged asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and
16 transitions with a 192 MiB cap. This build's single-run wall time and
peak working set were 0.750 s / 21.40 MiB and 23.234 s / 24.40 MiB.
The prior build measured 0.860 s / 21.27 MiB and 17.000 s / 24.12 MiB.
All 25 input hashes and the SAT encoding counters matched.

##### Sampled disable conditions

The Event Mask synthesis development profile recognizes `$sampled(expr)`
inside assertion operands and explicit or default disable conditions.
The guard reads pre-update state and pre-edge clock levels inside
`$sampled`. A mixed guard retains observed input semantics outside it.
An unsampled disable expression that reads RTL state still receives the
post-update scheduling diagnostic. The monitor evaluates disable on
each global event step, so a sampled guard can abort an active attempt
between property clock edges.

The prior build rejected the fixture. The new build matched 315 independent
trace queries over nine properties, including same-step state changes,
clock-level comparisons, abort between clock edges and a generated default
that uses a combinational alias. It replayed 148 trace witnesses.
Canonical and incremental verdicts matched in all 36 paired cases, with
56 additional witness replays. Three deliberate invalid inputs were
rejected. The explicit sampling clock oracle still matched 245
comparisons and 12 assertion searches. The candidate reopened 36 prior
Event Mask witnesses and the original AXI2TLUL stall cover.

Incremental checking of the unchanged asynchronous FIFO completed at 10
and 16 transitions with `BOUNDED_INCOMPLETE` under the 192 MiB limit.
One-run wall time and peak working set were 0.657 s / 21.36 MiB and
16.250 s / 24.22 MiB, respectively. The 25 input hashes and the SAT
encoding counters matched the explicit-clock build at both bounds.

#### Event Mask scoped assertion defaults in generate blocks

Generate blocks can declare local default clocking and disable conditions.
Defaults inherit into nested blocks. Explicit property settings take
precedence. A named default clock refers to the block visible at the
declaration. The elaborator records which active generate instance owns
a default, so a nested assertion uses the original clock and disable
bindings even when a nested scope shadows their names. Generate-loop
indices and local constants remain those of the owning instance.

The independent trace evaluator matched 72 scope and timing checks and
49 source-backed witness replays. It checked forward declarations,
a clocking name shadowed in a nested scope, shadowed clock and reset
values, explicit overrides, conditional branches, genvar iteration
bindings and a disable between sampling edges. Four negative checks
verified duplicate-default and out-of-scope diagnostics. Clocking
block items and skews remain outside the supported syntax. The final
build reopened 36 prior Event Mask witnesses. The original AXI2TLUL stall cover
replayed successfully. The unchanged FIFO returned BOUNDED_INCOMPLETE
at both 10 and 16 transitions under the 192 MiB cap. All 25 input hashes
matched the original fixture.

### M2.3 Explicit clock handoff in Event Mask

An explicit consequent event selects the destination domain for
implication, local delays and inferred history. Overlap uses the
nearest destination edge including a coincident edge. Nonoverlap
waits for a strictly later edge. The same handoff rules apply to the
supported `##0` and `##1` cross-clock cover concatenations.
A waiting bit represents all source endpoints that launch identical
consequents on the same destination edge. An asynchronous disable
aborts pending attempts. The witness reports the destination domain and
its sample index. This qualification covers one handoff without
per-attempt local capture.

The independent trace evaluator agreed on 693 queries across 11
properties and revalidated 112 cover witnesses. It exercised coincident
edges, independent edges, falling destinations, an inverted clock
alias, child-module clock binding, destination history, counted
consequents and abort between domains. Four pairs of canonical and
incremental assertion cases agreed. Six directed assumption cases
covered pending, completed and rejected handoffs. A wait of 135
transitions replayed at destination sample zero with one monitor state
bit. Four syntax controls replayed and six invalid or out-of-scope
constructs emitted source diagnostics.

A Property-Directed Reachability (PDR) safety proof revalidated and
all three standalone Deletion Resolution Asymmetric Tautology (DRAT)
checks accepted it. The unsafe companion replayed on the destination
edge. The 400 nested-history regression queries retained their
verdicts. All 36 legacy Event Mask witnesses and the original
AXI2TLUL stall cover reopened.

The original FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions
with a 192 MiB cap. The candidate's single-run wall time and peak
working set were 1.562 s / 21.34 MiB and 29.578 s / 24.48 MiB.
The earlier build recorded 0.750 s / 21.40 MiB and 23.234 s / 24.40 MiB.
All 25 input hashes and the SAT encoding counters matched.

#### Multiple handoffs in one consequent or cover

A consequent or cover can traverse a chain of clocked segments joined
by `##0` and `##1`. Each live sequence cursor advances only on its
segment's event. At a boundary it can consume a coincident destination
event for `##0`. For `##1` it enters the destination segment on a later
global step. The matcher keeps the alternatives of each launched
obligation correlated across segments. A finite failure requires
that no alternative of that obligation can still match. An explicit
`first_match` discards later endpoints in its own operand. The
schedule records a multi-stage assertion counterexample by global
step, with the physical edge indices preserved.

The independent evaluator agreed on 630 queries across 10 properties
and replayed 127 witnesses. The cases included four domains, a return
to the source clock, falling edges, inverted aliases, destination
history, reset between edges and child-module clock binding. Six
directed assumption cases checked alternative retention, first-match
pruning and missing destination edges. Three pairs of assertion runs
agreed in canonical and incremental bounded checking, including
failures before and after a later handoff. A 149-transition witness
used three monitor state bits and replayed on the final clock at
sample one. A safety proof revalidated and the standalone DRAT checker
accepted all three obligations. The 693 earlier single-handoff queries
still agreed with their oracle. All 36 pre-handoff Event Mask witnesses
and the original AXI2TLUL stall cover reopened.

The unchanged FIFO stayed `BOUNDED_INCOMPLETE` under 192 MiB at both
bounds. The 10-transition run took 1.703 s and peaked at 21.16 MiB.
The 16-transition run took 37.312 s and peaked at 24.54 MiB. All
25 input hashes and the SAT encoding counters matched the previous
build. These runs shared the host with trace qualification.

#### Handoffs in antecedents and standalone obligations

An antecedent can traverse explicit clocked segments and emit each
endpoint as a separate implication obligation. A parenthesized
antecedent keeps its inner clock change inside the parentheses.
An unparenthesized final clock change flows to an otherwise unclocked
consequent. A consequent can also begin on an inherited clock and
change clocks in a later segment. Standalone assertions and assumptions
with linear clock handoffs use the same per-attempt matcher. A waiting
attempt contributes to the bounded pending result.

The independent trace evaluator agreed on 670 queries across 10
properties, with 134 replayed witnesses. It checked implicit clock
flow with and without parentheses, history on the inherited clock,
multiple antecedent endpoints and clock changes on both sides.
Ten directed assumption cases covered the universal obligation across
antecedent endpoints, the pruning effect of `first_match`, standalone
assumptions, and abort while pending. Three paired assertion cases
agreed in canonical and incremental search, with four counterexample
replays. A standalone multi-clock safety case revalidated from source
and passed all three standalone DRAT checks.

The 630 earlier clock-chain queries retained their results. The build
reopened the 36 legacy Event Mask witnesses and the original AXI2TLUL
stall cover. The unchanged asynchronous FIFO returned
`BOUNDED_INCOMPLETE` at 10 and 16 transitions under 192 MiB.
The candidate measured 1.421 s / 21.31 MiB and 39.719 s / 24.29 MiB
during concurrent trace qualification. The prior run measured
1.703 s / 21.16 MiB and 37.312 s / 24.54 MiB. All 25 input hashes and
both sets of SAT encoding counters matched.

#### Clock scope in named and parenthesized sequences

Event Mask preserves the caller's clock for the continuation after a
parameterless named sequence or a parenthesized linear subchain. The
subchain retains its explicit clock transitions and inherits its entry
clock from the reference when it has no explicit leading clock. A true
cross-clock sequence concatenation uses `##0` or `##1`. Per-attempt
local variables and match-item assignments remain outside this slice.

An independent trace evaluator agreed on 567 queries across nine
properties. All 111 cover witnesses replayed on the expected final
clock. The 670 earlier source-chain comparisons still agreed, with
134 replayed witnesses. Three paired canonical and incremental cases
agreed, a clock-scope equivalence proof revalidated from source, and
three invalid compositions produced source diagnostics. The legacy
Event Mask witnesses and original AXI2TLUL stall cover also reopened.

The asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16
transitions with the 192 MiB search limit. The candidate measured
1.688 s / 20.28 MiB and 24.609 s / 23.56 MiB during concurrent trace
qualification. The preceding build measured 1.421 s / 21.31 MiB
and 39.719 s / 24.29 MiB. All 25 input hashes and both sets of SAT
encoding counters matched. These individual measurements do not
establish a speedup.

#### Assertion-local variable syntax

The Event Mask frontend retains packed local types and initializer
spans with their property or sequence declaration. It accepts
whole-variable assignments as match items in parenthesized sequences
and `first_match`. Attempt-local transition state remains open.
Lowering reports the source location and identifies the missing
monitor support.

Capture storage must carry the values that each live attempt can
read. Attempts sharing a sequence position and endpoint can still
produce different consequent obligations when their captured values
differ. A bounded window can reuse storage after an attempt matches,
fails, or is aborted. A thread waiting for a destination edge keeps
its capture until that edge or an abort.

A trace oracle evaluates a bounded response against the data sampled
at each trigger. An independent streaming evaluator agreed with that
oracle on all 32,768 three-sample Boolean traces. The directed cases
exercise simultaneous outstanding attempts with different data, abort
during the response interval, and two distinct captures on the same
earliest `first_match` endpoint. These checks establish expected
results for monitor qualification. [IEEE 1800-2017, §16.10](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=419)

The Windows development build reported source-located diagnostics
for four capture probes and matched the existing wrapped
concatenation cover. Clock-scope and source-chain regressions agreed
on all 1,237 queries and replayed 245 witnesses. The directed
multi-clock equivalence proof was revalidated from source and its
three DRAT obligations passed the standalone checker.

Under the 192 MiB search limit, the asynchronous FIFO again returned
`BOUNDED_INCOMPLETE` at both depths. The build measured 1.063 s /
20.30 MiB at 10 transitions and 32.687 s / 23.75 MiB at 16 during
parallel regression. All 25 input hashes and both SAT encoding
counter sets matched the preceding build.

#### Capture in single-clock properties and sequences

The Event Mask development engine now lowers packed locals and
whole-variable match item assignments in named single-clock properties.
A declaration initializer samples at attempt start. A match item
updates the local at that term's endpoint. A read uses the captured
value at the age of its own path, so overlapping attempts can hold
different payloads. Shared history chains store values with the same
expression and sampling edge. The monitor's existing abort logic
removes the corresponding attempt on `disable iff`.

This implementation accepts a fixed antecedent endpoint, finite
linear terms, ranged or disjunctive consequents, a `first_match`
term with a single endpoint and direct named sequence checks.
Assignments use the declared packed width and signedness.
Capture through multi-clock paths, competing `first_match` endpoints
and compound calls to a named capturing sequence remain open.

Seven source properties agreed with the independent trace evaluator
on 504 queries. All 121 cover witnesses replayed. Directed checks
proved capture against a one-stage register with a deliberately
wider input, accepted three independent DRAT obligations, replayed
two counterexamples in canonical and incremental search, and
confirmed that the same capture works as an assumption. The
previous 1,237 clock queries retained their verdicts and 245
witnesses. A variable read before assignment, a write to RTL, a
variable antecedent endpoint and excessive expansion each produced
a source-located diagnostic.

The unchanged asynchronous FIFO again returned `BOUNDED_INCOMPLETE`
at both bounds under 192 MiB. Concurrent regression measured
1.500 s / 20.30 MiB at 10 transitions and 35.187 s / 23.95 MiB at 16
transitions. Twenty-five input hashes and both SAT encoding counter
sets matched the preceding build.

#### Capture at competing finite endpoints

The single-clock capture compiler retains independent local values
for finite antecedent paths. The existing first-match guard discards
paths ending after the first matching sample and keeps every tied
path. An implication launches each selected consequent with the
local values of its own antecedent. Assertions and assumptions
require every obligation to pass. A cover can use any matching
obligation. The compiler reuses the finite sequence automaton for
each path and shares sampled expressions within a monitor.
[IEEE 1800-2017, §16.9.8](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=409)

Ten source properties agreed with the independent trace evaluator
on 720 queries and replayed all 166 cover witnesses. On the directed
suite, tied payloads of zero and one produced an assertion
counterexample from the zero path and a cover from the one path.
A later endpoint failed when all endpoints were checked and was
pruned by `first_match`. Both search modes agreed and replayed all
six outcomes. The pruned case proved with PDR and revalidated from
source. Its three DRAT obligations passed the standalone checker.
An assumption accepted the compatible single path and excluded a
trace with a contradictory tied path. All 1,237 clock regressions
and 245 witness replays passed.

The asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16
transitions with the 192 MiB search limit. Concurrent qualification
measured 1.125 s / 20.37 MiB and 34.516 s / 23.84 MiB. The 25 input
hashes, verdicts and SAT encoding counters matched the preceding
build. Capture across clock handoffs and scoped calls to named
capturing sequences within compound expressions remain open.

#### Capture in nested named sequence calls

A parameterless named sequence with locals can now appear in a
finite compound property on the same clock edge. Its initializer
runs at the sample where the call starts. The called sequence uses
its own declarations and the module scope. A match item attached
outside the call can update the caller's locals at the call's
endpoint. Repeated calls and calls inside `first_match` preserve
their independent start samples and lexical scope.
[IEEE 1800-2017, §16.10](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=414)

The independent trace evaluator agreed on 552 queries across six
properties and replayed 129 cover witnesses. The cases covered
an alias chain, two calls to the same sequence, an inherited
negedge, caller and callee locals with the same name, a caller
match item after a call, and a call under `first_match`. PDR
proved a named register-capture sequence and revalidated it
against the source. The standalone DRAT checker accepted all
three obligations. Canonical and incremental BMC replayed the
deliberately corrupted capture. The negative cases diagnosed
recursion, a cross-clock call, a read before assignment and a
read of a callee local outside its scope.

The 720 prior capture queries and 1,237 clock queries retained
their verdicts. All 411 corresponding witnesses replayed. The
asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16
transitions under 192 MiB. Concurrent qualification measured
1.078 s / 20.57 MiB and 35.515 s / 24.18 MiB. The 25 input hashes
and SAT encoding counters matched the preceding build. Multi-clock
capture and local variable formal arguments remain open.

#### Read-only capture across one clock handoff

Event Mask supports assertion and cover implications with one fixed
source path and an explicit destination clock event. The source
captures remain available while the selected attempt waits for the
destination. Overlap can forward the sampled value on a coincident
edge. Nonoverlap waits for the first strictly later destination edge.
The existing disable condition aborts the handoff between edges.

The monitor adds a free selection input for the launch. An assertion
proof ranges over every possible selection, so any failing source
attempt can supply a counterexample. A cover can select any successful
attempt. The model stores one copy of each referenced payload and a
selection bit. It uses the same amount of payload storage when several
source launches wait for the same edge. A witness can select an
older or newer pending capture, and replay checks that capture. Assumptions with such
captures need universal tracking, and the current profile diagnoses
them at the source. The same diagnostic boundary applies when the
source branches or a destination match item overwrites a capture.

Five source properties agreed with the independent trace evaluator
on 360 queries and replayed 149 witnesses. Directed traces included
two pending source values before one destination edge, coincident
edges, abort between edges and an aliased destination clock. Both
search modes replayed a deliberately failing assertion and a 64-bit
payload cover. PDR revalidated the positive proof from source, and
the standalone checker accepted all three DRAT obligations. A signed
capture matched a negative comparison and rejected a positive one.

The build retained the previous 2,509 regression verdicts and
replayed all 540 witnesses. The unchanged asynchronous FIFO ran
under 192 MiB and returned `BOUNDED_INCOMPLETE` at 10 and 16
transitions. During concurrent qualification it measured 1.890 s /
20.36 MiB and 37.969 s / 24.35 MiB. All 25 input hashes and both
SAT encoding counter sets matched the preceding build.

#### Branching antecedents and capture through successive destination clocks

Event Mask evaluates finite antecedent alternatives on their source
edge, including ties at the earliest `first_match` endpoint. A free
branch selector identifies the matching path and a balanced
multiplexer forwards that path's local values. The monitor stores
one copy of the selected payload even when the number of source
paths grows. Each destination stage reads the same selected values.
Transitions through explicitly named destination clocks use `##0`
for coincident or later edges and `##1` for strictly later edges.
Delay on a repeated annotation of the same edge uses that clock's
ordinary sample count.

Five properties agreed with an independent trace evaluator on 480
queries, including overlapping branches, tied captures, a return
to the source clock on its opposite edge, and successive
destination clocks. All 198 cover witnesses replayed. In directed
tests, the failing tied capture violated the assertion and the
successful tie produced a cover. Canonical and incremental search
replayed both outcomes. A proof that excluded the later competing
capture revalidated from source. The standalone DRAT checker
accepted all three obligations. Illegal handoff delay and a read
without an assignment on every path each produced a source
diagnostic.

The previous 2,869 queries and 689 witness replays retained their
results. FIFO returned `BOUNDED_INCOMPLETE` at both bounds under
192 MiB. Measured at 10 and 16 transitions during concurrent
qualification, the preceding build used 1.890 s / 20.36 MiB and
37.969 s / 24.35 MiB. This build used 1.610 s / 20.61 MiB and
46.422 s / 24.02 MiB. All 25 input hashes and both SAT encoding
counter sets matched. These are individual timings with concurrent
test workloads.

Cross-clock capture in assumptions, clock changes inside a capturing
antecedent, and match items that update captures in the destination
remain open.

#### Universal capture assumptions across destination clocks

The assumption monitor evaluates each feasible captured value on
the source edge and keeps a destination obligation for that value.
Launches carrying the same payload can share a pending obligation
at the same point in the sequence. Distinct values each receive
their own check even if their first destination edge coincides.
The monitor uses the property disable condition to abort pending
obligations between clock edges.

The development profile enumerates up to 64 payload values. It
counts the combined declared widths of the captured variables read
by the consequent and reports a source diagnostic above six bits.
This limit bounds the size of the exact universal monitor. The
assertion and cover monitor retains its symbolic launch selection.

An independent trace evaluator agreed on 295 queries across five
properties. The tool replayed 91 closed witnesses and 63 witnesses
with a pending assumption. It rejected 141 incompatible patterns,
including a trace where a reply satisfied one pending payload
and violated another. A property implied by a three-clock
assumption passed PDR, source revalidation and three standalone
DRAT checks. Canonical and incremental BMC returned the same
bounded result. Directed tests exercised the six-bit boundary
with compatible and incompatible patterns and verified the
diagnostic at seven bits.

The final build retained 3,349 earlier verdicts and 887 witness
replays. FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16
transitions under 192 MiB. Concurrent qualification measured
1.953 s / 20.41 MiB and 40.968 s / 23.95 MiB. All 25 input hashes
and the SAT encoding counters matched the preceding build.
Broader payload handling, clock changes within a capturing
antecedent, and updates in a destination match item remain open.

#### Projecting observed bits of a wide capture

The cross-clock assumption monitor builds its payload from the
union of the bits used by the destination. A static select uses
the frontend's normalized bit offset. When different selects
overlap, each shared bit occupies one position in the projected
payload. The monitor packs those positions once per source path
and tracks all possible projected values. A whole-local read
continues to include every bit of that local. This preserves
the six-observed-bit limit while admitting wider declarations.

An independent evaluator agreed on 375 fixed input schedules
across five properties with 64-bit locals. Replay validated 172
closed witnesses and 59 with an open assumption. The tool rejected
144 patterns that violated an assumption. The cases included
ascending indices, noncontiguous and overlapping slices, multiple
captured fields, source history, a third clock, and tied captures
that differed only outside the observed bits. A 64-bit assumption
implied a matching assertion in PDR, revalidated from source, and
passed all three standalone DRAT obligations. Seven distinct
observed bits produced a source-located diagnostic.

The build retained 3,644 earlier query results and 1,041 witness
replays. FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16
transitions under 192 MiB. Concurrent qualification measured
2.187 s / 20.30 MiB and 41.812 s / 24.16 MiB. All 25 input hashes
and both SAT encoding counter sets matched the preceding build.

#### Updating captured variables in the final destination stage

A whole-variable match item can update a captured value on the final
destination clock. Terms at the same sample see the new value.
Later terms read it at the age of the active match path. The
monitor shares a history chain when the value expression and
sampling edge agree. The property disable condition aborts the
attempt and clears the generated state between edges. The same
semantics apply to assertion, cover and supported assumptions.

The reference evaluator agreed on 552 queries and replayed 198
cover witnesses. The cases exercised overlapping source payloads,
coincident edges, a falling final clock, ranged delays,
`first_match`, and ordered writes within one sample. A separate
signed case verified negative and positive comparisons after the
update. PDR proved an invariant relating two independently
updated captures across three clocks. Source revalidation and all
three standalone DRAT obligations passed. Canonical and
incremental BMC replayed a deliberately failing variant.
Assumption tests distinguished a consistent reply, a reply
that violates one of two pending values, an aborted earlier
attempt, and a witness with a pending assumption.

All 4,019 earlier verdicts and 1,272 witness replays passed.
FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions
under 192 MiB. Concurrent qualification measured
1.844 s / 20.96 MiB and 49.344 s / 23.96 MiB. The 25 input hashes
and both SAT encoding counter sets matched the preceding build.

A write before a further clock handoff produces a source
diagnostic. Moving updated state across later handoffs and
clock changes inside a capturing antecedent remain open.

#### Transferring updated captures between destination stages

An assertion or cover can now update a capture before another
destination clock handoff. Each intermediate stage has one fixed
match path. On a successful endpoint the monitor stores the
updated value and starts the next stage. A coincident `##0` edge
can read the value forwarded at that endpoint. A `##1` handoff
waits for the first strictly later destination edge. The history
for each update uses the edge of the stage that produced it.
An assertion checks intermediate violations as they occur.

The independent evaluator agreed on 516 schedules and all 194
cover witnesses replayed. Tests exercised consecutive updates
across clock domains, capture of an earlier sample within a
stage, reset between stages, tied source captures, and a
branching final stage. A four-clock PDR proof revalidated from
source and passed all three standalone DRAT checks. Canonical
and incremental BMC replayed a final-stage violation. A separate
case replayed an intermediate violation with the final clock
edge excluded by an assumption.

Assumptions with transported updates and assertions with
branching intermediate stages produced source diagnostics.
These cases and clock changes in a capturing antecedent
remain open.

The exact build retained 4,571 earlier verdicts and all 1,470
witness replays. FIFO returned `BOUNDED_INCOMPLETE` at 10 and
16 transitions under 192 MiB. With other regressions running, it
used 1.938 s / 20.85 MiB and 52.360 s / 24.50 MiB. All 25 input
hashes and the SAT encoding counters matched the preceding build.

#### Universal assumptions with updates across destination stages

The Event Mask assumption monitor now tracks all captured values
when match items update them before a later clock transfer.
Each intermediate destination stage has one fixed path.
Backward analysis identifies the captured bits needed at each
stage. At a matching endpoint an update forms the next payload
from the carried bits and the newly sampled values. Distinct
values retain separate obligations. Equal values entering the
same stage can share an obligation because they have identical
continuations. The six-bit limit applies per stage.

An independent evaluator agreed on 395 schedules across five
properties. Replay confirmed 188 closed witnesses and 59 with
an open assumption. The tool rejected 148 incompatible schedules.
The tests exercised coincident edges, consecutive updates,
retained values, abort between clocks, tied values that converge
after an update, and values that still disagree. A four-clock
PDR proof revalidated from source and passed three standalone
DRAT checks. A directed case used three separate three-bit values
over successive stages. A seven-bit stage returned a source
diagnostic. The current build reopened 154 pre-existing
assumption bundles directly.

The exact build retained 5,087 prior query results and 1,664
witness replays. FIFO returned `BOUNDED_INCOMPLETE` at 10 and
16 transitions under 192 MiB. Concurrent qualification measured
1.954 s / 20.95 MiB and 51.344 s / 24.05 MiB. The 25 input hashes
and SAT encoding counters matched the preceding build.

Updates at branching intermediate stages, clock changes in a
capturing antecedent, and assumptions with more than six live
bits at a stage remain open.

### Formal restrictions in source

The frontend accepts concurrent `restrict property` declarations and preserves their labels and source locations. It lowers them through the assumption path and checks the required semicolon before processing any action block. [IEEE 1800-2017, §16.14.4](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=461)

- On the product source build, both the restriction and its equivalent assumption yielded `PROVEN`. Removing the constraint produced a revalidated `BOUNDED_FAIL`. Contradictory restrictions returned `INCONSISTENT_MODEL_OR_ASSUMPTIONS`.
- Event Mask proved a target constrained by a bound restriction and an active generate restriction with inherited clock and disable defaults. Independent DRAT validation passed for initiation, consecution, and safety in both tested profiles. Four input pattern probes checked scope and disable behavior. The two reachable patterns revalidated.
- An independent trace evaluator agreed on all 395 checks after replacing the temporal assumption with `restrict property` in the capture transfer suite. The results were 188 covered, 59 pending assumptions, and 148 pattern misses.
- The unchanged asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions under the 192 MiB limit. Peak working sets were 20.43 and 23.57 MiB. SAT variables and clauses matched the preceding build at both depths.

### Negation of finite strong sequences in Event Mask

The development frontend accepts top-level `not strong(sequence)` with a single sampling clock and a finite sample offset of at most 128. An assertion or restriction detects a positive match as a violation. A cover detects a conclusive miss. The monitor stops tracking the alternatives of an attempt at its first match and keeps still-viable attempts pending at the bound. Existing `disable iff` handling aborts attempts between edges. General property negation, weak sequence negation, cross-clock operands, and occurrence repetition in this form remain open. [IEEE 1800-2017, §16.12.3](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=426)

- An independent trace evaluator matched all 450 comparisons across scalar and ranged operands, `first_match`, `and`, and `intersect`. All 338 covered traces revalidated. The other 112 traces had no matching cover witness.
- A directed assertion yielded a replayed `FAIL`. A PDR proof under a temporal assumption returned `PROVEN`. Source-based revalidation and the standalone DRAT checker accepted initiation, consecution, and safety. Restriction probes covered a forbidden match, a conclusive miss, a pending assumption, and reset abort. Four out-of-scope probes returned rejection.
- The antecedent clock-chain regression matched all 670 comparisons and replayed 134 witnesses. The product and Event Mask restriction cases passed again, including scope and action-block diagnostics.
- The original asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions under the 192 MiB search limit. The candidate measured 0.891 s / 20.44 MiB and 29.875 s / 23.52 MiB. All 25 RTL, assertion, and manifest hashes matched the reference and SAT variable and clause counts were identical at both depths.

### Negated strong sequence as an implication consequent

Event Mask also accepts `not strong(sequence)` on the right of `|->` and `|=>`. It uses the same sequence matcher and launches an obligation at every antecedent endpoint. An overlapped launch starts on the endpoint sample. A nonoverlapped launch starts at the next edge. Implication cover requires a trigger and a conclusive miss of the negated operand. Cross-clock implications and local capture with this consequent remain open.

- The independent trace evaluator matched 400 comparisons for the two implication forms and multi-endpoint antecedents. All 208 covered cases replayed. The remaining 192 cases had no matching witness. A separate boundary suite confirmed a forbidden match, a completed miss, a pending assumption and a reset abort.
- The standalone 450-comparison negation suite and the product and Event Mask restriction suites passed again. A new assertion failure replayed and the constrained PDR proof passed source revalidation and standalone DRAT checks for all three obligations.
- The asynchronous FIFO retained the same results and SAT encoding counts under a 192 MiB limit. The 10-transition run used 1.203 s and 20.34 MiB. The 16-transition run used 31.843 s and 23.98 MiB. Timings were sampled during parallel regression. All 25 input hashes matched the reference.

### Conditional properties in Event Mask

A conditional property selects its branch at the start of each attempt. The selected branch shares the sequence matcher with ordinary assertions, covers, and restrictions. The frontend preserves nearest-else binding and the branch monitor carries the selection through temporal operators. A false condition with no alternative creates no cover hit and leaves no pending branch. This development slice covers single-clock properties with current-sample selectors. Selectors using `$past`, local captures, and branches that change clocks remain open. [IEEE 1800-2017, §16.12.6](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=426)

- The independent trace model agreed on 498 comparisons across six forms. It found 249 hits whose witnesses all revalidated. The remaining 249 queries returned `PATTERN_MISS`. Cases exercised nested conditionals, a packed selector, both temporal branches, branch implication and negation, and a conditional consequent.
- The standalone DRAT checker accepted initiation, consecution, and safety for the constrained PDR proof. Its source certificate revalidated. An unconstrained directed failure replayed. Five assumption probes exercised mismatch, match, no alternative, reset abort, and an open boundary. Three probes rejected an unsupported history selector, clock change, and excessive sample offset.
- The 400-case negated-consequent suite still passed and revalidated its 208 witnesses on the final build.

- The unchanged asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions within 192 MiB. The final build used 1.297 s / 20.39 MiB and 29.531 s / 23.46 MiB while running in parallel with regression. All 25 input hashes and both SAT encoding counts matched the reference.

### Sampled history in conditional selectors

Selectors support deep, gated, nested, and explicitly clocked `$past`. The launch sample uses history from before that sample's updates. If history is unavailable, neither branch starts and the monitor records an unchecked interval. Existing `disable iff` clears that interval without stopping sampled-history capture.

- An independent clock-event and history model matched 456 source queries. All 129 covered traces revalidated. The older 400-query nested-history and 498-query conditional suites passed again.
- The constrained assertion proved and the source verifier and standalone DRAT checker accepted its three obligations. A counterexample replayed. A separate assertion reported `BOUNDED_INCOMPLETE` when its nested selector never acquired eligible history. Five pattern probes covered readiness, an unfinished assumption, incompatibility, and reset.
- The asynchronous FIFO remained `BOUNDED_INCOMPLETE` at 10 and 16 transitions, at 1.110 s / 20.25 MiB and 31.781 s / 23.86 MiB. Both runs stayed below the 192 MiB limit.

### Logical implication between finite sequences

The Event Mask development frontend accepts `implies` with two finite single-clock sequence operands, including within a conditional branch. Two operand matchers advance from the same attempt start. Their first successful endpoints are retained independently. For assertion or restriction violations the monitor requires a left match and a conclusive right miss. For cover the monitor requires both matches. Neither decision combines endpoints from different attempts. Arbitrary property operands and mixed sequential implication forms remain open. [IEEE 1800-2017, §§16.12.8 and 16.14.8](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=430)

- The independent trace evaluator matched all 560 comparisons. The cover suite returned 74 replayed hits and 386 misses. The restriction suite accepted 91 patterns and rejected the nine patterns with independently predicted violations. Additional probes exercised stale clocks at the boundary, reset abort, vacuity, and unsupported operands.
- A failure witness replayed. The PDR proof used separate antecedent- and next-sample assumptions to establish the right operand. Source revalidation and independent DRAT checks for initiation, consecution, and safety passed. All 456 history-selector regression comparisons passed.
- The unchanged FIFO stayed `BOUNDED_INCOMPLETE` at 10 and 16 transitions. The candidate used 0.829 s / 20.45 MiB and 20.781 s / 23.59 MiB under the 192 MiB limit. The 25 input digests and the SAT encoding counts matched the previous build.

### Logical implication as a sequential consequent

The Event Mask development profile evaluates `implies` in the consequent of `|->` and `|=>`. By operator precedence, `req |=> a implies b` starts both `a` and `b` at the sample after the antecedent endpoint. Parentheses around the logical implication produce the same result. Different antecedent endpoints launch independent obligations. [IEEE 1800-2017, Table 16–3](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=424)

- A separate trace evaluator agreed on 605 comparisons with named sequence operands, ranged antecedents, nested conditionals, and reset edges between samples. The 485 cover checks returned 40 replayed witnesses. The 120 restriction checks exposed nine forbidden patterns and replayed 111 permitted ones.
- The assertion failure replayed and the PDR proof passed source revalidation and all three standalone DRAT checks. The 560 standalone logical-implication comparisons passed again. The 400 negated-consequent and 498 conditional comparisons also passed.
- The unchanged asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions. The candidate used 0.969 s / 20.52 MiB and 25.656 s / 23.90 MiB under the 192 MiB limit. Input hashes and SAT encoding counts matched the reference.

### Reachable fair-cycle graph and startup reset

The old direct-signal liveness builder seeded any RTL state that passed same-sample assumptions and history initialization. It could ignore a generated startup-reset predicate stored as a frame-zero constraint. A sticky-bit counterexample started with `q = 1` even though the declared reset forces `q = 0`. After using the same model's initial constraints the result is `NO_VIOLATION`. The fair-run witness revalidated and exported to VCD.

The explicit builder now expands successor groups starting at legal initial vertices. Each reachable vertex still includes the complete RTL state, inputs, and the outstanding-response bit. Frame-zero constraints are checked only at the initial sample. Size limits apply to reachable vertices and their edges. Candidate enumeration keeps a separate upper bound.

- The independent finite-graph evaluator matched 192 source checks with zero, one, or two justice predicates. It independently checked the loop closure, source transitions, obligation state, and fairness for all 112 witnesses. The 96 named-property cases without a startup reset matched the previous engine as well.
- A sparse 8-bit test finished with eight reachable vertices under a cap of 32. The earlier engine returned `RESOURCE_LIMIT` at the same cap. Separate one-vertex and one-edge limits still returned `RESOURCE_LIMIT`.
- The existing source, named SVA, evidence, and VCD suites passed, including tamper rejection and waveform round trips.

### Symbolic fair-cycle proof through PDR

The development command adds a state-recording liveness-to-safety reduction for the supported single-clock eventual-response class. The loop must close over all RTL registers and the outstanding-response bit. Justice bits accumulate only in the chosen period. A second reduction checks fair-environment feasibility. Assumption failures permanently disarm the loop monitor, preserving dead-end semantics while giving the safety engine a total transition relation.

- The symbolic and explicit engines agreed on all 48 qualified runs. These included 11 violations, 15 safe runs with a fair execution, and 22 environments with no fair execution. Witness loops were checked independently and both certificate forms passed source regeneration and standalone DRAT validation.
- On a 24-bit counter example, the symbolic engine returned `NO_VIOLATION` while the explicit graph reached its vertex limit. The new certificate revalidated from the source. A changed fairness condition, the wrong certificate kind, and modified safety CNF were rejected.
- The startup-reset counterexample from the earlier engine remained excluded on the symbolic engine. The explicit source, named-property, evidence and waveform suites passed after sharing query validation.

At initial qualification, symbolic runs emitted their lasso in JSON. General liveness syntax and multi-clock liveness remain open. [State-recording reduction](https://cca.informatik.uni-freiburg.de/papers/BiereArthoSchuppan-FMICS02.pdf)

### Archived symbolic liveness witness and waveform

Symbolic liveness can save an indexed prefix-and-loop witness and reopen it against the source model. The same source replay validates the initially generated witness and the archived witness. It checks frame-zero constraints, transition equations, assumptions, the exact closing sample, the outstanding-response bit, and fairness. VCD export runs after verification and shares the graph engine's loop markers.

- All 48 symbolic comparisons retained their previous outcomes. The 11 violation witnesses and 15 fair-execution witnesses reopened, and all 26 VCDs had their loop-start, active-period, and loop-close markers verified. The named-property, direct-source, evidence, and explicit VCD regression suites also passed.
- A structurally valid archive with a falsified combinational signal failed source replay. A zero-length loop, inconsistent witness kind, and changed fairness query were rejected. Reopening from a relocated copy of the same source passed. Existing witness and VCD destinations were preserved.

### Finite sequence triggers for eventual response

Named eventual-response assertions accept a finite single-clock antecedent. The liveness command compiles the selected antecedent into a sequence endpoint monitor before search. Both the explicit fair-cycle graph and the symbolic reduction include its initialized state. Every matching endpoint starts an obligation. An overlapped response can satisfy that obligation on the endpoint itself. A nonoverlapped response first becomes eligible on the next sample.

- The independent recurrence evaluator matched 208 queries for each engine across 13 models and eight antecedent forms. Both engines returned 141 `NO_VIOLATION`, 43 `VIOLATION`, and 24 `NO_FAIR_EXECUTION` results. The forms included named and ranged sequences, positive repetition, `first_match`, `or`, `and`, and `intersect`.
- In a directed example, the unfiltered range had a second endpoint after the last response and produced a replayed violation. `first_match` selected the earlier endpoint and passed the independent DRAT checks. Both archived witnesses reopened and exported VCD.
- An intermediate build hit the PDR limit because it materialized monitors for unselected liveness assertions. The selected-monitor build completed the same query with two endpoint-monitor state bits.
- The existing liveness, archive, and VCD suites passed. The unrelated asynchronous FIFO retained `BOUNDED_INCOMPLETE` at 10 and 16 transitions under 192 MiB policy. It used 20.43 and 23.84 MiB peak working set. All 25 FIFO input hashes and both SAT variables and clause counts matched the reference.

### Static coverage targets and reachability reporting

The single-clock R0.10 source build lowers instantiated top-level covergroups into ordinary cover obligations. Static interval subtraction removes ignored and illegal values from overlapping normal bins. Fully removed normal bins remain visible as excluded targets. Illegal values have separate obligations and witness bundles. Cross tuples use only eligible bins and apply the guards on both source bins and the cross. [IEEE 1800-2017, Clauses 19.5 and 19.6](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=559)

- The independent finite-state oracle agreed on 176 classifications from 44 targets across two instances. Bounded model checking found 6, 14 and 18 normal-bin or cross hits out of 38 eligible targets at 1, 4 and 8 transitions. Property Directed Reachability confirmed 18 hits and proved the other 20 eligible targets unreachable. Both illegal obligations had witnesses at the longer bounds. Four exclusions stayed outside the denominator.
- The artifact checks reopened 62 witness bundles and verified 20 reachability certificates. A directed illegal-bin witness also passed source-model regeneration. Seven out-of-profile fixtures returned source-located diagnostics. A frame-zero hit was replayed and inconsistent assumptions produced unknown coverage with both engines.
- The 21 named liveness and safety-dispatch regression cases passed. The asynchronous FIFO retained `BOUNDED_INCOMPLETE` at 10 and 16 transitions with the 192 MiB limit. Peak working set was 20.36 and 23.50 MiB. All 25 input hashes matched the original records.
- The original command used existing proof and witness paths and checked targets serially. Report totals measure formal reachability. Aggregate simulation scoring remains open.

### Finite transition bins and shared history

Transition bins accept ordered value sets or ranges, alternative paths and positive bounded consecutive repetition. The compiler subtracts ignored and illegal transition subpaths from the symbolic product of value sets. This preserves partial overlap without enumerating individual values. It uses the existing gated-history lowering to retain samples selected by the coverpoint. Bin `iff` gates the completion sample, and an eligible cross can use that completion. [IEEE 1800-2017, Clause 19.5](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=564) · [Questa SIM transition-bin enable semantics](https://ww1.microchip.com/downloads/aemDocuments/documents/FPGA/swdocs/questasim/questa_sim_user_2024_2.pdf#page=1238)

- The independent sample-trace evaluator agreed on 204 classifications. At 13 transitions, BMC found 15 hits out of 29 eligible bins and cross tuples. PDR confirmed those hits and proved 14 targets unreachable. Four exclusions stayed outside the denominator, and the enabled illegal sequence produced a witness. All 63 hit bundles across the runs reopened with source regeneration and had their exact witness frames checked independently. All 14 PDR certificates revalidated.
- The emitted transition model used three shared two-bit history stages and three validity bits for the whole coverpoint. Six unsupported forms or budgets produced source-located diagnostics. The earlier 176 static-bin classifications and 21 liveness and safety-dispatch regressions also passed.
- The asynchronous FIFO retained `BOUNDED_INCOMPLETE` at 10 and 16 transitions under the 192 MiB policy. Peak working sets were 20.34 and 23.68 MiB. All 25 original input hashes still matched.

### Wildcard coverage and symbolic value sets

R0.10 static coverpoints accept two-state wildcard matches for value and finite transition bins, including ignored and illegal patterns. Numeric intervals and wildcard patterns share a symbolic mask representation. Intersection and subtraction operate on fixed bits, including when excluding a matching subpath. Signed extension preserves the relationship between an unknown sign bit and its extension. [IEEE 1800-2017, Clauses 19.5.4 and 19.5.7](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=568)

- The directed oracle agreed on 252 classifications, and a separate exhaustive four-bit mask oracle agreed on 256 classifications. At 16 transitions, bounded model checking found 22 hits out of 35 eligible targets. Property Directed Reachability confirmed those hits and proved the other 13 targets unreachable. Five exclusions and two reached illegal bins stayed outside the denominator.
- All 103 reached bundles reopened from source, had their exact witness frames checked, and passed replay. All 13 reachability certificates revalidated. Four invalid or unsupported wildcard forms produced diagnostics at the covered declaration. The 176 previous value-bin and 204 transition-bin classifications also passed, along with the 21 liveness and safety-dispatch cases.
- A 63-bit pattern with 61 free bits admitted 2^61 values before exclusion. Removing one value generated 61 predicates for the exact remaining set, including one exact equality. The proof established that the reachable design could not hit that remaining set.
- The original asynchronous FIFO retained `BOUNDED_INCOMPLETE` at 10 and 16 transitions under the 192 MiB policy, with peak working sets of 20.64 and 23.45 MiB. The 25 input hashes remained identical.

### Named cross bins and tuple selection

Static two-point crosses accept named bins using `binsof(point)`, `binsof(point.bin)`, `intersect`, open ranges and Boolean combinations. Selectors run on bin membership during elaboration. The proof target retains complete sampled predicates for the surviving tuples, using the final value set for selection of a transition bin. Named bins share the first point's predicate across selected tuples in the same row. [IEEE 1800-2017 §19.6](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=574)

- Named normal bins count once. Ignored and illegal tuples are removed from the normal and automatic bins. An illegal bin overlapping an ignore bin still has a witness target. The `cross_retain_auto_bins` option controls unclaimed automatic tuples in crosses with named bin declarations. [IEEE 1800-2023](https://standards.ieee.org/ieee/1800/7743/)
- Two independent finite trace checks matched 222 directed results and 80 signed-value results. At 15 transitions, bounded checking found 26 of 29 eligible targets. Property Directed Reachability proved the remaining three unreachable. One illegal bin had a witness and a second was proved unreachable. Six excluded bins stayed out of the denominator.
- All 120 witness bundles across the directed runs passed source regeneration, exact-frame oracle comparison and replay. All four certificates revalidated. Eight invalid selector or option declarations returned source-located diagnostics.
- Regression checks covered 632 previous coverage classifications and 21 liveness and safety-dispatch cases. A one-sample transition was diagnosed at its declaration. The original asynchronous FIFO retained `BOUNDED_INCOMPLETE` at 10 and 16 transitions under the 192 MiB policy. Peak working sets were 20.33 and 23.45 MiB. All 25 input hashes remained identical.

### Shared bounded search across coverage bins

The opt-in `coverage --engine bmc --search shared` path builds one transition encoding and checks assumptions once at the selected bound. It queries a disjunction of remaining goals in each group of up to 64 targets. A satisfying assignment can supply multiple witnesses, and an unsatisfiable disjunction classifies every remaining member as unreached within that bound. Each hit is replayed independently against the source model and published with the original canonical query format. Generating those bundles does not perform a second SAT search. The canonical path remains available for miss bundles. Unbounded coverage with Property Directed Reachability still uses independently checked certificates per target.

- Six canonical-versus-shared runs agreed on 331 classifications across state bins, finite transitions, wildcard bins and named crosses. All 114 shared hit bundles regenerated their source models and replayed. Each archived query was byte-identical to its canonical counterpart. The searches used six feasibility calls and 21 goal calls, with 13 satisfying assignments covering the 114 hits. On the 130-target fixture, one feasibility solve and seven goal solves classified all targets.
- Inconsistent assumptions, a 1 ms timeout, and a 1 MiB memory budget produced unknown statuses without witness bundles. An all-excluded covergroup allocated no shared solver. The 21 liveness and safety-dispatch regression cases passed. The startup-reset assertion produced its expected candidate at frame 5, and the eight-transition bundle reopened in the native GUI.
- The asynchronous FIFO retained `BOUNDED_INCOMPLETE` at 10 and 16 transitions under the 192 MiB policy, with peak working sets of 20.27 and 23.34 MiB. All 25 input hashes remained identical.

### Cross witness attribution and replay

Each reached cross target records its matching source bin tuples in `cross-witness.json`. The source-only tuple roster refers to existing coverpoint predicates. It adds no solver state and leaves the canonical transition model and query format intact. The report links directly to the artifact. Verification regenerates the roster from the source snapshot, replays the witness, evaluates the constituent bins at the recorded sample, and compares the complete tuple list.

- All 61 attributed bundles passed exact-frame tuple comparison and source-backed verification across canonical bounded model checking, shared bounded search and Property Directed Reachability witnesses. A directed case recorded three overlapping tuples at sample 4 and opened in the Windows native viewer. An older cross bundle without attribution still verified from its source snapshot.
- Three edited bundles were rejected after both the artifact and manifest digests were regenerated. They contained an incorrect tuple, an incorrect candidate frame, or an extra tuple. The Windows build fingerprint now includes the coverage report implementation.
- The 331-result shared BMC comparison and 21 liveness and safety-dispatch cases passed again. The asynchronous FIFO retained `BOUNDED_INCOMPLETE` at 10 and 16 transitions under the 192 MiB limit. Peak working sets were 20.42 and 23.38 MiB. All 25 input hashes remained identical.

### Counterexample-guided state refinement

Optional product PDR state refinement cuts selected source next-state equations while retaining clocks, assumptions, initial constraints and state numbering. Every source execution remains representable because each cut receives a fresh unconstrained value on each transition. A bounded check searches the original model for a failure at the candidate depth. If that check rules out a failure, the abstract trace identifies the first diverging source equations to restore. The search uses up to four rounds and shares the original SAT query, memory, and time budgets. It falls back to exact PDR when the optional search cannot proceed. The original model supplies the final replay and the initiation, consecution and safety obligations. [Counterexample-Guided Abstraction Refinement](https://cs.uwaterloo.ca/~bbonakda/teaching/ECE725/papers/CEGAR.pdf#page=1)

On Windows, a register-pair case discarded two spurious candidates and a two-stage pipeline discarded four. Both produced source-model proofs with independently checked DRAT obligations. An abstract-safe goal, a concrete failure, contradictory assumptions, an extended feasibility prefix and a query limit also passed their expected verdict and evidence checks. The 32-bit Gray encoder returned `PROVEN` and its proof revalidated. FIFO at 10 and 16 transitions remained `BOUNDED_INCOMPLETE` under 192 MiB, with all 25 input hashes unchanged. Peak resident memory was 20.53 and 23.61 MiB. These tests qualify correctness and fallback behavior on the exercised cases.

### Event Mask PDR state refinement

The development command `dev-prove-events ... --state-refinement on` applies refinement to assertion searches while retaining global clock and reset scheduling and temporal monitor state. All final certificates and failure witnesses are revalidated on the full model. An initial Gray encoder trial exhausted the shared 10,000-query limit. The Event Mask trial now uses at most one eighth of the query budget, preserving the rest for exact PDR.

Windows development build, three sequential runs on each configuration with a 15-second timeout and a 192 MiB configured limit. All 19 input files retained the same SHA-256 digests.

| Assertion | PDR result, exact / refined | Median wall seconds, exact / refined | Search queries, exact / refined | CNF builds, exact / refined |
|---|---|---:|---:|---:|
| 32-bit Gray encoder | `PROVEN` / `PROVEN` | 1.526 / 1.377 | 7,216 / 7,847 | 512 / 537 |
| AXI2TLUL `u_sva.as_tl_a_valid_stable` | `PROVEN` / `PROVEN` | 0.652 / 0.659 | 83 / 197 | 8 / 25 |

Both verifiers accepted every proof. The register-pair fixture restored two equations after two spurious candidates. Both deliberately false assertions, sampled on separate positive and negative edges, produced replay-verified witnesses. The command rejected explicit refinement on a cover property. These measurements qualify the opt-in mode on the exercised cases. Both real-design cases used more SAT queries with refinement enabled. The product PDR refinement regression also passed. The unchanged FIFO incremental BMC returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions, with peak resident memory of 20.42 MiB and 23.46 MiB under 192 MiB. All 25 original FIFO inputs retained their recorded digests.


### Bounded lasso search before PDR

The symbolic liveness engine checks a short prefix of the same safety reduction before PDR. A hit requires replay of the reduction and the original fair cycle. A miss or a speculative memory limit falls back to PDR. Small models default to 16 transitions, capped by the PDR depth. The option `--bounded-probe-frames 0` selects PDR without the speculative query. Timings are reported separately for reduction, bounded encoding, SAT search, PDR, replay and certification.

For the unchanged wrapping-counter fixture on Windows with a 192 MiB cap, the disabled probe used the full 30-second deadline in PDR. Five enabled runs ranged from 92.0 to 120.3 ms with a median of 96.8 ms. The violating loop reopened and exported to Value Change Dump (VCD). Two-transition probing remained inconclusive, while the no-violation and no-fair-execution cases still required checked certificates. A model above the probe size threshold exercised PDR directly. All 12 unbounded-repetition and 21 named-liveness regressions passed. FIFO at 10 and 16 transitions remained `BOUNDED_INCOMPLETE` with peak resident memory of 21.11 and 24.12 MiB. All 25 original input hashes matched.

### Unbounded consecutive hold in liveness

The liveness profile accepts `strong(hold[*m:$] ##0 ack)`, `strong(hold[*m:$] ##1 ack)`, and the `[+]` shorthand for a minimum of one. A pipeline delays each launch to its own first eligible terminal sample. An acknowledgement can discharge eligible requests while newer requests still require hold. The sticky-violation reduction and the fair-cycle engine check hold and eventual termination together. [IEEE 1800-2017 §16.9.2](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=393)

On Windows the independent oracle, explicit graph and PDR agreed on six exclusions and six violating lassos. Both evidence formats reopened, and the independent DRAT checker accepted all exclusion obligations. An additional wrapping-counter waveform showed both an eligible and an immature request at the same sample, with a sticky hold violation on the following sample. Graph replay passed. The symbolic PDR run for this additional cyclic fixture exceeded a 30-second external test deadline. The nine delayed-liveness regression cases passed, and the build revalidated a strong-until certificate from the preceding build. FIFO at 10 and 16 transitions remained `BOUNDED_INCOMPLETE` under the 192 MiB cap. Peak resident memory was 20.80 and 24.02 MiB. All 25 input hashes matched.

### Strong until in liveness

The liveness profile supports `s_until` and `s_until_with` for same-clock Boolean operands. The reduction preserves each antecedent endpoint and the additional tick of nonoverlapped implication. Once an active attempt violates the hold rule, the monitor remembers the failure and keeps its response obligation open even if the terminal condition becomes true later. The explicit graph and PDR engines use the same reduced model. [IEEE 1800-2017 §16.12.12](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=435)

On Windows, the timing oracle, graph and PDR agreed on seven exclusions and six violating lassos. Both evidence formats reopened, and the standalone DRAT checker accepted all three obligations for each exclusion. The no-fair-execution case also produced a revalidated certificate. Waveform checks distinguished a sticky hold failure despite a later terminal condition from a loop where the terminal condition never appeared. Existing suites passed 21 liveness cases and 256 weak-until comparisons. The asynchronous FIFO remained `BOUNDED_INCOMPLETE` at 10 and 16 transitions under 192 MiB. Peak resident memory was 20.91 and 24.09 MiB, and all 25 input hashes matched.

### Weak until in Event Mask

`until` and `until_with` compile same-clock Boolean operands to one bit of state per until monitor. Concurrent attempts share the same future and need a single waiting bit. The cover pulse comes from the terminal sample. A violation is emitted when the hold condition fails before termination, or at termination for the inclusive form. [IEEE 1800-2017 §16.12.12](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=435)

Windows qualification compared 256 patterns against an independent evaluator, producing 133 hits and 123 misses. Seven directed tests covered the terminal sample, missing terminal, reset and the bounded frontier. Canonical and incremental counterexamples both replayed. The standalone DRAT checker accepted initiation, consecution and safety for a weak property with no terminal event. The 320-case asynchronous abort regression passed. FIFO at 10 and 16 transitions remained `BOUNDED_INCOMPLETE` under 192 MiB with 20.62 and 23.76 MiB peak resident memory. All 25 input hashes matched.

### Delayed unbounded response in liveness

The liveness profile accepts `s_eventually [m:$] response` and `strong(##[m:$] response)` as implication consequents. A fixed delay on every finite antecedent endpoint starts the existing eventual-response obligation. The construction retains the extra tick for nonoverlap and uses the same graph and PDR proof and replay engines. [IEEE 1800-2017 §16.12.13](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=436)

On Windows, the independent timing oracle, explicit graph and PDR agreed on nine fixtures with five exclusions and four violating lassos. The verifier reopened both kinds of evidence. A waveform check confirmed that the early response precedes the delayed request and that the outstanding obligation remains true around the violating loop. A named declaration, a steady response and fairness that excludes every infinite run also passed. The existing liveness suite passed 21 cases. FIFO at 10 and 16 transitions remained `BOUNDED_INCOMPLETE` under 192 MiB. Peak resident memory was 20.70 and 23.78 MiB. All 25 input hashes matched.

### Asynchronous abort in Event Mask

`accept_on` and `reject_on` clear active sequence attempts on global steps, including steps without an edge on the property clock. Only rejection can emit an off-edge property failure. At sampling edges the monitor applies asynchronous and synchronous conditions in nesting order. It preserves a scheduled nonoverlapped start until the consequent actually begins. Replay uses a global-step candidate for properties with asynchronous rejection and validates the original physical clock-edge schedule. [IEEE 1800-2017 §16.12.14](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=438)

On Windows, 320 independent comparisons produced 25 hits and 295 misses. Eleven exact traces exercised abort pulses between edges, nesting, reset, pending outcomes and termination before or after the active interval. Canonical and incremental bounded checking both found and revalidated an asynchronous rejection at global step 8 without a property-clock edge. Value Change Dump (VCD) export preserved the failure marker. The standalone checker accepted all three DRAT obligations, and the 240-case synchronous abort regression passed. Unchanged FIFO inputs retained all 25 hashes and produced `BOUNDED_INCOMPLETE` at 10 and 16 transitions under the configured 192 MiB cap. Peak resident memory was 20.43 and 23.73 MiB.

### Synchronous abort in Event Mask

The attempt monitor applies `sync_accept_on` and `sync_reject_on` at sampling edges, before checking whether the sequence closes at the same sample. Nested aborts apply in source order. Only live attempts are affected. Both operators clear the active attempt, and rejection also generates the failure condition for assertions and assumptions. Abort outcomes do not create cover hits. [IEEE 1800-2017 §16.12.14](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=438)

On Windows, the independent oracle matched all 240 cover traces, including 39 hits and 201 misses. Nine exact traces exercised middle-of-window abort, pulses between edges, nested precedence, completion, `disable iff` and the bounded frontier. The rejected assertion trace replayed. The standalone DRAT checker accepted initiation, consecution and safety for the immediate-accept invariant. The existing strength and negation suites passed 320 and 400 comparisons respectively. The unchanged asynchronous FIFO remained `BOUNDED_INCOMPLETE` at 10 and 16 transitions with the configured 192 MiB cap and peak resident memory of 20.55 and 23.45 MiB. All 25 input hashes matched.

### Explicit sequence strength in Event Mask

The finite attempt monitor handles `strong(sequence)`, `weak(sequence)` and `not weak(sequence)` alongside the existing `not strong(sequence)`. Completed finite matches and conclusive misses use the same monitor outcome across strengths. Viable attempts remain pending at the bounded frontier. Clock handoff and occurrence-count or unbounded operands receive source-located diagnostics. [IEEE 1800-2017 §16.12.2](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=425)

The Windows trace oracle compared 320 cases, of which 130 covered and 190 missed. It exercised overlap, nonoverlap, a named sequence in a conditional branch, and disable conditions. Four additional runs checked assumption completion, contradiction, a pending boundary and cancellation between clock edges. The standalone DRAT checker accepted initiation, consecution and safety for a strong-assumption and weak-assertion proof. The counterexample was replayed. The earlier negation suite passed all 400 comparisons. The unchanged asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions with a 192 MiB cap. Peak resident memory was 20.47 and 23.72 MiB. All 25 input hashes matched.

### Bounded assertion activation

Use `prove --engine bmc --frames N --check-activation` for the finite activation query. It reuses the existing PDR activation model and the bounded witness replay path. A replayed hit reports the witness frame and can be stored in a bundle with the original assertion, source snapshot, assumptions, run configuration and regenerated SAT query. A finite miss and an inconsistent assumption set have separate statuses. PDR retains its independent DRAT evidence for activation unreachability.

Windows qualification observed an activation at sample 2 with a two-sample evaluation window, a short-bound miss and a frame-zero activation. It checked the source-backed BMC and PDR activation bundles, the PDR unreachability certificate, waveform export, native GUI loading and the result under a contradictory assumption. The unchanged asynchronous FIFO reached `BOUNDED_INCOMPLETE` at 10 and 16 transitions under the configured 192 MiB limit, with peak resident memory of 20.52 and 23.58 MiB respectively. All 25 original input hashes matched.

### Bounded assertion endpoints

`prove --engine bmc --frames N --check-endpoint` compiles a match query for an existing assertion. For an implication, both sequences contribute to the query. The reported sample is the end of the consequent match, or the end of the sole sequence for a direct assertion. The verifier rebuilds the endpoint query with the original assertion and independently replays the endpoint using the archived witness. The result and bundle retain the source location, assumptions, depth, and source fingerprint. Finite misses and inconsistent assumptions are reported separately.

Windows checks compared the archived traces with a small independent counter oracle. The endpoint was sample 4 for a fixed delay, sample 3 for a delay range and nonoverlapped implication, sample 2 for a direct sequence, and sample 0 for a scalar. A range endpoint could be reached before the full activation window closed. A second assertion activated within the bound but had no matching endpoint. The source-backed verifier accepted the 8-transition endpoint bundle with the regenerated query and Value Change Dump (VCD) export. Native GUI loading and the existing activation regressions passed.

The asynchronous FIFO stayed at `BOUNDED_INCOMPLETE` at 10 and 16 transitions under the configured 192 MiB limit. Peak resident memory was 20.29 and 23.35 MiB. All 25 original input hashes matched.

### Batch assertion reachability

Version 3 plans can attach `goal activation` to BMC or PDR and `goal endpoint` to BMC. The result retains the explicit goal beside the engine and property. Resume binds the goal to the job, rebuilds the source-backed bounded query for a witness, and regenerates the PDR activation model before checking its certificate. A BMC miss stays inconclusive and is run again on resume.

On Windows, a six-job batch produced the same verdicts with one and two workers. Four jobs with validated evidence were reused. A bounded endpoint miss and a bounded safety pass were reevaluated. Six invalid syntax or engine combinations were rejected. The existing suites for checkpoint recovery, parallel proof and parameter overrides passed.

### Simulation waveform coverage scores

`coverage-sim` streams a digital simulation waveform, observes physical rising clock edges and uses stable values from before each edge timestamp. The command reuses static coverage predicates and updates generated transition histories only at sampling edges. It reports hit counts and threshold results per instance, with point and cross weights applied to the instance score. The project report also includes the explicitly named weighted average of those instance scores. The formal reachability report retains its own metric. [IEEE 1800-2017 §19.7 and §19.11](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=587)

- A 12-edge waveform produced by Icarus Verilog matched an independent count and rational-arithmetic oracle across four covergroup instances. The overall weighted simulation score was 71.42857143%. It recorded eight illegal occurrences across two equivalent instances. The oracle covered weight zero, a group with no eligible bins, inherited and overridden thresholds, a gated transition, and a state update at the same timestamp as the clock. The scorer reconstructed a combinational expression absent from the waveform.
- Five invalid inputs were rejected with specific diagnostics. They covered a missing scope, an unknown sampled input, paused dumping, two clock levels in one timestamp and an undumped state signal. A formal comparison of 29 targets returned the same results with or without the simulation scoring options. The existing digital waveform import continued to read the same simulation VCD.
- The 61 cross witness checks and 21 liveness and safety-dispatch cases passed again. The asynchronous FIFO retained `BOUNDED_INCOMPLETE` at 10 and 16 transitions with a 192 MiB budget. Peak working sets were 20.32 and 23.30 MiB. All 25 input hashes remained identical.

### Default value bins

A scalar `bins name = default` matches the two-state complement of the declared value bins. The predicate uses the existing range and wildcard masks and does not enumerate the value domain. An explicit bin's `iff` does not affect the complement. The fallback bin has its own reachability result and simulation hit count. It contributes neither to the score nor to cross tuples. `illegal_bins name = default` flags unclassified values through the existing illegal-target path. [IEEE 1800-2017 §19.5](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=562)

On Windows, an independent oracle checked seven hit counts from 64 samples. It exercised signed values, wildcard membership, overlapping qualification through point and bin guards, an all-matching explicit bin and a coverpoint with only a diagnostic fallback. Canonical and shared BMC agreed on 11 scored hits and two illegal targets. Both left the fully covered fallback unreachable within the bound. PDR proved that fallback unreachable and its certificate revalidated. All six witness bundles from the normal and illegal fallback targets revalidated from source. The parser rejected `ignore_bins = default`, `default sequence` and multiple defaults in the same coverpoint. The existing simulation scoring oracle and 61 cross witness checks also passed. The unchanged asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions with peak resident memory of 20.53 MiB and 23.58 MiB under the 192 MiB limit. All 25 original input digests matched.

### Default sequence bins

Default sequences use one-bit, sample-qualified prefix state for each finite transition path. Equivalent prefixes reuse the existing gated-history lowering. A default sequence can match after a prior qualified sample when no explicit transition finishes and no previously active path continues. A newly started attempt does not suppress that sample. Bin `iff` applies at completion and coverpoint `iff` controls history advancement. The formal and waveform commands use the same predicates while preserving the score and cross denominators. [IEEE 1800-2017 §19.5.2](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=567)

On Windows, an independent transition tracker matched ten count comparisons across 1,048 samples. The regular fallback hit 252 times and the illegal fallback hit 274 times. Directed cases covered a failed pending prefix, overlapping repetitions, disabled sampling, completion guards, ignored and illegal transitions, and a coexisting default value bin. A zero-transition query found no default sequence hits. Canonical and shared bounded model checking (BMC) agreed with property-directed reachability (PDR) on six scored targets and two reachable illegal targets. Six source-backed witness bundles revalidated. PDR independently proved that a fallback with all possible transitions covered is unreachable, and its certificate revalidated. The default value regression passed again. Unchanged FIFO inputs retained all 25 hashes. The 10- and 16-transition BMC runs returned BOUNDED_INCOMPLETE under 192 MiB, with peak resident memory of 20.59 and 23.54 MiB.

### Automatic coverpoint bins

Static coverpoints without explicit normal or default bins now generate automatic value bins. Integral domains use symbolic ranges, including the remainder in the last range. The 64-bin default can be changed with `option.auto_bin_max` at group or point scope, up to 4096. Enum bins come from declarations, preserving sparse encodings and package enum names. Ignored and illegal values are subtracted before generating cross tuples. [IEEE 1800-2017 §19.5.3](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=568)

On Windows, an independent oracle matched all 29 count entries over 32 waveform samples. The fixture checks inherited and overridden limits, signed ranges, sparse enums, exclusions, a remainder range, and the boundaries of a 63-bit domain. Canonical and shared bounded model checking agreed on 27 scored hits, one reachable illegal target, and one excluded target. All 56 source-backed bundles revalidated, including their cross tuple witnesses. Formal identifiers retain the range colon. Bundle query and property paths encode it as `%3A`, and qualification confirmed that each manifest entry exists as a file. A separate constrained package-enum case proved an automatic bin unreachable and revalidated the certificate. The prior default-sequence qualification matched all 1,048 waveform samples again. The unchanged FIFO remained `BOUNDED_INCOMPLETE` at 10 and 16 transitions with peak resident memory of 20.50 and 23.48 MiB under 192 MiB. All 25 input digests matched.

### Coverage goals and overlap diagnostics

Source-build qualification `4b63606088b7eb89e99115a88f6049bc9bc4a749be1fbd910db0618bfa5ada5f` on Windows. Instance, point and cross goals are reported alongside the simulation score. The static overlap diagnostic compares declared normal value-bin masks and equal-length finite transition paths. It reports source locations without changing coverage eligibility. The formal coverage report includes the same overlap diagnostics. [IEEE 1800-2017 §19.7](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=580)

An independent rational arithmetic oracle confirmed the weighted 75% score and validated exact attainment, missed and default goals, a cross goal, and a null result for the empty denominator. Formal and simulation reports returned the same two overlap pairs and the point-level override suppressed a third pair. Disabling overlap and changing the group goal preserved formal verdicts and simulation scores. Invalid goal and overlap values produced source-located diagnostics.

The automatic-bin regression matched 29 counts and revalidated 56 source-backed bundles. Asynchronous FIFO BMC returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions. Peak resident memory was 20.47 and 23.52 MiB under 192 MiB. All 25 original input digests matched.

### Crosses with three or more coverpoints

Source build `6a4f448002fe38a1359b0bb0aed309fb2ec135589d960dbc36307be709aa0584` supports 2 to 64 distinct declared coverpoints with a maximum of 4096 eligible tuples per cross. A mixed-radix tuple index tracks selection and witness attribution. The predicate factors common tuple prefixes. The witness stores points in declaration order and retains all selected tuples that match the replayed sample. The application preserves long formal identifiers in JSON and uses a deterministic SHA-256 path component when a name exceeds the portable filename limit. [IEEE 1800-2017 §19.6](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=572)

On Windows, the independent Cartesian-product oracle matched 256 waveform samples for three- and four-axis crosses. The checks exercised intersect, negation, overlapping bins at one sample, cross and bin guards, exclusions, illegal tuples and an empty axis. Canonical and shared bounded model checking and PDR all reported 19 eligible hits and two illegal hits. They produced 30 independently revalidated cross bundles. A 64-axis cross with one tuple reproduced and revalidated the long-identifier evidence. Rejected inputs covered duplicate axes, an out-of-cross selector and a Cartesian product above the tuple limit. The earlier two-axis suite revalidated 61 cross witnesses and a legacy bundle, and rejected three rehashed witness mutations. Unchanged FIFO BMC returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions. Peak resident memory was 20.26 and 23.50 MiB under 192 MiB. All 25 input digests matched.

### Improvement plan acceptance matrix

This snapshot covers the local Windows x86-64 C++17 source build `6a4f448002fe38a1359b0bb0aed309fb2ec135589d960dbc36307be709aa0584` at base commit `011ca5ea65addcc088634ac32bcf952c35437588` with working-tree changes. A checked cell applies to the listed profile, fixture, engine, and bound. Linux and macOS qualification for these changes is pending.

| Milestone and construct | Profile and engine | Runtime and replay evidence | Certificate evidence and disposition |
| --- | --- | --- | --- |
| M0–M1. Event Mask incremental windows | Event Mask Synthesis Development, canonical and incremental BMC | 66 paired engine comparisons in the finite-sequence oracle. The unchanged FIFO completed both incremental queries at 10 and 16 transitions with pending boundary obligations. | Witness checks passed where a hit exists. Finite misses and pending results carry no unbounded certificate. |
| M2. Finite `first_match`, `or`, `and`, `intersect` | Event Mask Synthesis Development, bounded cover | 197 traces, 1,773 endpoint classifications, 179 covered outcomes and 267 replay checks. | Checked for the exercised finite grammar. Unbounded composition and broader profile promotion are outside these results. |
| M2. Attempt local capture, including tied first matches | Event Mask Synthesis Development, bounded cover | 720 comparisons and 166 replayed witnesses. The oracle includes overlapping attempts, named references, data updates, and positive and negative edges. | Checked for exercised named, local, and finite cases. No proof is claimed for general sequence methods. |
| M2–M3. Asynchronous accept and reject | Event Mask Synthesis Development, canonical and incremental BMC | 320 oracle cases and 11 directed traces. The off-edge assertion failure replayed at global step 8. | Standalone DRAT checked the directed proof. The result covers the tested finite operands. |
| M2–M3. `.triggered`, `.matched`, `checker`, and typed property formals | Event Mask Synthesis Development, property inventory | All four fresh source probes rejected. Sequence methods and typed property formals still produce generic diagnostics. | This row records the original probes. Current support and its limits are documented in [Event Mask frontend requalification](#event-mask-frontend-requalification). |
| M3. Fair-cycle eventually checking | Liveness development, explicit graph and symbolic PDR | Agreement on 48 cases, including 11 violating lassos. The oracle checked loop closure and fairness. | All 37 nonviolating or infeasible cases revalidated. The standalone DRAT checker accepted the three obligations for each. |
| M3. Original RTL safety cases | Event Mask Synthesis Development, PDR and supplied invariants | Gray encoder, AXI2TLUL `as_tl_a_valid_stable`, and four `mcycle`/`minstret` step and read obligations all returned `PROVEN`. All six proofs were regenerated against their sources. | 18 standalone DRAT checks accepted. These results are limited to the selected properties and existing assumptions. |
| M3. Startup reset and archived BMC bundle | Product R0.10, BMC at eight transitions | `hold_q` returned `BOUNDED_FAIL` as expected. Both archived and fresh source-backed bundles revalidated. | Witness replay evidence. |
| M3. Secure Ibex original assertions | Four-State Development with binary asynchronous reset, three-step bounded proof | The unchanged `FPV_ON=1` writeback fixture lowered to 1,091 signals, 103 assertions, six assumptions and four covers. Native `NextStateCheck_A` returned `BOUNDED_PASS` and revalidated. | Standalone DRAT accepted the selected proof. Full-inventory execution on this particular build is pending. |
| M4. Assertion activation and endpoints | Product R0.10, BMC and PDR activation | Earlier fixtures retain separate activation and endpoint evidence with replay and batch coverage. | Superseded for the listed Windows CLI fixtures by [current M4 qualification](#m4-qualification-on-the-current-windows-product-build). |
| M4. Static cross coverage and tuple attribution | Product R0.10, canonical and shared BMC, PDR, and waveform scoring | 256 independent waveform samples, 30 source-backed multi-axis bundles, one 64-axis bundle, and 61 earlier two-axis witness checks rerun. | Witness replay and legacy-bundle checks passed in this snapshot. See [current M4 qualification](#m4-qualification-on-the-current-windows-product-build) for type merge, cross filters and Event Mask checks. |

The Windows integration build `79de90d52433fcfea096b8ae70e09b8c975be4306813707373421532b2a7e74b` passed 38 shared command-line regression cases: 27 Four-State and 11 Event Mask, reset or evidence compatibility cases. The two-phase reset pulse control and the DEC-182 single-pin reset scenarios also passed with source replay.

Windows development preview package SHA-256 `3ac47d0ca42f4b292689b7306f33caae234c3541f8459320ccfcb483e19810c5` installed into a separate qualification directory. The installed executables passed all 31 native Four-State suites, the named multi-clock tests, and the six original SRAM elaborations and transition models. The staged standalone checker also accepted all six end-to-end CAN round-trip proof obligations and the installed tool replayed both cover witnesses. The platform-independent qualification runner repeated all eight case groups successfully with those installed Windows executables. The same package revalidated all 143 archived product bundles with source required. A negative control with a cyclic registered reset dependency returned REJECTED and published no evidence. The corresponding cross-platform source handoff SHA-256 is `ddbd6b8079a4a7de5f1d93fdfb62fa6443cdee4792fc4ce9b474f87a709e16dd`.

The source-only patch also built on a clean export of main at `011ca5ea65addcc088634ac32bcf952c35437588`. The Windows build `7f4b6ea0663caa4808e7e4e8908c88e345210450725e23936ae16c31e4165a7b` matched all 11 compiled source-component fingerprints from the qualification build. It passed six issue 0912 elaborations and six transition models, produced a full SRAM bounded proof accepted by the staged standalone DRAT checker, and reopened the counterexample. The cascaded reset test reached `COVERED` at global step 1 and reopened as `REVALIDATED`. The negative control returned `PATTERN_MISS` under the same input schedule.

The current integration build installed on Ubuntu 24.04.5 x86-64 in a QEMU guest outside WSL. The guest verified all 119 audited compiler and build inputs before building `946d1f81414a2488e42ac97610b30768c75b3b23350897ff5caa69869567db91`. The installed Linux archive has SHA-256 `38eac7860670174bffac2487c982574f30f465fc26a713d280299356580098c8`. All eight groups passed on the installed binaries: issue 0912 SRAM, three Four-State named-property groups, the cascaded reset and its negative control, and the tracked and finite CAN round trips. Both CAN proofs returned `PROOF_REVALIDATED`, the standalone checker accepted all six DRAT obligations, and both cover witnesses replayed at global step 33. The recovered archive and its two executables matched the reported SHA-256 digests.

The Windows and Ubuntu acceptance reports matched 308 comparable fields verbatim, including solver outcomes, source model digests and query digests. The other 24 paired fields are Four-State proof model digests. Each incorporates the platform-specific build ID. Independent SHA-256 recomputation from the fixture manifests, model digests, claims and build IDs reproduced all 48 recorded values across the two reports.

The macOS integration review was static. It checked the Darwin branches for memory measurement, hashing and evidence publication, the dependency-free CLI targets, and the installer architecture mapping. The package configuration now takes the requested CMake target architecture into account, including an Intel target built on Apple silicon. Only single-architecture packages are supported. Native execution of this integration revision was skipped.

#### Current acceptance evidence and remaining coverage

| Planned area | Reproducible evidence |
| --- | --- |
| M0–M1. Frozen fixtures, unchanged assumptions and model-cone parity | The [CAN baseline and first cone runs](Q3AFORMAL_CAN_OPTIMIZATION_ROADMAP.md#first-candidate-evidence) preserve the frozen sources and compare full and reduced models. The [startup, Ibex and Gray encoder evidence](#windows-integration-rerun-for-the-m0m4-plan) records the specific source digests and proof or witness checks. |
| M2. Incremental bounded search and finite assertion operators | The [incremental plan](Q3AFORMAL_INCREMENTAL_BMC_PLAN.md) records one-shot comparisons and startup replay. The original FIFO returns `BOUNDED_INCOMPLETE` at 10 and 16 transitions under 192 MiB because the assertion still has pending attempts. Q3A-05 returns `BOUNDED_COMPLETE` at nine transitions. |
| M3. Clocking, reset and sampled properties | The [CAN clock-domain round trip](Q3AFORMAL_CAN_OPTIMIZATION_ROADMAP.md#canbus-round-trip-through-the-real-clock-domain-crossing-and-memory-arbiter) and [named multi-clock assertions](#named-multi-clock-assertions-in-event-mask) qualify the recorded Event Mask cases. Four-State regression passed on Windows. The installed Windows development build also qualifies Four-State explicit-clock replay and bounded exact-value proofs for all six original SRAM projects, with separate asynchronous-reset evidence. The later Windows replay candidate passed the four named multi-clock stimulus cases and all 27 Four-State cases from the shared command-line suite. Windows build `3028144f90d954e965da5291a6745420a132d4f81025264d01638da6ed735126` also passed the 27 shared Four-State cases with symbolic clock levels and one fixed sampling clock per finite property. The standalone checker accepted three DRAT proofs. Source regeneration reopened two counterexamples and three cover witnesses. The reset case canceled a pending attempt across an interval with no property edge. The control without `disable iff` failed on the second sampling edge. Four additional cases confirmed that a fixed input value assumed on one clock constrains that edge while leaving the other clock unconstrained. Two additional DRAT artifacts passed independent checking, and two additional witnesses reopened. Properties that change clock within one sequence remain scoped to Event Mask. |
| M4. Engine selection, coverage and memory | The [engine-selection and memory runs](Q3AFORMAL_CAN_OPTIMIZATION_ROADMAP.md#checked-engine-selection-and-can-message-ram) and [coverage qualification](#m4-qualification-on-the-current-windows-product-build) cover the listed cases. The [full-depth SRAM program](#full-depth-event-mask-sram-candidate) proves 32 data bits after a first valid write at every address of the issue 0912 dual-clock macro. The current Windows package reopened all 32 binary full-address SRAM PDR certificates and 143 archived Product R0.10 BMC coverage bundles. The two-record CAN/BUS round trip through the original CDC, receive FIFO, Message RAM arbiter and transmit handshake is proven on tracked and finite memories. All six DRAT obligations and both cover witnesses revalidated. The two-record adapter and its coordinated startup are the boundaries of that proof. |
| Native platform verification | The Ubuntu release-style build with the lexical liveness changes installed and passed all eight directed liveness cases. The Ubuntu shared CLI suite passed 1/1, and the installed RTL compatibility suite passed all 22 cases. Ubuntu also qualified the binary SRAM/PDR snapshot from source archive SHA-256 `152766c696e85f4844df03ac128da884fd07d03a3878b88c3739092029cd9b78` on the two selected proof targets. The installed Ubuntu 24.04.5 x86-64 package `e350e1c42bf3cde4a17ae6dc1e90b980bc81e1957defc6fa4adcb4c49ef7d491` completed all six original elaboration and transition-model checks, accepted the full-depth SRAM one-step DRAT proof at 192 MiB, and reopened the step-two counterexample. The separate Ubuntu build `27681cddaa337e8855f27e84d8fb930b177a0a92e7bc24cb1a20e4af55b01437` also passed 12 symbolic named-property cases across the independent-clock, asynchronous-reset and cross-clock-assumption groups. It reopened the proofs and witnesses and accepted the standalone DRAT artifacts from its installed binaries. Its package SHA-256 is `8bbe008462cdc88079f7d1bb13df5605f24537e478457de2ffb38db6033d91dd`. The integration build with the later PDR and reset-cascade changes has started in the same Ubuntu environment. Current native macOS evidence remains open. |

The Windows PDR memory-release build passed all 31 Four-State suites, the shared command-line regression and the 36-case Event Mask CLI suite. The Ubuntu 24.04.5 x86-64 guest built the earlier lexical-liveness snapshot under QEMU outside WSL. GNU 13.3.0 build ID `aee3dce52dc7fbf926c316a435a0b14f6965e79ae99162e3d14d54e4b1c4d1b7` produced Linux package SHA-256 `50bbbd11169d515ded951b85c2f1e376c0acc849b5104a2ee3c26495a3f5a2e1`. The installed ELF binaries passed eight liveness cases, including two violations, two evidence formats and 18 standalone DRAT obligations. The shared Unix CLI suite passed with a 300-second subprocess deadline for software emulation. The elapsed 713.61 seconds measures the emulated test suite. The installed RTL compatibility suite reported 16 proven cases, three expected rejections and three expected unsupported cases. It checked all 48 standalone DRAT obligations. The package recovered from the guest matched its recorded SHA-256.

The current Windows development ZIP (5,053,084 bytes, SHA-256 `34e4fe3106615dc1d07853e9911c1885062cceeb4c5cbbb91b5764312f1b20ba`) passed its inventory, hash and runtime audits. The package was installed into a scratch directory with `install.py`. With only the Windows system directories on PATH, the installed binaries proved and reopened the eight-address SRAM case at 192 MiB, reproducing the same three CNFs and DRAT artifacts byte for byte. The installed standalone checker accepted all three. The installed verifier rejected a changed consecution CNF and a DRAT artifact with extra data after the proof terminator. The retained certificate files matched their original hashes. This local qualification applies to the development ZIP.

The handoff audit matched 119 compiled and build inputs between the current Windows worktree and the Ubuntu SRAM/PDR source archive. The earlier Windows development ZIP retains its validated binary identity. Its embedded source fingerprints for SAT and the checker differ from the frozen snapshot after the shared checker-limit refactor. The clean Windows rebuild of the frozen source reports build ID `4cb4e71aba9af66ed44dfec484830ee992f3413d5f2b53622530480f40734a76`. Its 5,053,077-byte development ZIP passed the inventory and runtime audits. The package SHA-256 is `0b1e4d61c04b4816f6795c11392f0017089bd0dad76469a22bb5c8907a12fdbf`. After a scratch install, the tool generated and revalidated a fresh eight-address proof at 192 MiB. It reopened all 32 full-depth SRAM certificates and the installed standalone checker accepted all 96 obligations. The installed executables also passed all 31 Four-State suites, 36 Event Mask CLI checks and the shared CLI regression. The installed Windows package also passed the 22-case RTL compatibility suite. The Windows and earlier Ubuntu liveness packages matched all 22 statuses and input digests, all 16 proven model digests, and the list of 48 accepted standalone DRAT obligations.

On the installed Windows package, the unchanged asynchronous FIFO again returned `BOUNDED_INCOMPLETE` at both 10 and 16 transitions under a 192 MiB limit. The target remained pending. Peak resident memory was 20.58 and 23.75 MiB, respectively. The 25 original RTL, assertion and manifest inputs matched their recorded SHA-256 digests after both runs.

The installed Windows package regenerated the two-cycle startup-reset case. At eight transitions, it returned `BOUNDED_FAIL` for `a_fail` and `COVERED` for `c_reach`. Both bundles passed strict source-model verification and exported an HTML debug view. The original Q3A-05 `a_pwm` case returned `BOUNDED_COMPLETE` at nine transitions. All five original source and manifest digests in these two fixtures matched.

The first Ubuntu SRAM/PDR packaging run reused the preceding build directory. The archive restored old source timestamps, so the incremental build skipped `lowering.cpp` even though the source content changed. The installed test rejected the 1,024-word SRAM at the previous 64-cell limit. That package is ineligible for qualification. The rerun uses a fresh source tree and build directory from the same SHA-256-verified archive.

The completed clean build installed native Ubuntu x86-64 package SHA-256 `50235034e675a64270baac6ce71f8554473279405edd554d61c50120a67de0ee`, build ID `3387286c81819cf607307ee2b1c05e2de30b9976b338301c42b6a401a1364757`. The installed tool reached, reopened and exported the SRAM collision witness. The eight-address PDR case reached `pdr_certificate` and returned `TIMEOUT` at 300 seconds with peak resident memory of 71,958,528 bytes. A separate emulated functional retry uses the same installed binary and 192 MiB cap with a longer deadline. The timing does not qualify native-host performance. The retry completed on the same installed Ubuntu build. The eight-address property and the arbitrary-address fixed-bit property both returned `PROVEN` and `PROOF_REVALIDATED`. The installed standalone checker accepted all six DRAT obligations, and the collision witness reopened. The next Ubuntu job uses an audited eleven-file update to qualify the exact explicit-clock Four-State build separately.

The CAN FD 95-second criterion was removed from the plan. The proof and witness results above identify their exact development profiles and fixtures.

#### M4 qualification on the current Windows product build

The Windows x86-64 C++17 product-only build `bd2ef4d0525db8b7d70292c0ae10ee02e4dad738aeeaeb45d9bd3320c6de7` was built from base commit `011ca5ea65addcc088634ac32bcf952c35437588` with working-tree changes. The following Product R0.10 checks update the M4 evidence in the historical matrix above.

| Check | Result | Evidence |
| --- | --- | --- |
| Assertion activation | PASS | Bounded Model Checking (BMC) hit, bounded misses, frame-zero activation, contradictory assumptions, rejection of a cover target, and source-backed replay. Property Directed Reachability (PDR) checked both reachable and unreachable activation. The standalone DRAT checker accepted all three proof obligations for unreachability: initiation, consecution, and safety. |
| Assertion match endpoints | PASS | Five assertions returned their expected endpoint samples (4, 3, 3, 2, 0). Short bounds, unreachable endpoints, contradictory assumptions, invalid arguments, source-backed replay, and waveform checks also passed. |
| Mixed proof batch and resume | PASS | One and two workers returned the same six statuses. Resume reused four verified jobs in both configurations. All six invalid plans were rejected. |
| Covergroup type merge | PASS | Weighted coverage matched the independent arithmetic result (88.54166667%). All 37 formal target statuses agreed with the fixture expectations, six invalid inputs were rejected, and the historical build comparison passed. |
| Cross coverage filters | PASS | Scoring matched the independent expectations for nine cross bins over 256 samples and three transition-cross bins over seven samples. Canonical BMC, shared BMC, and PDR agreed on the nine tested formal cross verdicts. All 25 source-backed bundles revalidated. |

These five suites exercised the Windows command line.

The installed Windows Four-State ceiling build `5c717fe111d4531070eeba1f32f1f84a463f2b826b8b2c175cc2f2bc612642bc` also reopened all 143 archived Product R0.10 BMC bundles with `--verify-bundle --require-source-model`. Every bundle regenerated its source model and returned `REVALIDATED`: 126 `COVERED`, seven `ENDPOINT_REACHED`, six `ACTIVATION_REACHED`, and four `BOUNDED_PASS`. The archives include separate runs of the same targets. The JSON verification log (`m4-archive-revalidation.json`) has SHA-256 `3892b06f612006f57857db21efc5fa8204bd392122a0c1f76ad3865b8bf37d84`. This records archived BMC compatibility on the installed build. PDR proof requalification is recorded separately.

The Event Mask Synthesis Development build `9221aa6824c14b3ea856e8128be449d17e1cba2f5e587c7b39dc4a56768fcf6c` also passed three Windows command-line suites.

| Check | Result | Evidence |
| --- | --- | --- |
| Aggregate reachability | PASS | Canonical and incremental BMC and PDR returned the same control counts. AXI2TLUL reached all 11 selected coverage targets, and the suite checked 43 archives across its runs. The forced timeout correctly reported all 11 targets as unknown. |
| Cross-tuple replay | PASS | Six AXI2TLUL cross archives replayed. The hashes of all 13 fixture inputs were unchanged. |
| Simulation waveform coverage | PASS | Independent clock and bin counts matched the generated stimulus and the Icarus Verilog Value Change Dump (VCD). The Icarus compiler produced a runnable output before reporting a cleanup fault. Four AXI2TLUL traces each had 16 rising edges and matched the coverage oracle. |

The native Windows GUI rerun is recorded in [Windows native waveform qualification](#windows-native-waveform-qualification). Linux, macOS, and additional semantic profiles have separate qualification scope.

#### Windows native waveform qualification

Product build `5f2215cdc84c719fbb694b2dfe9bc12c90fa8570361bde106ab1a7e62ffacb22` passed the hidden-window checks for both eight-transition startup reset bundles. The checks covered opening from an empty window, the F11 and Escape accelerator round trip, the source preview, project tree, layout resizing, and restoring the viewer session. A separate Event Mask smoke run on the development build above opened a source-replayed coverage witness and restored its native viewer session.

An offscreen Graphics Device Interface (GDI) bitmap test passed exact pixel checks for sampled clock pulses, sparse scheduled edge markers, recorded logic levels, and the zoomed-out clock activity band. The single-clock pulses depict sample positions with an illustrative half-interval fall. The scheduled markers and recorded levels follow their trace lanes.

A negative test supplied an Event Mask witness directory to the product-bundle self-test. The former self-test attributed the retained load error to the fullscreen accelerator. It now stops at the failed load and reports the missing product bundle manifest. The same evidence type opens through the development Event Mask command with its source project and property. These checks are functional and untimed.

#### Event Mask frontend requalification

The same Windows Event Mask Synthesis Development executable used for the M4 rerun above also exercised these supported subsets.

- The independent trace oracle for typed sequence endpoint calls agreed on 448 classifications, including 60 positive witnesses validated from source. The cases exercise same-clock `.triggered`, destination-clock `.matched`, positional and named binding, defaults, nested calls and inferred clock contexts.
- The static checker regression with inferred disable passed five unbounded proofs with all 15 standalone proof obligations accepted. Four intentionally reachable covers and two intended assertion failures replayed. The frontend rejected both invalid formal and context controls.

- The typed property argument oracle agreed on all 768 classifications, and 274 positive witnesses revalidated from source. The cases include inline and named actuals, omitted defaults, nested conditional actuals, vacuous outcomes, and elaborated generate scope.

The checked subsets are documented in [Sequence-typed formals in Event Mask](#sequence-typed-formals-in-event-mask), [Property-typed formals in Event Mask](#property-typed-formals-in-event-mask), and [Static checkers in Event Mask](#static-checkers-in-event-mask). Qualification remains limited to the checked clock, capture and argument forms.

#### Sampled sequence trigger status in Event Mask

Windows build `6c5652fd0aec9aacfd9c0225f4763d7db832d1c5fcc76163fadbe10c56b83ac9` supports `$sampled`, `$past`, `$rose`, `$fell`, `$changed`, and `$stable` on finite sequence `.triggered` status. The history registers capture the computed endpoint on their sampling edge. An absent preceding sample of a direct endpoint has its IEEE default of zero. The implementation resolves edge aliases and includes source clocks used only through history. Using `.matched` in a sampled-value function is diagnosed as illegal. Direct cross-clock `.matched` remains supported. [IEEE 1800-2017 §§16.5.1, 16.9.3, and 16.13.6](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=453)

The previous executable rejected the sampled-method fixture. The current build matched an independent oracle on 480 classifications across 40 schedules, including an inverted alias, clocks with coincident edges, one- and two-tick history, and gated and explicitly clocked history. All 92 positive witnesses revalidated. Canonical and incremental Bounded Model Checking both reached all 12 unrestricted coverage targets, and all 24 witnesses revalidated. Property Directed Reachability proved the endpoint-history identity against separately sampled RTL inputs. The three independent DRAT checks passed, and an intentionally negated assertion produced a source-replayed counterexample. An archived endpoint proof, a counterexample, and a cross-clock cover witness also reopened. The complete shared CLI regression, including the new first-sample regression, passed on Windows.

Directed rejection tests cover a sampled `.matched`, a mismatched sampling edge for `.triggered`, and sampled history inside the source sequence. The Secure Ibex project with `FPV_ON=1` regenerated its existing full-model digest `ed16451e56cc3c765c597c8f2a814bcaabcfefb2aaba86c9188b08d682b0976b`.

#### Sampled history inside an Event Mask endpoint source sequence

Windows build `ef46a65029a3e64cd9a271847c706a9e701bb568d6bbc1d80266f24285d3df00` binds sampled operands inside a finite source sequence to that sequence's own edge before compiling the endpoint. It uses the existing sampled-history state and readiness checks. Sequence argument binding and inherited clocks retain the call context. A cross-clock `.matched` transfers the completed endpoint to the destination and keeps the sampled history on the source. A history expression that samples the endpoint itself can use its own consuming or explicit sampling event.

The previous build rejected the source history fixture at inventory. The updated build matched all 364 verdicts from an independent oracle across 52 schedules. The cases cover an inverted clock alias, coincident source and destination edges, typed and inferred sequence clocks, gated history, and insufficient initial history. The 39 positive witnesses revalidated from source. Canonical and incremental Bounded Model Checking agreed on all seven unrestricted cover targets, and all 14 resulting witnesses revalidated. An independent reference assertion proved with all three standalone DRAT obligations accepted. A deliberately inverted assertion produced a replay-checked counterexample. A fixture whose source clock appeared only through the endpoint method also covered and replayed. The preceding build's assertion proof, counterexample, and explicitly clocked endpoint witness reopened.

The complete shared CLI suite passed on Windows, and the expanded source-history and startup-sampling case also passed in a focused rerun. Secure Ibex with `FPV_ON=1` retains its full-model SHA-256 `ed16451e56cc3c765c597c8f2a814bcaabcfefb2aaba86c9188b08d682b0976b`. The source sequence still uses the profile's single-clock endpoint subset. [IEEE 1800-2017, §§16.9.3 and 16.13.6](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=453)

#### Explicit sampling clocks in sequence endpoint history

Windows development build `9888380ad2299429c4c77f461476e43b1aa53e7e9a545401a50458aaa2a78eed` accepts the sampling event in `$past(data, n, gate, @(negedge hist_clk))` inside a source sequence used by `.triggered` and `.matched`. The previous build rejected this expression as a second sequence clock. The sampling event selects strictly prior qualifying edges. The sequence advances on its own clock, and an unclocked nested sequence operand inherits the explicit sampling edge of the enclosing history expression. A directed negative test checks that an unsupported sequence clock change still produces a diagnostic.

Validation on Windows recorded 312 of 312 matching classifications against an independent trace evaluator, 47 revalidated directed cover traces, one revalidated mutation counterexample, and 12 revalidated unrestricted cover traces across canonical and incremental bounded model checking. Property-directed reachability returned `PROVEN` for the direct history comparison, and the standalone deletion resolution asymmetric tautology (DRAT) checker accepted the initiation, consecution, and safety obligations. The unchanged Secure Ibex `FPV_ON=1` fixture produced a byte-identical Four-State model.

The same development executable passed all 31 Four-State PowerShell suites. Both standalone C++ oracles passed. The concrete word oracle checked 65,536 operand pairs and 262,144 conditional evaluations. The Boolean satisfiability (SAT) oracle checked all 4,096 input triples, arithmetic and shift cases, and wide rails. The profile-isolation and cross-build witness controls used the previously qualified standard and development reference binaries. The shared command-line regression passed on Windows. A separate focused rerun passed the added proof and replay for the explicit sampling clock.

#### Unsized based literals containing X and Z

The prior Four-State frontend rejected `'hx3` and `'o?1`. Build `f90a5ea3be31b65b7f9a723748bdcb6775b4aa079e8239d4001b858ede40e4fd` accepts them and fills a wider expression context with the leading unknown digit. A leading zero remains significant when choosing the padding. Four-State also accepts a single X or Z digit in a decimal based literal. The Event Mask and Product profiles retain their earlier diagnostics for the same source. [IEEE 1800-2017 §5.7.1](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=74)

The Windows development build matched 480 bit-exact values from Icarus Verilog over 20 expressions, six destination widths, and all four selector values. The Icarus compiler reported a Windows cleanup fault after writing bytecode. The independent simulator executed that bytecode successfully and returned all 480 values. The sampled assertion passed and revalidated, the standalone DRAT checker accepted its certificate, and the targeted cover replayed. The malformed-digit and width-limit controls and all 31 Four-State suites passed. Both standalone C++ word and SAT oracles passed. The shared command-line regression also passed on Windows.

The Secure Ibex model with the original `FPV_ON=1` assertions retained SHA-256 `ed16451e56cc3c765c597c8f2a814bcaabcfefb2aaba86c9188b08d682b0976b`. At two sampled steps, the native `NextStateCheck_A` property returned `BOUNDED_PASS`. The regenerated query and standalone DRAT certificate passed verification.

#### X/Z values in packed parameters

Build `8bf913d404930949ec7f83fad7e1cd27959e973cc77826c91cc1629503b9cce0` resolves packed `parameter` and `localparam` initializers containing X/Z with the existing Four-State expression evaluator. Named overrides, child defaults, dependent constants, and package constants preserve their values through elaboration, lowering and replay. A declaration of type `bit` converts each X/Z bit to zero. Bounds and finite sequence delays require known integers. The ordinary known-integer path retains its earlier representation. [IEEE 1800-2017 §§6.11.2 and 6.20.2](https://fpga.mit.edu/6205/_static/F23/documentation/1800-2017.pdf#page=122)

On Windows, the proof, independent DRAT check, and cover replay passed. A separate Icarus Verilog check matched all 64 outputs across four selector values, including named and default child parameters, part selects and runtime bit selects. Icarus completed the simulation using bytecode the compiler emitted before its Windows cleanup fault. All 31 Four-State suites and the shared command-line regression passed. The control cases checked a Four-State manifest override, rejection of the same override in the product profile, elaboration of known and ambiguous generate conditions, and rejection of an unknown dimension and sequence delay. The original Secure Ibex `FPV_ON=1` model retained its SHA-256 digest `ed16451e56cc3c765c597c8f2a814bcaabcfefb2aaba86c9188b08d682b0976b`.

#### X/Z values in constant assignment patterns

Windows development build `96653398ccdff0596446b09789123313cd32f6095d4ff54dfc7a43a2cb54a661` preserves X and Z in packed struct and vector patterns, nested and same-shape defaults, and inline constant unpacked arrays. The elaborator allocates a second rail only when a pattern carries X or Z. Inline array copies and indexed access preserve both rails. A packed bit-vector destination converts each X or Z to zero. Large constant tables that use separate element storage require known entries. [IEEE 1800-2017 §10.9](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=249)

The previous executable rejected the source when an assignment pattern reached the binary constant evaluator. The candidate matched ten aggregate values from the independent Slang elaborator and 36 output comparisons with selectors 0, 1, X, and Z. The bounded assertion revalidated from source and passed the standalone DRAT checker. The sampled cover replayed, and a deliberately wrong X/Z expectation produced a source-replayed counterexample. Two negative controls rejected an omitted struct field and an oversized constant table carrying X. All 31 Four-State suites and the shared Windows CLI regression passed. The unchanged Secure Ibex model retained its digest, and the original `NextStateCheck_A` returned a verified two-step bounded pass.

#### X/Z matching in static generate case

Windows development build `1a158bb68fca13ffa13fb0565fd6e929f8827f7e5047081dec9c169b99a4a213` compares the data and unknown-value bits of constant selectors and labels in `generate case`. Each operand uses the common comparison width and signedness. Exact X and Z matches remain distinct, the first matching arm is elaborated, and the default applies only if no explicit label matches. A runtime input used as the selector is rejected at its source location. [IEEE 1800-2017, conditional generate constructs](https://fpga.mit.edu/6205/_static/F23/documentation/1800-2017.pdf#page=793)

The previous build rejected the reference probe at the X-bearing selector. The updated build passed the bounded assertion, regenerated its query, and passed standalone DRAT checking. The cover witness and a deliberately wrong branch value replayed from source. The targeted hierarchy regression covers a generated child with native assertions, mixed signedness, a signed Z selector, repeated labels, and 40-bit comparison fill. All 31 Windows Four-State suites passed. Secure Ibex with `FPV_ON=1` regenerated the same 1,091-signal, 113-property model with SHA-256 `ed16451e56cc3c765c597c8f2a814bcaabcfefb2aaba86c9188b08d682b0976b`.

The six-arm-choice probe produced `111111` in Q3AFORMAL, `111101` in Slang, and `101001` in Icarus. Slang and Q3AFORMAL agreed on the mixed signedness and unbased Z cases. They differed for the unsigned literal `'hx3` in a 40-bit context, where Q3AFORMAL extends the leading X as specified for unsized unsigned based literals. Icarus also differed in the mixed signedness and unbased Z cases. The partial simulator agreement and these differences are recorded individually. [IEEE 1800-2023 §5.7.1](https://www.iccircle.com/static/upload/img20240319175450.pdf#page=78)

#### Portable command-line regression and enum array patterns

On Windows, the shared Unix CLI suite found a false assertion failure in the development Event Mask profile for an unpacked enum array initialized by `'{default: choose ? ON : OFF}`. The minimal control observed both elements at `00`; the selected enum element was required to be `01` or `10`. Both Property Directed Reachability and Bounded Model Checking reproduced the failure before the fix. A direct Verilator simulation returned two `01` elements with the selector clear and two `10` elements with it set.

The lowering fix retains the selected enum value and its nominal type at the final packed dimension. Build `80a496cb9e1d2b11b30ebb724f00655b25507c3109461fd4673b06821cfc7602` proved the procedural conditional, procedural constant and continuous default pattern controls. All three bounded checks completed and all nine independent proof obligations passed. A same-width value from a different enum declaration was rejected. The original combined procedural array pattern regression also passed. The unchanged Secure Ibex project with `FPV_ON=1` regenerated the same full model (SHA-256 `ed16451e56cc3c765c597c8f2a814bcaabcfefb2aaba86c9188b08d682b0976b`).

The complete shared CLI runner exited successfully on Windows with the rebuilt development executable and the standalone proof checker. It now checks the hexadecimal startup reset metadata and current source diagnostics. It exercises the supported nonblocking latch and dynamic part-select cases using proof and replay. The 128-element symbolic loop test requests its compact encoding explicitly. On the same RTL, the default encoding still stopped at the solver propagation budget, while both `compact-v6` and `compact-v8` proved the property and revalidated from source.

The CMake test list keeps the checked-in Unix CLI suite mandatory. It registers the local filelist and build-identity tests when their scripts are present and reports when they are absent from a clean checkout. This change preserves the repository's local test ignore rule. The source snapshot subsequently compiled and linked both executables on Ubuntu 24.04.5 x86-64 outside Windows Subsystem for Linux (WSL). The GNU 13.3.0 Release build uses the five development feature flags and has build ID `5f38a22a4321746e5faab6ac6a41bb2f973a4374c529fe1f6737433dfcf665bf`. The source archive SHA-256 is `95be341f2a6a1ffc4bdbbe865b3ff8716a7b773b95d54d89841d5293875b6c39`. The guest and host archive digests matched. The build reports no Git source commit because it was built from an archive. The default CTest run stopped when the 128-bit procedural priority scan reached the harness's 60-second subprocess deadline. The test recorded a timeout before receiving a property verdict. A follow-up on the same executable uses a 300-second harness deadline. CPack generated `q3aformal-linux-x64.tar.gz` with SHA-256 `745fedccf3f2b82e0a7327c0d184e7ec2229ecd3541a65c81288c3ed86c445f7`. The Python installer installed the archive successfully, and both executables were identified as x86-64 ELF. The standard installed RTL compatibility suite also reached its 60-second harness deadline on its equivalent 128-bit scan. The extended CTest run passed the full shared CLI suite (1/1, 565.25 seconds under software emulation). Only the test harness subprocess deadline changed. The full CLI suite also passed against the installed executables with the 300-second harness deadline. The recovered package hash matched on the Windows host. The installed RTL compatibility suite also passed all 22 cases with the extended harness deadline, including 16 proven properties and 48 standalone DRAT obligations. The previously timed-out implicit priority scan returned PROVEN and its certificate was revalidated. The software-emulated run qualifies functional behavior on this Ubuntu guest. Native macOS qualification remains pending.

The installed product PDR example proved and revalidated on the same Linux guest in three cgroup v2 configurations. The measured available memory was 3.43 GiB with host-only reporting, 191.42 MiB in a service limited to 192 MiB, and 127.18 MiB in a service limited to 256 MiB within a slice limited to 128 MiB. Both quota runs reported `linux-host-and-cgroup-v2` and a nonzero measured peak resident memory. This confirms the more restrictive ancestor quota is applied.

#### Event Mask PDR compact retry on propagation exhaustion

The 128-bit priority scan contains two procedural loops with early exit. Under the original implicit encoding, Property Directed Reachability reached the Boolean satisfiability solver propagation limit after two queries. The same model proved with explicitly selected Boolean gate sharing in `compact-v1` and `compact-v2`, in addition to the earlier `compact-v6` and `compact-v8` checks. This isolates the failing path to the search encoding on this fixture.

Build `717eba543d40866482bb415d3a395617fbb130af39c77104ddc1759d8ec122d5` retries implicit Event Mask assertion PDR once with `compact-v1` after that stop reason. It charges both search attempts to the same query budget and uses the original time and memory limits. Explicit encodings and optional state refinement keep their configured flow. The proof verifier retries the alternate implicit encoding only when the certificate header's model or property identity differs. It then regenerates the exact queries and checks the recorded project identity and proof obligations.

| Windows run on the same RTL, assertion and manifest | Result | Wall time | Peak resident memory | Search queries |
| --- | --- | ---: | ---: | ---: |
| Original | `RESOURCE_LIMIT` at SAT propagation | 4.08 s | 440.67 MiB | 2 |
| With retry | `PROVEN` and source revalidated | 8.33 s | 440.76 MiB | 5 |

All three independent proof obligations passed. A two-query cap stopped before retrying. A four-query cap stopped during the retry after four total queries without publishing a proof. A separate late-failure control used the retry and produced a counterexample at global step 2. The original manifest reopened that trace at the same step. Existing assertion certificates and counterexamples, reachable cover witnesses, and unreachable cover certificates revalidated. Controls preserved explicit encoding selection and rejected a different manifest and a modified saved query. The full shared command-line regression also passed on the Windows retry build.

#### Startup reset on the current product build

Incremental `bmc-sweep` and independent one-shot BMC agreed on status and exit code for both properties at every bound from one to eight transitions. The assertion was `BOUNDED_PASS` at bounds one through seven and produced its first `BOUNDED_FAIL` at eight. The cover missed at bounds one through seven and reached its target at eight. Strict source verification accepted both incremental bundles, including their regenerated queries, indexed traces and waveform captures. The sweep also checked frame zero for both properties.

#### FIFO phase measurements

Same Windows build, original inputs and a 240-second deadline with a configured and effective 192 MiB private-memory limit in both runs. The operating system reported a 512 MiB memory reserve. Source-model time includes frontend and lowering. The search columns describe solver wall time, and peak working set is resident memory.

| Transitions | Source model | Encode | Feasibility | Property search | Boundary search | SAT variables / clauses | Available at start | Peak working set |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 10 | 30.231 ms | 5.399 ms | 1.508 ms | 543.115 ms | 6.661 ms | 8,559 / 27,800 | 2,656.59 MiB | 20.26 MiB |
| 16 | 30.230 ms | 8.134 ms | 2.074 ms | 19,060.670 ms | 19.076 ms | 13,312 / 43,516 | 2,682.09 MiB | 23.50 MiB |

Both runs returned `BOUNDED_INCOMPLETE` with all 25 source hashes matching. These logs record the configured and effective private-memory limits and the baseline private bytes. They do not record a private-memory high-water mark or aggregate solver conflicts and propagations. The runs had no replay phase because they produced no conclusive witness. Additional qualification is open for separated projection instrumentation, more profile and engine combinations, named-sequence methods, and the portable build and replay gates.

### Packed integral property arguments in Event Mask

The Windows source build `e6658ebb7f9d55641aa093062c18bd9574089a1c88be9e0436e595b99c7d1517` specializes direct module-scoped property calls with positional packed integral formals. A typed combinational alias applies width and signedness to each actual. The property body reads that alias at each use, including a later sample or a sampled-history operation. An inherited default disable guard retains its module-scope references. Explicit named-property disable guards bind their formal arguments. Nested and generated calls, formal clocks, parameterized declarations with local variables, temporal actuals and defaulted arguments remain outside this qualification. [IEEE 1800-2017 §16.12.18](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=444)

The independent trace oracle agreed on 384 outcomes and revalidated 169 hit witnesses. It exercised a parameterized packed width, truncation, signed comparison, integer sign extension, `disable iff`, `$past`, and a call in a child module. PDR proved the typed equality case and source revalidation and all three standalone DRAT obligations passed. A deliberately false equality produced a source-replayed counterexample. Missing arguments, a mismatched clock, a sampled actual and an argument-count mismatch produced source diagnostics. The finite composition regression passed all 1,773 endpoint comparisons and 267 replays. The asynchronous FIFO retained its 25 input hashes and returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions with peak resident memory of 20.34 MiB and 23.45 MiB under 192 MiB.

### Named and default property arguments in Event Mask

The Windows source build `0c1b605d83ff924f7994ee7f770f12a3cba5d2aeaa355a7488f607321a1f789f` resolves named associations by formal identifier. Leading positional arguments, empty positional slots, omitted trailing arguments, `.formal()`, and all-default calls share the existing typed argument specialization. Defaults are ordinary packed expressions in the module that declares the property. Each child instance resolves its own signals and parameters. [IEEE 1800-2017 §16.8 and §16.12](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=385)

On Windows, an independent oracle agreed on 384 classifications and 153 witnesses revalidated against source, including two differently connected child instances with different parameter settings. The default equality proved and its three DRAT obligations passed the standalone checker. The modified equality failed as expected and its witness replayed. The five directed diagnostics covered missing required arguments, unknown and duplicate associations, an ordered argument after a named association, and a formal referenced by a default. The prior positional-only suite matched all 384 classifications and revalidated 169 witnesses. The unchanged FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions with peak resident memory of 20.47 MiB and 23.64 MiB under 192 MiB. All 25 original input digests matched.

### Parameterized property calls in generate scopes

The Windows source build `61c9185df9bb5de8f2ddaa0de0a27bdf59f22818673b05455ceed9d8ac019700` elaborates a typed argument binding for each active generate instance. Explicit arguments can read the caller's genvar, local signals and constants. Formal type bounds, the property body, the declared clock and default arguments retain their declaration bindings. The property name retains its original generated hierarchy. Clock handoffs inside generated parameterized properties receive specific source diagnostics.

A two-lane fixture shadowed the declaration's width, clock and guard names. An independent oracle checked 256 traces across both lanes with default and explicit named arguments, and 53 hit witnesses replayed on the declaration clock. Both lane width assertions proved and all six standalone DRAT obligations passed. A deliberate failure in one active nested branch revalidated from source. The generated default-clock regression matched 72 cases and replayed 49 witnesses. Four negative scope diagnostics also passed. The same generated property in a child module also proved and source revalidation and all three standalone DRAT obligations passed. The named and default argument suite matched all 384 expected results. FIFO remained `BOUNDED_INCOMPLETE` at 10 and 16 transitions under 192 MiB, with peak resident memory of 20.57 and 23.51 MiB. All 25 original input hashes matched.

### Clock handoffs in generated parameterized properties

Windows source build `54d24453cbfd50ab611f7cd1864d1bf49a55d1d7db7bb03097de6331c667bcba` preserves the declaration origin of clock names during sequence expansion and resolves handoff delays and repetition bounds in that scope. The generated property continues to sample explicit actuals from its own instance. Clock expansion also accepts a leading delay immediately after a destination event. The prior build rejected this form before evaluating any property of the affected project.

The independent oracle matched 384 outcomes across two generated lanes and revalidated 68 hit witnesses. The fixture covers coincident and later edges, rising and falling destinations, a handoff chain with a shadowed delay parameter, and destination-clock sampled history. PDR and all three standalone DRAT checks passed for the directed proof. The deliberately false relation produced a replay-validated failure. A separate archived handoff suite matched 693 classifications and revalidated 112 hit witnesses. The original asynchronous FIFO returned BOUNDED_INCOMPLETE at both 10 and 16 transitions, with peak resident memory of 20.34 and 23.62 MiB against the 192 MiB cap. All 25 original input hashes matched.

### Event Mask sequence endpoint methods

Windows development build `a87872d4cc065a619bffccb868d94a25c085b9af997854968cdd3fd7b90cc3c9` supports `.triggered` and `.matched` on finite, parameterless module-local sequences. The previous build rejected the endpoint-method fixture at the member token. The lowering shares a compiled source monitor per sequence and clock. A source endpoint becomes visible to `.triggered` on its own sample. For `.matched`, a pending bit per source monitor and destination edge delivers the Boolean endpoint at the first strictly later destination sample.

The independent trace oracle agreed on 384 comparisons across 64 traces and six properties. The checks cover coincident edges, a negedge source and inverted clock alias, bounded delays, inherited source clock, nested method use, and disabling the consuming property. All 62 hit witnesses replayed. A directed PDR result revalidated and the standalone DRAT checker accepted its three obligations. A deliberately false relation produced a replay-validated failure. Directed probes rejected a mismatched `.triggered` clock, a sampled-value function around a method, and an unknown sequence.

The archived handoff oracle agreed on 693 classifications and replayed 112 witnesses. The unchanged FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions, with peak resident memory of 20.08 and 23.11 MiB under the 192 MiB configured cap. All 25 original input hashes matched. The evidence covers this Windows development profile. Sequence-local variables and formal arguments, sampled history in the source, multiclock source sequences, procedural/event-control methods, and broader profile qualification remain open.

### Packed integral arguments for sequence endpoint methods

Windows development build `7aeb58f8e2dceb8930914def8b7cb68924fb44c6c4ae02833850615373d518a1` accepts packed integral actuals on named sequences used by `.triggered` and `.matched`. Sequence and property declarations use the same argument binding and conversion. Repeated calls with the same argument token sequence share the frontend instance and source monitor. Before this change, the fixture was rejected at the first typed sequence formal.

The independent trace evaluator agreed on 448 outcomes across 64 traces and seven goals. The cases cover positional and named association, omitted and empty defaults, narrowing, signed conversion, bit selection, nested calls, and evaluation at the source clock. The 64 hit witnesses replayed. The directed proof revalidated and the standalone DRAT checker accepted all three obligations. The intentionally false relation replayed. The tool rejected unknown, duplicate, missing, and misplaced positional actuals.

The same binary matched 384 parameterless endpoint classifications, 256 generated-property scope classifications, and 384 generated-property handoff classifications. The unchanged asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions with peak resident memory of 19.83 and 23.06 MiB under the 192 MiB configured cap. All 25 original input hashes matched. Direct calls to typed sequences as sequence operands, sequence or event formals, capture, and signed or packed actuals in generated endpoint calls need separate qualification. [IEEE 1800-2017 §16.8.1](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=387)

### Direct calls to packed-parameter sequences

Windows Event Mask development build `eb6d4a6bd7486e6e88bc31e49d27c6309c423f7751b13178211b86f2e5a16f0d` accepts module-local typed sequence instances as sequence operands. A complete call can derive its clock from the leading event of the named declaration, including forwarding through another complete call. Unclocked sequence operands inherit the surrounding clock. Expansion preserves grouping around same-clock choices and the distinct handoff timing of cross-clock concatenation and implication. The previous build rejected the fixture before seeing a usable sampling clock.

The independent oracle agreed on 768 classifications across 64 traces and 12 goals. All 141 hit witnesses replayed. Directed cases distinguished coincident and strictly later destination edges, default clock precedence, earliest-match selection, and valid and interrupted repetitions. Controls rejected incompatible leading clocks, differently clocked operands of a branch, and an unknown formal. A directed PDR proof and a deliberately false relation both revalidated. The standalone DRAT checker accepted the three PDR obligations.

The unchanged typed endpoint, generated typed property scope, and generated property clock-handoff suites matched 448, 256, and 384 classifications. The asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions under the 192 MiB configured cap. Peak resident memory was 19.92 and 22.91 MiB, and all 25 original input hashes matched. Typed sequence-local variables, temporal formals, generated calls, and broader profile qualification remain open. [IEEE 1800-2017 §16.13.3](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=450)

### Named sequence calls from generate scopes

Windows development build `a8f79463448914ed6566b89b38e9c19169d53bc8260350d1d1c8fdc0a8fa7eba` supports direct calls and endpoint methods from elaborated generate instances. Packed argument aliases materialize only in the active generate scope. Explicit actuals retain caller bindings and nested expansion preserves the declaration origin of clocks, delay bounds, widths, free signals, and defaults. A complete call without an explicit property clock can infer its edge from the named sequence.

The independent oracle agreed on 640 classifications across 64 traces, two lanes and five goals. All 74 hit witnesses replayed. The fixture shadows the module clock, delay bound, width parameter, default payload, and gate signal in each lane. It also covers forwarding through a typed property and a second named sequence. Both directed PDR results revalidated, and the standalone DRAT checker accepted all six obligations. The deliberately false assertion replayed. Three generated checks in a child module produced replay-validated hits. The property inventory included the active anonymous generate branch and omitted the inactive branch.

The direct-call regression matched 768 classifications and replayed 141 witnesses. The named-capture regression matched 552 classifications and replayed 129 witnesses. The original asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions under the 192 MiB cap, with peak resident memory of 20.15 and 23.28 MiB. All 25 original input hashes matched. Temporal formals, typed sequence-local captures, and cross-profile qualification remain open. [IEEE 1800-2017 §16.8](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=385)

### Sequence-typed formals in Event Mask

Windows Event Mask development build `861a0d89b648bf6d11fb2f067454063ed301dee6ec772c8e6380e9feabbc98f6` accepts finite sequence-typed actuals in module-local sequences and properties. Packed arguments retain their existing type conversion. Sequence arguments are lowered as sequence operands with their own endpoints. Named forwarding preserves the source clock for `.triggered` and `.matched`. The previous build rejected the first sequence-typed formal.

An independent evaluator agreed on 576 classifications across 64 traces and nine goals, including finite repetition passed as an argument, nested forwarding, and inline and named clocked sources. All 136 hit witnesses replayed. Additional directed cases verified declaration-default and caller-actual scope inside generate, and rejected a missing sequence argument, implication in a sequence actual, and a temporal actual passed to a packed formal. A directed PDR proof revalidated, all three standalone DRAT obligations passed, and the intentionally false relation replayed.

The unchanged generated sequence call and packed endpoint regressions matched 640 and 448 classifications. The asynchronous FIFO returned `BOUNDED_INCOMPLETE` at both 10 and 16 transitions under the 192 MiB configured cap, with peak resident memory of 19.96 and 23.25 MiB. All 25 original input hashes matched. Event and property formals, untyped temporal arguments, sequence-local capture transfer, and endpoint methods on multiclock source sequences require separate qualification. [IEEE 1800-2017 §16.8.1](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=387)

### Event-typed formals in Event Mask

Windows Event Mask development build `03134caaa866c983a75b097f0fb7bb3b04f030012ae571ffde738eace75d46bc` binds a single named positive or negative clock edge to an event-typed sequence or property formal. The binding preserves edge polarity and lexical provenance through forwarding, leading-clock resolution, and handoffs. Explicit actuals can select a generated lane clock. Defaults retain declaration-scope bindings. An explicit caller clock with the same spelling as a different declaration clock now reports a conflict after elaboration. The first event-formal candidate produced a witness by selecting the declaration clock in that case.

The independent oracle agreed on 768 classifications across 64 traces and 12 goals, and all 355 hit witnesses replayed. Directed checks separated coincident and strictly later destination edges and verified valid clock agreement under a generate scope. Controls rejected missing edge qualifiers, edge lists, `iff` qualifiers, duplicate edge application, conflicting clocks, and a vector clock. The directed PDR proof revalidated, the standalone DRAT checker accepted all three obligations, and the deliberately false relation replayed.

The sequence-typed and generated-sequence regressions agreed on 576 and 640 classifications. The original asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions under the 192 MiB configured cap with peak resident memory of 20.16 and 23.06 MiB. All 25 original input hashes matched. Property-typed formals, untyped temporal actuals, `$inferred_clock` defaults, and compound event expressions remain open. [IEEE 1800-2017 §16.8.1](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=387)

### Property-typed formals in Event Mask

Windows Event Mask development build `a494c810e572879beb1f563d61a1dfea0a5b922dcf73b13818fad5d34a09df8d` binds finite single-clock property expressions to property-typed formals. An actual can be inline, a finite sequence, or a parameterless named property. The implementation uses the existing conditional monitor to evaluate the supplied branch from the receiver’s start sample. This preserves the nonvacuous cover condition of a nested implication and its pending obligations at a bounded horizon. The previous build rejected the first property-typed formal.

The independent evaluator agreed on 768 classifications across 64 traces and 12 goals. All 274 hit witnesses replayed. Directed proof cases covered a true consequent, a vacuous assertion, and a property evaluated under an assumption expressed as a supplied property. The standalone DRAT checker accepted nine obligations. A deliberately false assertion replayed. A nested implication with no antecedent match produced no cover hit, and an open delayed consequent returned `BOUNDED_INCOMPLETE`. Negative controls rejected a property argument in a sequence antecedent, incompatible clocks, local disable in a named actual, an omitted required argument, and a parameterized named actual.

The event-typed and sequence-typed formal regressions agreed on 768 and 576 classifications. The original asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions, with peak resident memory of 20.04 and 23.33 MiB under the 192 MiB configured cap. All 25 original input hashes matched. Parameterized named actuals, cross-clock supplied properties, and broader property operators remain open. [IEEE 1800-2017 §16.12.18](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=444)

### Parameterized named property actuals in Event Mask

Windows Event Mask development build `1379e5895f93826c4cbd61520b0e4f3d75b5c82c613a2c7ffa7fb132255c29fe` specializes named property calls used inside property-typed actuals. It reuses packed, event, sequence, and property argument binding through nested declarations. The caller supplies explicit actuals, while declared names and defaults retain their own scope. Each supplied property retains its leading clock and checks agreement before the existing conditional monitor evaluates the nested obligation. The prior build rejected parameterized named property actuals.

An independent evaluator agreed on 768 classifications across 64 traces and 12 goals. All 286 hit witnesses replayed. The tests cover property forwarding, nested conditionals, clock inference, generated scope, signed packed narrowing, and event- and sequence-valued actuals. Two directed PDR proofs revalidated, all six standalone DRAT obligations passed, and the intentionally false relation replayed. Controls rejected direct, mutual, and default-argument recursion, incompatible clocks, nested disable, and an omitted required argument.

The property-formal and event-formal regressions agreed on 768 classifications each. The original asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions, with peak resident memory of 19.82 and 23.00 MiB against the 192 MiB configured cap. All 25 original input hashes matched. Recursive semantics, local variables in named property actuals, and cross-clock property actuals remain open. [IEEE 1800-2017 §§16.12.1 and 16.12.18](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=424)

### Untyped sequence and property arguments in Event Mask

Windows Event Mask development build `caad1f58070f1c9c5c072cf435bc95c0ba79624ce33d97423fe34c53ba251c53` accepts explicit and implicit untyped formals. Substitution preserves precedence and lexical bindings, with no packed-type coercion for untyped actuals. Verified contexts include constant delay and repetition bounds, Boolean operands, finite sequence and property forwarding, source-sequence endpoint methods, and named clock events. The previous build rejected the first untyped formal.

The independent evaluator agreed on 896 classifications across 64 traces and 14 goals, and all 328 hit witnesses replayed. Directed cases checked a default sequence expression, `.triggered`, and a constant expression yielding a zero delay. Controls rejected runtime and negative delays, reversed ranges, zero repetitions outside the current profile, missing actuals, and incompatible clock actuals. Both directed PDR proofs revalidated, the standalone DRAT checker accepted all six obligations, and an intentionally false assertion replayed.

Parameterized-property and event-formal regressions each agreed on 768 classifications. The original asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions under the 192 MiB configured cap. Peak resident memory was 20.25 and 23.28 MiB, and all 25 original inputs retained their hashes. The unbounded marker `$` in an actual argument and broader unbounded sequence forms remain open. [IEEE 1800-2017 §16.8](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=386)

### Inferred clock defaults in Event Mask

Windows Event Mask development build `4b0ee79d1f725e981ad3b2a891457feebc3b5f879f7d7b27f3feaf84bbee0ebc` accepts `$inferred_clock` and `$inferred_clock()` as entire defaults of `event` and `untyped` formals. Calls inherit the sampling edge through finite sequence or property wrappers, including wrappers with no formals. The leading assertion clock takes precedence over the scope default. Generated scopes preserve the declaration binding of the default clock when a child declares a signal of the same name. A later operand with an explicit clock establishes its own context for the calls that follow. [IEEE 1800-2017 §16.14.7](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=470)

The independent evaluator agreed on 1,216 classifications from 64 traces and 19 goals, with 500 replayed hits. The cases include opposite edges of one signal, a caller override, a handoff, and generated clocks with distinct physical signals under the same name. Two directed Property-Directed Reachability (PDR) proofs revalidated from source. The standalone Deletion Resolution Asymmetric Tautology (DRAT) checker accepted initiation, consecution, and safety for both. A deliberately false assertion produced a replayable failure. The previous build rejected the default syntax. The qualified build rejected a missing sampling context and conflicting starting edges. Earlier untyped and event-formal suites agreed on 896 and 768 further classifications.

The serial FIFO runs on both builds used the original RTL, assertions and manifest. All 25 input hashes matched. The configured budget was 192 MiB. The table reports status and peak Windows working set.

| Transitions | Previous build | Qualified build |
| --- | --- | --- |
| 10 | `BOUNDED_INCOMPLETE`, 20.25 MiB | `BOUNDED_INCOMPLETE`, 19.78 MiB |
| 16 | `BOUNDED_INCOMPLETE`, 23.28 MiB | `BOUNDED_INCOMPLETE`, 22.84 MiB |

A separate 16-transition run concurrent with the trace tests stopped at the Windows 512 MiB available-physical-memory reserve, with a 23.35 MiB peak working set and a 192 MiB effective private limit. The serial table reports the controlled rerun. Procedural clock inference, compound event expressions, and general branching multi-clock operands remain open.

### Cross-bin `with` and `matches` filters

Windows C++17 source build `09ab2bd9c2393da4ae39d261234b2cb31ec4ecb96ea0878f85dd7d544c36c07e` accepts these filters in the two-state `Q3A-P0-R0.10` static covergroup profile. A filter selects entire bin tuples during elaboration. The default policy requires one qualifying value tuple. A positive constant `matches N` requires at least `N` distinct value tuples, and `matches ($)` tests for the absence of a counterexample over the tuple values. A bin retains its original sampling guards and membership tests after selection. The filter uses the final value domain of an eligible transition bin. [IEEE 1800-2017 §19.6.1.2](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=575)

The implementation compiles each predicate once to Boolean Satisfiability (SAT) and caches the range or mask constraints for encountered bins. Numeric thresholds above one count projected solutions over the cross items, with blockers scoped to each candidate tuple. The parser accepts thresholds from 1 to 4096. Encoding and search limits produce source-located rejection. Division and remainder require a nonzero constant divisor. Queue-valued cross set expressions remain open.

- An independent Cartesian-product oracle agreed with 256 waveform samples across nine cross bins and seven additional samples across three transition cross bins. Cases covered signed arithmetic, overlapping bins, automatic retention, ignore and illegal selection, stacked filters, per-bin guards, positive counts and the universal threshold. The transition fixture counted an endpoint with a value distinct from the value that originally selected its bin.
- Canonical and shared Bounded Model Checking (BMC) and Property Directed Reachability (PDR) gave the same nine cross statuses. The separate 63-bit case selected subsets of wildcard bins without enumerating their value domains. Across the main, wide and transition fixtures, 25 source-backed cross bundles revalidated. The previous build rejected the `with` suffix. Negative cases for zero and excessive thresholds, an out-of-cross signal, and a runtime divisor were rejected.
- The earlier 256-sample multi-axis regression revalidated 30 bundles, plus a separate 64-axis bundle. The unchanged asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions with a 192 MiB configured private-memory cap. Peak working-set use was 19.86 and 22.69 MiB. All 25 original input hashes matched.

### Literal cross value sets

Windows C++17 build `0ecad7c5a1fdd976b4e6e7e7c4451e6b78e63f2b07b5602328a7abefc55e82a0` accepts literal queues of constant cross values in the two-state `Q3A-P0-R0.10` static profile. A tuple can use positional fields or name every coverpoint. The matcher converts fields to their coverpoint types, deduplicates the tuples, and indexes compatible bin coordinates by the values that actually occur in the source list. Numeric selectors count distinct values from that index. For `matches ($)`, each symbolic mask must be fully covered in its own column, and the selected rows must cover the exact Cartesian product. This checks large wildcard or range domains without expanding them. Filtered tuples retain their sampling predicates and witness attribution. [IEEE 1800-2017 §19.6.1.4](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=577)

- An independent enumerating oracle matched 15 cross-bin counts over 256 waveform samples. Canonical and shared Bounded Model Checking (BMC) and Property Directed Reachability (PDR) agreed on all 15 cross statuses and replayed source-backed witnesses. Directed cases covered named field reordering, truncation and fill values, duplicates after conversion, exclusion, an illegal bin, combined selectors, and a missing combination despite complete per-axis projections.
- The transition fixture used only final values when selecting a transition bin. The 63-bit fixture selected a whole range from a single listed value and correctly excluded that range under `matches ($)`. The three fixtures revalidated 36 bundles. Five malformed or unsupported inputs were rejected. The previous build rejected the literal queue.
- A scale probe used 1024 listed entries and a cross of 4096 candidate bin tuples. The three waveform samples produced the expected two hits. A 1025-entry control hit the existing assignment-pattern limit. The previous `with` regression also replayed all 25 bundles from its signed, wide and transition cases.

Asynchronous FIFO regression under a 192 MiB effective private-memory cap. All 25 original RTL, assertion and manifest digests matched. The table gives status and peak Windows working set.

| Transitions | Previous build | Qualified build |
| --- | --- | --- |
| 10 | `BOUNDED_INCOMPLETE`, 19.86 MiB | `BOUNDED_INCOMPLETE`, 19.95 MiB |
| 16 | `BOUNDED_INCOMPLETE`, 22.69 MiB | `BOUNDED_INCOMPLETE`, 23.06 MiB |

Computed queue expressions, queue-building functions, and type-wide aggregation remain open.

### Covergroup type coverage and static constructor arguments

Windows source build `de713e0e6e5e04e885e4d2ac4d1d5fc16fb95650c66d6042acd498f2093b4764` reports covergroup type scores under `coverage-sim`. With `type_option.merge_instances = 1`, scoped bin names form the union, hit counts are summed, and each item applies the highest instance `at_least` threshold. Point and cross type weights determine merged type coverage. With merging disabled, covergroup type coverage is the weighted average of its instance scores. Type weights aggregate the project-level metric `type_weighted_percent`. Type goals are reported independently of the measured score. [IEEE 1800-2017 §19.7 and §19.11.3](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=590)

Static constructor inputs accept positional integral constants, implicit logic types, signedness and trailing defaults. Instance-local constants feed bin definitions, sample guards and instance options. Type options resolve independently from constructor arguments. Reporting uses the existing per-bin sample counts and adds type aggregation after reading the waveform. Reference constructor arguments, computed runtime arguments and procedural type option assignments remain open.

- An independent rational arithmetic oracle matched a six-instance fixture with 13 sampled edges, different automatic bins, a cross and different instance weights and thresholds. The merged type scored 88.88888889%, and the independently averaged type scored 87.5%. The project type-weighted score was 88.54166667% and its instance-weighted score was 71.875%. A fallback-only type had no eligible denominator. Two illegal events stayed in the instance diagnostics and outside of the merged denominator.
- Switching the merge policy preserved all instance records and all 37 formal target verdicts. Two instance cross witnesses revalidated from source. The previous build rejected constructor parameters. Six controls rejected invalid merge values, nonconstant type options, missing and excess arguments, runtime actuals and duplicate type options. A separate sizing probe exercised explicit-direction reset, inherited signedness, packed bounds and a default that refers to a preceding formal.
- The prior score-goal and overlap regression passed. The literal cross-set regression matched its 256-sample oracle and revalidated 36 witness bundles.

Both FIFO comparisons used the original RTL, assertion and manifest inputs. All 25 SHA-256 digests matched. The effective private-memory cap was 192 MiB. The table gives status and peak Windows working set.

| Transitions | Previous build | Qualified build |
| --- | --- | --- |
| 10 | `BOUNDED_INCOMPLETE`, 19.95 MiB | `BOUNDED_INCOMPLETE`, 19.84 MiB |
| 16 | `BOUNDED_INCOMPLETE`, 23.06 MiB | `BOUNDED_INCOMPLETE`, 22.96 MiB |

### Synchronous abort operators in single-clock liveness

Windows C++17 source build `684156eb7b5919454e6afe0386496a3a002ea3c052eef36ab536497d48fcd9e8` accepts `sync_accept_on` and `sync_reject_on` around a complete liveness assertion. Both graph and symbolic Property Directed Reachability (PDR) consume the same sampled monitor. The monitor selects the outermost active guard, clears finite antecedent paths and delayed start stages on abort, and discharges active response obligations on acceptance. Rejection and already completed hold failures set a sticky bit. The verifier reconstructs the reduction from the source, including that bit in loop closure. A rejected attempt requires a fair continuation for the liveness violation verdict. [IEEE 1800-2017 §16.12.14](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=437)

- The independent attempt-by-attempt evaluator, explicit graph and symbolic engine agreed on 23 fixtures with 13 exclusions and 10 violating lassos. The suite covered suppression at launch, cancellation before a finite antecedent endpoint, delay-pipeline clearing, nonoverlap, simultaneous guard and terminal conditions, outermost priority, and a completed hold violation before acceptance.
- All 23 graph archives and all 23 symbolic witnesses revalidated. The independent Deletion Resolution Asymmetric Tautology (DRAT) checker accepted 42 obligations across the 13 exclusions and the separate no-fair-execution certificate. Value Change Dump (VCD) export showed the rejected sample, a later accepting sample, an acknowledgement that could no longer discharge the sticky failure, and the closing fair sample.
- The two negative syntax controls rejected asynchronous abort and a wrapper around a finite property in the liveness profile. The prior build rejected the synchronous wrapper. The 13 strong-until and nine delayed-eventual cases also passed on the qualified build.

Both asynchronous FIFO runs stayed within a 192 MiB effective limit. All 25 original RTL, assertion and manifest digests matched. The table shows status and peak Windows working set.

| Transitions | Previous build | Qualified build |
| --- | --- | --- |
| 10 | `BOUNDED_INCOMPLETE`, 19.84 MiB | `BOUNDED_INCOMPLETE`, 19.88 MiB |
| 16 | `BOUNDED_INCOMPLETE`, 22.96 MiB | `BOUNDED_INCOMPLETE`, 22.90 MiB |

Synchronous aborts nested inside a consequent, sampled-history guards, asynchronous abort, and a general multi-clock liveness model need separate qualification.

### Synchronous aborts within liveness consequents

Windows C++17 source build `4c34cf68cac0b9d1065d160e518dab2ada7327d161992ed160e37cface845229` accepts `sync_accept_on` and `sync_reject_on` around an unbounded implication consequent. These guards become eligible when the consequent starts. Finite antecedent paths and the additional launch tick of nonoverlapped implication remain under the outer property's scope. Once a consequent starts, the guard applies during the response delay and to pending responses. A reject affects active consequents, including those waiting for their earliest eligible response. An outer guard takes precedence over an inner guard at the same sample. [IEEE 1800-2017 §16.12.7 and §16.12.14](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=437)

- The explicit graph, Property Directed Reachability (PDR), and the independent attempt-by-attempt evaluator agreed on 28 verdicts. There were 15 exclusions and 13 violating lassos. Cases distinguished an unfinished antecedent, the first nonoverlapped sample, early acknowledgements, pending older requests, newly scheduled requests, nested guard priority, and completed hold failures.
- All 28 graph archives and 28 symbolic witnesses revalidated. The standalone Deletion Resolution Asymmetric Tautology (DRAT) checker accepted 48 obligations for the 15 exclusions and the separate no-fair-execution certificate. Value Change Dump (VCD) checks confirmed rejection on the first consequent sample and preservation of the failure through later acceptance. The prior build rejected the new syntax. Controls rejected asynchronous abort and a finite consequent with a liveness abort.
- The previous 23 outer-abort cases and nine delayed-eventual cases passed again. The asynchronous FIFO used its original RTL, assertion, and manifest with all 25 digests unchanged. The table gives the verdict and peak Windows working set with the 192 MiB configured and effective private-memory cap.

| Transitions | Previous build | Qualified build |
| --- | --- | --- |
| 10 | `BOUNDED_INCOMPLETE`, 19.88 MiB | `BOUNDED_INCOMPLETE`, 19.91 MiB |
| 16 | `BOUNDED_INCOMPLETE`, 22.90 MiB | `BOUNDED_INCOMPLETE`, 22.89 MiB |

Asynchronous aborts, sampled history in abort guards, and general multi-clock liveness remain open.

### Standalone strong eventually and response deadlines

Windows C++17 source build `382b14e1b01354ff0895f53c75809056ac14b4fa61fe1bda20f3e2165af15669` supports standalone `s_eventually` and Boolean response windows `s_eventually [m:n]` and `strong(##[m:n] ...)`. The window is inclusive, with constant bounds `0 <= m <= n <= 128`. A standalone assertion starts an obligation at each clock sample. Implication starts an obligation from each finite antecedent endpoint, shifting the start by one sample for `|=>`. The existing synchronous abort priorities apply, including on the deadline sample. [IEEE 1800-2017 §16.12.13](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=436)

The bounded monitor retains the first `m` samples in a delay line. Each matching response discharges all eligible requests, so the monitor tracks the oldest eligible request with a single age counter. An exact window requires no age counter. A constant true response can eliminate the whole window monitor when no consequent rejection depends on its lifetime. For the original `[128:128]` constant-response fixture, the full age-line candidate reached its 10,000-query Property Directed Reachability (PDR) cap. The qualified build completed the same input in 57 queries and revalidated the certificate and fair witness. A dynamic alternating response with a `[0:128]` window used one eight-bit age counter and qualified on both engines.

- The explicit graph engine, PDR and the independent attempt-by-attempt evaluator agreed on 30 fixtures with 17 exclusions and 13 violating lassos. All 30 graph archives and 30 symbolic witnesses revalidated. The standalone Deletion Resolution Asymmetric Tautology (DRAT) checker accepted 63 obligations across the main cases, both long-window cases, the exact original resource comparison, and the no-fair-execution certificate.
- Value Change Dump (VCD) checks showed the younger request missing its own deadline after the older request received an acknowledgement. A second trace showed a late accept preserving the already recorded failure. Controls rejected reversed or excessive bounds and a temporal response. The previous build rejected standalone strong eventually.
- All 28 consequent-abort cases, 23 outer-abort cases and nine delayed-eventual cases passed again. The asynchronous FIFO used the original RTL, assertion and manifest with all 25 digests unchanged. The table gives status and peak Windows working set under the configured and effective 192 MiB private-memory cap.

| Transitions | Previous build | Qualified build |
| --- | --- | --- |
| 10 | `BOUNDED_INCOMPLETE`, 19.91 MiB | `BOUNDED_INCOMPLETE`, 19.91 MiB |
| 16 | `BOUNDED_INCOMPLETE`, 22.89 MiB | `BOUNDED_INCOMPLETE`, 22.82 MiB |

This build was qualified for strong eventuality. The following milestone records weak eventuality.

### Boolean always windows and finite weak eventually

Windows C++17 source build `2aca98f4749b873af010a36fe4e9271145d2b45fb02412f61691e97a7b8b83ae` supports `eventually [m:n]`, `always`, `always [m:$]`, `always [m:n]`, and `s_always [m:n]` in `Q3A-LIVENESS-DEVELOPMENT`. The operand is a same-sample Boolean predicate on the assertion clock. Finite bounds are inclusive and limited to `0 <= m <= n <= 128`. The finite strong and weak variants agree under the profile's fair infinite execution semantics. Standalone assertions, finite antecedent endpoints, nonoverlapped starts, and the current synchronous abort rules share the lowering. [IEEE 1800-2017 §16.12](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=422)

The finite always monitor keeps the youngest eligible age in one counter and keeps the first `m` samples in a separate delay line. The unbounded always monitor needs one persistent eligibility bit after the delay. The eventual response monitor continues to keep the oldest unanswered eligible age. An exact window needs no age counter. The waveform distinguishes an always predicate failure from a response deadline miss.

- The explicit graph engine, Property Directed Reachability (PDR), and an independent evaluator of individual attempts agreed on all 30 fixtures, with 19 exclusions and 11 violating lassos. All 30 graph archives and all 30 symbolic witnesses revalidated. The standalone DRAT checker accepted 63 obligations, including the no-fair-execution certificate and the exact 128-sample proof.
- Directed windows confirmed that offset 128 is checked and offset 129 is outside `[0:128]`. Replay of overlapping requests marked the first failed eligible sample. Controls covered missing or illegal bounds, a temporal operand, and a build predating the new syntax.
- The previous 30 bounded-eventual and 28 consequent-abort cases passed again. The asynchronous FIFO retained all 25 input hashes. Both BMC bounds used an effective private-memory cap of 192 MiB. Memory below is peak Windows working set.

| Transitions | Previous build | Qualified build |
| --- | --- | --- |
| 10 | `BOUNDED_INCOMPLETE`, 19.91 MiB | `BOUNDED_INCOMPLETE`, 19.98 MiB |
| 16 | `BOUNDED_INCOMPLETE`, 22.82 MiB | `BOUNDED_INCOMPLETE`, 22.91 MiB |

Asynchronous aborts, general temporal response operands and multi-clock liveness remain open.

### Weak until and exact nexttime offsets

Windows C++17 source build `c5a20f1023f3de390661b086f4099442d0529793f99b51cd1f9014e2dd972fcc` extends `Q3A-LIVENESS-DEVELOPMENT` with `until`, `until_with`, `nexttime` and `s_nexttime`. It accepts same-clock Boolean operands in standalone assertions and implication consequents. Weak until shares the hold and termination monitor with strong until. Only the strong forms arm a lasso obligation for missing termination. Both `_with` forms require hold on the terminal sample. Nexttime defaults to one sample and accepts an explicit constant offset from 0 to 128, counted after any nonoverlapped implication shift. It uses the existing exact-window monitor without an age counter. [IEEE 1800-2017 §16.12.10](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=432) · [IEEE 1800-2017 §16.12.12](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=435)

- The independent evaluator, explicit graph engine, and Property Directed Reachability (PDR) agreed across 34 fixtures, with 20 exclusions and 14 violating lassos. The graph archives and PDR witnesses revalidated. The standalone DRAT checker accepted 60 obligations for exclusions, three for the no-fair-execution control and three for the constant-true offset-128 proof. Negative controls rejected invalid offsets and temporal operands.
- Regressions passed across 30 always/eventually cases, 28 consequent-abort cases, and 13 strong-until cases. The separate Event Mask profile retained both weak-until operators and matched 256 independent trace classifications plus seven directed traces. Its standalone and implication proofs and both bounded model checking replay modes passed.
- The asynchronous FIFO retained all 25 input hashes and an effective private-memory limit of 192 MiB. Both depths remained bounded incomplete. Memory below is peak Windows working set.

| Transitions | Previous build | Qualified build |
| --- | --- | --- |
| 10 | `BOUNDED_INCOMPLETE`, 19.98 MiB | `BOUNDED_INCOMPLETE`, 19.83 MiB |
| 16 | `BOUNDED_INCOMPLETE`, 22.91 MiB | `BOUNDED_INCOMPLETE`, 23.00 MiB |

The directed dynamic offset-15 case passed and its graph archive revalidated. Two dynamic offset-128 fixtures, one expected to violate and one expected to hold, exceeded the explicit graph's 30-bit packed-state cap. PDR reached the 10,000-query limit in both cases. A second run with 120,000 queries allowed, 25 seconds and 192 MiB timed out on both. The offset-128 result is qualified for the constant-true control only. Removing the packed-state limit and improving PDR on long delay lines remain open.

### Multiword explicit liveness state

Windows C++17 source build `c108e7a0a147f62f47dcb4b35c9666a35ec0185dd3d4339a23d31fd676f6cd3e` replaces the 30-bit explicit state key with packed words stored once per distinct design state. Each sample refers to that state by index, plus its packed input and obligation bit. The graph enumerates uninitialized register bits at frame zero and free inputs at each sampled state. The vertex, edge, candidate, memory, and deadline limits still apply. Short JSON lasso states remain numbers. State layouts over 53 bits use hexadecimal strings to preserve all bits in binary64-based readers.

| Original dynamic fixture | Previous graph | Qualified graph | Checked evidence |
| --- | --- | --- | --- |
| `nexttime [128] (phase == 127)` | `RESOURCE_LIMIT` | `VIOLATION`, 772 vertices | Reopened archive and waveform with failure at sample 128 |
| `s_nexttime [128] (phase == 128)` | `RESOURCE_LIMIT` | `NO_VIOLATION`, 768 vertices | Reopened exclusion and fair-run witness |

The two original fixtures have 137 registered bits after monitoring. Both remain at the 10,000-query limit with the symbolic PDR engine. An independent waveform and state check also verified a three-bit age counter starting at bit 63, and exact JSON round trips at 53 and 54 bits. Seven directed graph cases reopened, the legacy short lasso matched sample for sample, and vertex, edge, input, and initial enumeration limits were exercised. The existing 11 source-liveness and 34 nexttime/until cases passed on the final build. The latter also reran the independent DRAT checks.

All 25 input digests matched on the asynchronous FIFO. Peak Windows working set was 19.88 MiB at 10 transitions and 22.97 MiB at 16 transitions, with an effective private-memory limit of 192 MiB. Both returned `BOUNDED_INCOMPLETE`.

### Graph-guided symbolic liveness

Windows C++17 source build `3d53d5ed5da6468f87aa551eb15e5e6c9cff19abae5409ea94036d17f754ba4e` uses a capped explicit graph for selected long failure monitors. A violating lasso is replayed on the original transition model. When no failure request is reachable in the graph, constant state bits and implications from monitor stages to design state bits propose an invariant with the symbolic obligation and save registers clear. The canonical Property Directed Reachability (PDR) model accepts it only after all three independent proof checks. The graph bound does not establish safety. Setting `--bounded-probe-frames 0` runs without the graph and bounded SAT probes.

| Unchanged fixture | Previous symbolic run | Qualified symbolic run |
| --- | --- | --- |
| `nexttime [128] (phase == 127)` | `RESOURCE_LIMIT`, 10,000 PDR search queries | `VIOLATION`, 772 graph vertices, 132-sample witness, zero PDR search queries |
| `s_nexttime [128] (phase == 128)` | `RESOURCE_LIMIT`, 10,000 PDR search queries | `NO_VIOLATION`, 768 graph vertices, 1,027 candidate clauses certified, zero PDR search queries |

The first case's replay identified sample 128 as the failing sample. The archived witness reopened and exported a waveform. The second case's certificate independently passed the initiation, consecution and safety Deletion Resolution Asymmetric Tautology (DRAT) checks and reopened with the fair-run witness. On this run, the old PDR search spent 1.44 s and 1.36 s before its query limits. The new measured graph and replay phases took about 23 ms for the violating case. The new graph, replay, reduction and certification phases took about 148 ms for the nonviolating case. These phase timings exclude process startup and archive export.

Controls verified fallback when the optimization is disabled, the graph exhausts its allowance, or an environment-assumption-dependent candidate is not inductive on the canonical model. The rejected candidate published no certificate. Eleven direct source cases and 34 nexttime/until cases passed again. The asynchronous FIFO kept all 25 input hashes and returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions with peak working sets of 19.82 and 23.05 MiB under the effective 192 MiB cap.

### Nexttime with temporal operands and scoped synchronous aborts

Windows C++17 source build `3fcd14bd03ea666de1030c3df6b12bd5b771b07aa027118dc975166a63265d52` supports `nexttime` and `s_nexttime` over another nexttime, supported always or eventual operators, parenthesized Boolean until properties, and supported strong sequence forms. Synchronous aborts may appear before or after a delay, including around a single Boolean sample inside a shifted operand. The total consequent offset is capped at 128 samples. Nonoverlapped implication's separate sample is preserved. [IEEE 1800-2017 §§16.12.10 and 16.12.14](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=432)

The monitor retains one shared delay pipeline, with each stage cleared only by guards already in scope. Inner guards join the active set when their own operand begins. If guards fire together, the enclosing guard decides the outcome. A rejected stage contributes a latched failure without changing the scope of other launches. A constant true finite window with no effective rejecting consequent guard omits the whole delay pipeline.

- The independent attempt evaluator and both engines agreed on 41 cases, with 25 exclusions and 16 violations. All graph archives and symbolic witnesses revalidated. Controls rejected excessive combined offsets and unsupported sampled sequences.
- Four additional cases exercised total offset 128. Of the 137-bit dynamic cases, the required sample passed, a rejection in scope caused a replayed violation at sample 128, and a rejection before scope entry was ignored. These three cases completed through the graph-guided symbolic path with zero PDR search queries. The constant-true case retained only eight RTL state bits and certified via PDR.
- The standalone DRAT checker accepted 87 obligations across the main cases, the no-fair-execution control, and the long-window proofs. The earlier 34 nexttime/until cases passed again on both engines.
- The original asynchronous FIFO retained all 25 input hashes and the effective 192 MiB private-memory cap. Both 10 and 16 transitions returned `BOUNDED_INCOMPLETE`. Peak Windows working set was 19.83 and 22.90 MiB respectively.

General temporal Boolean composition, asynchronous aborts, and multiclock liveness remain open.

### Named properties inside liveness operands

Windows C++17 source build `7c0b0e792bf41cfadde8e33edac14dcb5ff50c1d267c956d7ef450ee0cbed26e` resolves parameterless module-local property references in standalone assertions, inside nexttime, and as implication consequents. Both the bare name and empty call work. Unclocked declarations inherit the caller's event. Explicit events must resolve to the same signal and edge. Child input aliases are checked against the physical top clock, and child properties resolve against their own module declarations. Caller-level and referenced synchronous aborts retain their respective priorities. [IEEE 1800-2017 §16.12.1](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=423)

- The explicit graph, Property Directed Reachability (PDR), and an independent evaluator agreed on all 29 named-operand cases, with 18 exclusions and 11 violations. The graph archives and symbolic witnesses reopened. Three hierarchy cases also passed, including child clock ports tied to the same top input and a differently defined property with the same name in the top module. Changing the second child clock to a different input was rejected.
- The standalone DRAT checker accepted 60 obligations across the named cases, the no-fair-execution control and the hierarchy proof. Negative controls included recursive aliases, a conflicting clock, a sampled shift exceeding 128, a nested implication, a nonempty argument list, a missing root clock and a declaration containing `disable iff`.
- All 41 inline temporal composition cases passed again. The repository's named SVA regression had an obsolete expectation that bounded `s_eventually` should be rejected. The fixture now expects `NO_VIOLATION` and all 21 cases passed.
- The unchanged asynchronous FIFO matched all 25 input hashes. At 10 and 16 transitions it returned `BOUNDED_INCOMPLETE`, with peak working sets of 20.03 and 23.04 MiB under the effective 192 MiB private-memory cap.

This evidence covers parameterless declarations in module scope and child-module port aliases. Typed property formals, generated liveness assertions, general Boolean temporal composition and multiclock liveness remain open.

### Generated single-clock liveness assertions

Windows C++17 source build `baee2a702e16798d8035520997fea229fa42ef3daeea8461a9a454a71e0cdf` accepts liveness assertions inside active generate-for, generate-if and generate-case branches in the top and child modules. The elaborated assertion retains its hierarchical label. Inline expressions use the active block's genvar, constants and signals. A named module property or sequence retains the declaration's bindings. A direct named assertion can use the clock at the declaration even when the generate block shadows its name. Generated children reuse recursive module lowering, with their local sampling clock mapped directly to the top clock. [IEEE 1800-2017 §27](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=787)

- Both engines matched the expected results for 22 elaborated assertions, with 18 exclusions and four violations. All graph archives and symbolic witnesses revalidated, and the standalone DRAT checker accepted 54 obligations. A replayed counterexample shows the failure in lane 3 using the module's offset and predicate despite same-named local declarations.
- Controls confirmed that inactive if- and case-generate branches could not be selected, and that a conflicting clock, an unresolved named property and an unclocked direct call were rejected. The preceding build rejected the generated fixture.
- The repository's 21 named SVA and safety-dispatch checks and the previous 29 named-operand cases passed. One witness reopen was initially stopped by the host physical-memory reserve and passed on retry against the same executable and artifact.

The unchanged asynchronous FIFO matched all 25 input hashes and returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions. Peak working set was 19.54 and 22.48 MiB under the effective 192 MiB private-memory cap. Named declarations local to a generate block, typed liveness property formals, and multiclock liveness remain open.

### Liveness declarations local to generate blocks

Windows C++17 source build `605615a8ef23a38d6a303087b7ae14c42cc25f982a7a8603f78ccab22d4cd723` supports parameterless property and sequence declarations in elaborated generate blocks. Each declaration is bound to the symbol environment of its generate instance. Lookup follows the active lexical ancestry. A caller in a descendant scope can shadow a signal, local parameter, property, sequence or clock name while the referenced declaration retains its bindings. Recursive calls use declaration identity so distinct declarations sharing a spelling are allowed. [IEEE 1800-2017 §§23.9 and 27](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=730)

- Both engines agreed with expected outcomes for 31 assertions in nested top and child generate blocks. There were 21 exclusions and 10 violations. Graph archives and PDR witnesses reopened, and the standalone DRAT checker accepted 63 obligations. The fixtures cover local declarations, module aliases, genvar and clock shadowing, and different bindings in parameterized child instances.
- Negative controls cover inactive and invisible declarations, recursive property and sequence aliases, duplicate names, a conflicting clock and a nested `disable iff`. The preceding build rejected the same generated declarations.
- The prior 22 generated-assertion cases and the four-state named-sequence regression passed. The four-state regression fixture now expects the parameter diagnostic emitted by both the baseline and the qualified build.

The unchanged asynchronous FIFO matched all 25 input hashes and returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions. Peak working set was 19.71 and 22.55 MiB with an effective private-memory cap of 192 MiB. Typed liveness formals, hierarchical references to declarations across sibling generate blocks, general Boolean temporal composition, and multiclock liveness remain open.

### Packed data formals in liveness properties

Windows development build `476f5c9a0eb285dcf03c9e8f0391576767efd64a279d4fbb613fa9faf5bfed57` specializes complete module-scope liveness property calls using the existing packed argument binder. Positional and named associations, omitted arguments with defaults, truncation, and signed extension retain the declared formal type. The call uses the declaration's clock or the assertion's explicit clock. A conflicting sampling clock is rejected. [IEEE 1800-2017 §§16.8 and 16.12.18](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=444)

The symbolic liveness reduction also preserves the signed type of references to source registers when saving and comparing a loop-closing state. The earlier Windows executable rejected the signed inline reference in its transition encoder. The rebuilt engine accepts both inline and specialized forms.

Six packed-formal cases matched their inline models and the expected graph and Property Directed Reachability verdicts. Five exclusions and one source-grounded counterexample revalidated. The standalone DRAT checker accepted all 15 exclusion obligations. An independent check decoded the violating trace and verified the pending request without a response along the loop. Slang accepted the syntax of all six cases. Five negative controls checked invalid actual associations, conflicting clocks and unsupported event formals. All 26 named-liveness and safety-dispatch checks, 31 Four-State suites, and the shared Windows CLI regression passed. Secure Ibex with `FPV_ON=1` regenerated the same model digest.

Parameterized calls nested inside a temporal operand and temporal or event formals remain open. The following Windows build extends complete calls to generate scopes.

### Packed liveness property calls in generate blocks

Windows development build `d1d123012012e5a675b5f8cdd3df5c8e0149ed0716b0dde2f1f0c50ba596469a` binds complete calls to module-declared packed liveness properties from generated assertions. Actual expressions are evaluated per elaborated instance, with genvar values and local signals in the caller scope. Default expressions and the declaration clock retain module scope, including when the caller uses the same names. A generate-local property can shadow the module declaration. Specialization defers alias elaboration to the selected generate branch.

Ten assertions in top-level and child generate blocks matched the equivalent inline properties. The explicit graph and symbolic Property Directed Reachability engines agreed on six exclusions and four violations. The graph evidence and symbolic witnesses reopened, and the standalone checker accepted 18 DRAT obligations. An independent inspection of the first pending sample confirmed the module default in two counterexamples and the locally declared property's separate trigger in two others. The three negative controls checked a conflicting shadowed clock, an unresolved actual in an active branch, and arguments supplied to a shadowing parameterless property. All 28 named-liveness and safety-dispatch checks, all 31 Four-State suites, and the shared Windows CLI regression passed. Secure Ibex with `FPV_ON=1` retained its serialized model digest.

See the following build for declarations and complete calls within the same generate block. Packed calls nested within temporal expressions remain open. This build has been qualified on Windows.

### Packed liveness declarations local to generate blocks

Windows development build `2c5bc4842a23eaa7e4db4da5bbc9525658c48820756cefa39d8f476779e343d0` specializes complete calls to packed liveness properties declared in the same generate scope as the assertion. Formal widths and defaults elaborate per active instance. The local type-width query and its packed alias are instantiated together, so the width uses the declaration's local parameters and genvar values. Module-scoped property calls retain their existing scope rules.

Ten checks in top-level and child generate blocks matched inline reference properties. The explicit graph and symbolic Property Directed Reachability engines agreed on six exclusions and four violations. Source-backed evidence reopened for each result, and the standalone checker accepted 18 DRAT obligations. The directed tests exercise different widths and defaults in two elaborated instances, and an unrelated property with the same name in a sibling block. Inspection of the failing trace confirmed that the local default value started the pending obligation. Slang accepted both source configurations. Negative cases checked an unknown named actual, duplicate assignment and a parameterized call from a descendant scope. All 31 liveness checks, 31 Four-State suites, and the shared CLI regression passed on Windows. Secure Ibex with `FPV_ON=1` regenerated its previous model digest.

The following build covers complete calls to properties in an enclosing generate block. Typed calls within temporal operands and native Linux/macOS qualification remain open.

### Packed liveness calls to enclosing generate declarations

Windows development build `7237e8383de4e960a17334a6981ebd772d9e0d2bfa1b2c4dd8f083e6006754ab` specializes a complete call from a nested generate block to a packed liveness declaration in its lexical ancestors. Width bounds, defaults, clock and free values in the property body retain the declaration's scope. Actual expressions retain the caller's scope. Local declarations with the same name resolve before inherited declarations.

Ten checks in top-level and child instances matched inline reference properties. The explicit graph and symbolic Property Directed Reachability engines agreed on four exclusions and six violations. The evidence reopened, and the standalone DRAT checker accepted all 12 exclusion obligations. Witness inspection showed that the outer default triggered on value 2 and the explicit inner actual triggered on value 1. The fixtures exercise width, default, clock and signal shadowing. Negative controls rejected an invalid formal name, a conflicting shadowed clock and an invisible sibling declaration. Slang elaborated both fixtures. All 34 liveness checks, 31 Four-State suites, and the shared CLI regression passed on Windows. Secure Ibex with `FPV_ON=1` retained its previous model digest.

Packed calls nested in temporal operands, and cross-scope specializations whose body refers to a generate-local named assertion declaration, remain open. The build has Windows evidence.

### Packed property calls within liveness operands

Windows development build `c4aa2cf6cacc0c12bed76fcc5daabe78d9173b6374146736722c797b38af9971` binds packed arguments in nested liveness property calls in module-scope assertions and module property declarations. The compiler specializes each occurrence into a declaration without formals and uses the existing temporal lowering to check its clock, sampling offset and response. Nested calls retain the argument position, association name and formal default. Cyclic specialization is rejected.

The explicit graph and symbolic Property Directed Reachability engines agreed with inline references on six cases: four exclusions and two violations. Both engines' artifacts reopened, and the standalone DRAT checker accepted all 12 exclusion obligations. Independent checks of the register updates and mismatch sample confirmed that the early and inverted expectations fail at their intended sample. Controls rejected an unknown named actual, a conflicting clock and a recursive property call. Slang accepted the fixture. All 37 named-liveness checks, 31 Four-State suites, and the shared Windows CLI regression passed. Secure Ibex with `FPV_ON=1` retained its model digest.

The following build extends nested packed calls to generated assertions and generate-local property bodies. Native Linux and macOS results for this build remain open.

### Nested packed liveness calls in generate blocks

Windows development build `8abcbff9c9387e546df44ba8fe11db8558d86c260c4b6839af62959de3c73678` elaborates nested packed calls in generated assertions and generate-local property bodies. The compiler materializes each nested operand in its call scope and preserves the clock and values of module-local, generate-local and lexically enclosing declarations. Actuals use the call scope. The explicit clock is checked against the clock resolved at the declaration.

Eighteen cases in top-level and child instances matched their inline references. The explicit graph and symbolic Property Directed Reachability engines agreed on 14 exclusions and four violations. All evidence reopened, and the standalone checker accepted 42 DRAT obligations. The directed traces independently confirmed the failing sample in both an early check and a mismatched captured default. A module-level call chain retained its own declaration despite a same-named generate-local property. Slang elaborated both source configurations. Negative controls rejected a conflicting clock, a recursive call and an unknown named actual. All 40 named-liveness checks, 31 Four-State suites, and the shared Windows CLI regression passed. Secure Ibex with `FPV_ON=1` retained its model digest.

The following build adds lexical binding for cross-scope bodies that refer to generate-local assertion declarations. Single-clock restrictions still apply. Native Linux and macOS qualification of this build remain open.

### Lexical assertion references from packed liveness properties

Windows development build `a136be0873ab38ccfbd1328f98fa8de2cda4db524e4547cb37c00d8c50a7d194` retains the declaration's lexical anchor when a packed liveness call is specialized from a descendant generate block. A sequence or property referenced by the body resolves at that anchor before searching enclosing scopes. Nested packed calls retain the same binding. This prevents names in the caller from replacing an unrelated source declaration.

Eight top-level and child checks matched inline references. The explicit graph and symbolic Property Directed Reachability engines agreed on six exclusions and two violations. Source-backed evidence reopened, and the standalone checker accepted 18 DRAT obligations. The tests cover a parameterless sequence, a parameterless property, a nested packed property, and an assertion two scopes below its declaration. The counterexample trace matched the expected register updates and response sample. An additional control confirmed that a local sequence can shadow a value in an ancestor. Recursive parameterless and parameterized declarations and a reference visible only from the caller were rejected.

All 43 named-liveness checks, 31 Four-State suites and the shared Windows CLI regression passed. Secure Ibex with `FPV_ON=1` retained its model digest. This qualification uses single-clock liveness. Native Linux and macOS qualification of this build remain open.

### Guarded exclusions in static functional coverage

Windows C++17 source build `802f7bdf6b99e870e9f00c5be47ce43ce391ebd900096cd556dcc03c5d3549ad` evaluates `iff` on `ignore_bins` and `illegal_bins` when sampling a value, transition endpoint or cross tuple. Unguarded exclusions still remove their matching values or tuples during elaboration. Guarded exclusions keep ordinary bins in the scoring denominator and suppress the matching sample or tuple only when enabled. An enabled illegal bin reports its hit even when an ignore bin also matches. A grouped cross can still hit through another eligible tuple. [IEEE 1800-2017 §§19.5–19.6](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=559)

- An independent waveform oracle agreed on 573 samples, 33 per-bin hit counters and six scoring denominators. The fixtures exercised value bins, automatic bins, overlapping transition segments and grouped crosses.
- Canonical and shared bounded model checking matched expected results in four directed cases. Source-backed replay validated the hit bundles and rejected an altered cross witness that included a suppressed tuple even after its hashes were recalculated.
- Property Directed Reachability reported `UNREACHABLE_PROVEN` for an ordinary bin whose exclusion is always enabled under the fixture assumptions. The certificate verifier accepted the proof.
- The earlier cross regression agreed across canonical BMC, shared BMC and PDR, matched nine cross-bin counts across 256 waveform samples and three transition-cross counts across seven samples, and revalidated 25 source-backed bundles.

All 25 original asynchronous FIFO inputs matched their SHA-256 hashes. The 10- and 16-transition runs returned `BOUNDED_INCOMPLETE` with peak working sets of 19.51 and 22.68 MiB under the effective 192 MiB private-memory cap. The preceding build measured 19.71 and 22.55 MiB with the same verdicts.

### Windows integration rerun for the M0–M4 plan

The same Windows development executable as the guarded-coverage qualification (SHA-256 `802f7bdf6b99e870e9f00c5be47ce43ce391ebd900096cd556dcc03c5d3549ad`) exercised four existing integration fixtures. The RTL, assertion sources and manifests were read in place.

| Fixture | New evidence |
| --- | --- |
| Secure Ibex with `FPV_ON=1`, `SecureIbex=1`, `WritebackStage=1`, `ResetAll=0` | The full model contains 1,091 signals, 944 combinational equations, 122 next-state equations, 103 assertions, six assumptions and four covers. The original `NextStateCheck_A` returned `BOUNDED_PASS` at two sampled steps under the binary asynchronous reset input policy. Source revalidation and the standalone DRAT checker accepted its obligation. At five steps, the fetch cover and the CSR write-data counterexample both replayed from source. The manifest digest matched the archived 107-property audit. |
| AXI2TLUL original Event Mask manifest | Canonical and incremental Bounded Model Checking reached `u_sva.c_tl_a_stall` at domain sample 8. Both witnesses replayed with no open assumption and had identical SHA-256 `724b9a44490e519114d6b624ee0f7fb0ee8f9a1ba87c67323b0b0892731a256a`. |
| 32-bit Gray encoder, original P2 reproducer | Property Directed Reachability returned `PROVEN`. The source-derived certificate revalidated, and the standalone checker accepted initiation, consecution and safety, with 1, 299 and 127 proof records respectively. Manifest and source-set identities matched the archived proof. |
| Two-cycle startup reset | At eight transitions, `a_fail` returned `BOUNDED_FAIL` and `c_reach` returned `COVERED`. Both bundles regenerated their queries, validated their nine-frame traces and reopened in strict source verification. |

The Secure Ibex CSR counterexample reproduces a previously recorded failure of `IbexCsrWdataIntKnown` at `ibex_core.sv:1170`. At sample 4, instruction `0xB0203873` reads the retirement counter `MINSTRET` while `wb_count_q` is X. At sample 5, `0xB0081FF3` writes the cycle counter `MCYCLE` from the preceding destination register. The trace shows an unknown low bit on `rf_wdata_fwd_wb` and on `csr_wdata_int` with `csr_we_int=1`. Inspect the writeback branch enabled by `ResetAll=0` at `ibex_wb_stage.sv:123–132`, and the CSR operation mux at `ibex_cs_registers.sv:830–834`. The trace establishes the RTL behavior under the existing four-state harness. Its relevance to the integrated core depends on the reset and environment contract. The VCD and independently reopened witness are preserved in the run evidence.

These targeted checks extend the Windows evidence. The follow-up Ibex sweep is recorded below. The full AXI2TLUL verification matrix and non-Windows qualification remain open.

### Five-step Secure Ibex assertion and cover sweep

The Windows integration executable ran all 107 targets from the current full-core model with `FPV_ON=1`, `WritebackStage=1`, `ResetAll=0` and the existing binary asynchronous reset input policy. Inventory matched the archived 107 targets by name and kind. Every verdict matched the archived five-step sweep. The result was 98 bounded passes, five source-replayed counterexamples and four reached, source-replayed covers. The application revalidated all 98 sampled proof queries from source. The standalone checker (SHA-256 `a1043730cc089d358579ea5b8a0e7643c50c5f8f6fd9491175295e7ecbc711e9`) accepted all 98 certificates under the current sampled four-state limits. The previous checker stopped at its smaller CNF clause ceiling. All nine witnesses passed source replay, and all 107 targets satisfied their verification checks. The checked per-target record SHA-256 is `9e876806846225544fc5698540e7f3350623aade8765a31a13138320beba6068`.

#### Focused rerun on the current Four-State build

Windows build `9221aa6824c14b3ea856e8128be449d17e1cba2f5e587c7b39dc4a56768fcf6c` regenerated the full `FPV_ON=1` model from the pinned writeback manifest. The model JSON matched the previously qualified model, with SHA-256 `ed16451e56cc3c765c597c8f2a814bcaabcfefb2aaba86c9188b08d682b0976b`. It contains 1,091 signals, 103 assertions, six assumptions, and four covers. Ten targets were rerun at five steps. All five earlier counterexamples and all four cover witnesses replayed from source. The native `NextStateCheck_A` again returned `BOUNDED_PASS`; its regenerated query matched and the standalone checker accepted its proof. All ten verdicts agreed with the previous sweep. The other 97 previously passing assertions retain the broader sweep evidence above. The earlier design and environment triage for the five counterexamples is recorded in [Secure Ibex writeback-state triage](#writeback-stage-counterexample-triage).

### CSR counter proof rerun

The Windows integration executable reran the existing extracted CSR harness with identical manifest and source-set identities. The `cycle_step`, `cycle_read`, `retire_step` and `retire_read` assertions each returned `PROVEN` and `PROOF_REVALIDATED`. The standalone checker accepted all 12 Property Directed Reachability obligations. The step proofs use the existing `cycle_ok` and `retire_ok` invariant signals. The read proofs check the corresponding visible CSR readback. These results apply to the extracted harness and its staged assumptions.

### AXI2TLUL archived Event Mask witness compatibility

The Windows development executable with SHA-256 `802f7bdf6b99e870e9f00c5be47ce43ce391ebd900096cd556dcc03c5d3549ad` proved `u_sva.as_tl_a_valid_stable` on the live AXI2TLUL manifest. Source revalidation accepted the proof. The standalone DRAT checker accepted initiation, consecution and safety, with one, two and one records respectively.

The same executable rejected the archived Event Mask witness for `RESET-SPEC-001` with `indexed trace: witness and model identities differ`. The archive and current lowering use identical manifest and source-set digests. The archived trace has 655 signals. Current lowering has 691, retaining all 655 names and widths and adding 36 combinational function-local signals materialized by the read and write request modules. Indexed replay checks the full dictionary and the schedule binds the exact transition model. This is a forward-compatibility issue for the old evidence format. The preserved event-hierarchical-read build (SHA-256 `195977cde9c09871ac15bdccdf2e23b53000c420a2b79738c521fe9f08741557`) revalidated the unchanged archive at global step 14.

A fresh 14-transition run of `as_literal_reset_clears_written_storage` on the frozen case returned `FAIL` and revalidated from source with closed assumptions. The new trace asserts reset at global step 7 and releases it at step 9. At step 9, the monitored outputs are zero, both queues are empty, and entry 0 still contains `0xffffffff`. The array is written in `m_vlsit_axi2tlul_store.sv:51–54` under `i_wr_en`. The assertion samples the first released clock edge in `axi2tlul_formal_wrapper.sv:409–418`. The result conflicts with an interpretation of REQ-RESET-001 that requires storage erasure. It does not establish protocol-visible leakage. The RTL and the archived witness were preserved.

A scratch build with function-local sharing disabled produced the archived signal dictionary. The archived values passed transition and property replay against that reconstructed model, then failed the exact schedule model hash check. The local-sharing change explains the dictionary rejection, and reproducing the old dictionary alone does not reconstruct the signed-off model.

The follow-up diagnostic distinguishes a wrong property, wrong frame bound and signal-count mismatch. On the Windows diagnostic build, archived replay reported 655 witness signals versus 691 model signals. A wrong-property control reported a property mismatch. A current trace with a deliberately replaced schedule model digest passed the dictionary check and was rejected at exact source-model verification. The current AXI2TLUL witness and both strict eight-transition startup-reset bundle checks still revalidated.

Future Event Mask evidence should record enough versioned lowering information to reconstruct the exact witness model across compiler changes. Keep exact schedule and dictionary checks for archived evidence. The original build and a fresh replay on the current build supply separate, verified paths for this case.

### Module-level let expressions in Event Mask

Windows development executable SHA-256 `c8104e92564d55e986d4fa67e6bc2b2c34fc9aec76daddfdb99c61a4590dd980` expands module-level `let` expressions in concurrent assertions, named property and sequence bodies, and continuous assignment expressions. The supported calls include uses from generate blocks, positional and named actuals, defaults, untyped and packed integral formals, and nested calls. Typed actuals use the existing packed cast path. Free names bind at the declaration and actuals bind in the caller. The assertion supplies the sampling clock to sampled functions inside the expression. [IEEE 1800-2017 §11.12](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=294)

- Twelve independently expressed assertion checks returned `PROVEN`. Source revalidation accepted all proofs and the standalone checker accepted all 36 obligations. Cases distinguish signedness, truncation, context sizing, lexical shadowing and inferred sampled history.
- The finite sequence cover and a deliberately false assertion revalidated as closed witnesses. Ten negative controls checked recursion, forward use, missing and malformed actuals, a conflicting name, unsupported declaration scope and two invalid temporal argument forms. The preceding build rejected the positive fixture.
- The Secure Ibex `FPV_ON=1` model was byte-identical to the model of the full 107-target audit. The existing AXI2TLUL backpressure witness reopened from source at sample 8.
- The unchanged asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions, using 19.65 and 22.86 MiB peak working set under the effective 192 MiB private-memory cap. All 25 original file hashes matched.

Procedural calls, declarations outside module scope, and event-typed or aggregate formals remain open.

### Procedural calls to module-level let expressions

Windows development executable SHA-256 `bdc73bd44bb68e6511be234575e3d607c697e2ce68aa5c1eac54ef5107968025` expands module-level `let` calls in supported procedural value expressions. These include ordinary assignments, conditions, case items, loop control and packed destination indices, as well as function and task bodies. Named actuals, typed formals and defaults use the same rules as concurrent assertions. Sampled-value functions in procedural or continuous assignment calls, and calls within assignment patterns, return an unsupported diagnostic.

The new generated-process control exposed a lexical binding defect. A blocking write to a generate-local `shared` caused the previous candidate to replay a false failure at global step 0 when a template's default argument referred to the separate module signal of the same name. Lowering now keeps the declaration-bound value separate from the generated process's blocking-write environment, then selects the declaring module signal when qualifying its name. The corrected combinational, clocked and latch cases all returned `PROVEN`.

- Eleven directed assertions returned `PROVEN`, and the standalone checker accepted all 33 obligations. A reached cover and a deliberate assertion failure replayed with closed assumptions. Negative controls rejected a sampled-value function in an ordinary value context, a call in an assignment pattern and a temporal actual.
- The preceding module-level `let` suite revalidated 12 proofs, 36 standalone obligations and two witnesses. The full-core Secure Ibex `FPV_ON=1` model is byte-identical to the model from the 107-target sweep. The AXI2TLUL backpressure witness, both eight-transition startup-reset bundles and the 32-bit Gray encoder proof all revalidated.
- With unchanged RTL, assertions and manifest, the asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions. Peak working sets were 20.11 and 23.00 MiB with an effective 192 MiB limit. All 25 original input hashes matched.

### Let expressions in assignment patterns

Windows development executable SHA-256 `efe21c0960dc353fe06cb25f1065e0a1725bcd800166c873083a2e16767c7ff8` expands `let` in runtime assignment patterns already supported by Event Mask. The rewrite preserves field names while rebasing the stored spans of positional, default, named, nested and expression-keyed entries. A template can return a pattern for a typed destination or receive a pattern as an untyped actual. The same expansion updates a size cast's width span when a template changes its token count.

A packed-struct-array test exposed a false failure in the first candidate. A generated local parameter shadowed the module constant referenced by `let` inside an index key. The key evaluator now uses the declaring scope for the marked tokens and keeps caller scope for actuals. The original property failed at sample 1 on the first candidate and returned `PROVEN` on the corrected build. Duplicate and out-of-range keys and sampled expressions in a procedural pattern are rejected.

- Ten directed assertions returned `PROVEN`. All 30 proof obligations passed the standalone checker. One cover and one deliberate failure replayed from source with closed assumptions.
- The preceding 23 module and procedural `let` assertions revalidated with 69 standalone obligations and four witnesses. The Secure Ibex `FPV_ON=1` model remains byte-identical to the model from the 107-target sweep. The AXI2TLUL backpressure witness revalidated at sample 8.
- The asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions with 20.25 and 23.21 MiB peak working set under an effective 192 MiB cap. All 25 input hashes matched.

### Let declarations local to generate blocks

Windows development executable SHA-256 `7013b6def4d27053aba0481dad9bce4d55b187dc6153b1d2f3587bfa79e680d2` accepts Event Mask `let` declarations scoped to a generate block. The frontend resolves the nearest declaration and keeps actual arguments in their calling scope. Elaboration binds template captures to the active declaring block for each instance, including signals, local parameters and genvars. When a captured signal and a caller name resolve to the same physical variable, a prior blocking write is visible through both. When they resolve to separate variables, the declaration's binding is retained. Package, checker and subroutine declarations and captures of generate-local subprograms remain open.

- Twelve assertions returned `PROVEN` and the standalone checker accepted all 36 obligations, with a reached cover and a deliberate failure replayed under closed assumptions. The cases include two generate loop iterations, nested templates with shadowed names and two child instances with different parameter values. Five invalid cases checked scope, duplicate names, recursion, declaration conflicts and forward use. The preceding build rejected the generated declarations.
- All 33 prior module, procedural and assignment-pattern assertions, 99 standalone obligations and six witnesses revalidated. The Secure Ibex model with `FPV_ON=1` remains byte-identical to the 107-target audit model. The AXI2TLUL backpressure witness revalidated at sample 8.
- The original asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions, using 20.19 and 23.31 MiB peak working set under the effective 192 MiB limit. All 25 original input hashes matched.

### Package let declarations and imports

Windows development executable SHA-256 `c084ba998cc2d1ba9e72ce7e0d9e493b0ad5d4d6e6155a6f450acd4eb18d2919` accepts package `let` declarations in Event Mask. The parser restores package templates across source files and reuses a stable packed-cast type identity. The consuming module can call a package template by qualification or import. Free names bind in the declaring package and actuals bind in the caller. Unqualified references can use an explicit import or an unambiguous wildcard import. A local name takes precedence over wildcard candidates. [IEEE 1800-2017 §11.12](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=294)

- Thirteen directed assertions returned `PROVEN` and the standalone checker accepted all 39 obligations. Tests covered multiple source files, cross-package forwarding, signed packed formals, package functions called from a template, defaults, source clock inference, and module and generate scopes with a shadowing name. The positive wildcard-shadow control used a local wire that matched two wildcard candidates. A reached cover and a deliberate failure replayed with closed assumptions.
- Negative controls rejected ambiguous wildcard use, a local declaration conflicting with an explicit import, a missing package member that was present only in the caller, a package namespace collision, and recursive template expansion. The preceding build rejected the package declarations.
- Forty-two prior module, procedural, pattern and generated `let` assertions revalidated with 126 standalone obligations and eight replayed witnesses. The Secure Ibex `FPV_ON=1` model remained byte-identical to the 107-target audit model. The AXI2TLUL backpressure witness and both eight-transition startup-reset bundles revalidated.
- The original asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions, with peak working sets of 20.25 and 23.48 MiB under the effective 192 MiB cap. All 25 original input hashes matched.

Calls inside package function bodies and declarations in checker or subroutine scopes remain open.

### Procedural let declarations and package function calls

Windows development executable SHA-256 `42cbd0a1f637bbde71da40ad31b9ef88da934382e42c63f6c5439e0246e7ffd1` accepts `let` declarations in automatic functions, automatic tasks and procedural blocks. The parser resolves uses through the lexical block, substitutes the template at the call site and removes the declaration marker before lowering. Substitution preserves the current value of a captured variable after a blocking assignment. Package function bodies can use package and local templates. The packed-cast identities of package templates use declaration order, so two included files with the same local template name and byte offset retain different types when restored into another source unit. The include-width test returned a false failure on the source-offset implementation and `PROVEN` with the corrected identities.

- Eleven directed assertions returned `PROVEN`. The standalone checker accepted 33 obligations. A reached cover and a deliberate failure replayed from source. Six invalid cases checked recursion, duplicate declarations, name conflicts, use before declaration, sibling-scope visibility and sampled use in a procedural expression.
- All 54 earlier module, procedural-call, pattern, generate and package tests returned `PROVEN`, with 162 checked obligations and ten replayed witnesses. Four additional archived generated-child and wildcard-shadow proofs revalidated. Secure Ibex with `FPV_ON=1` lowered to the identical model from the 107-property sweep, and the AXI2TLUL witness revalidated at sample 8.
- The original asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions, with peak working sets of 20.25 and 23.41 MiB under the effective 192 MiB cap. All 25 input hashes matched.

Checker declarations and captures of generate-local subprograms remain open.

### Static checkers in Event Mask

Windows development executable SHA-256 `08699cb3af11d467307354640d900548642ddf88529e8d2aaf5a437828538057` parses compilation-unit `checker/endchecker` declarations with packed logic inputs. Each static instance resolves connections and assertion scope independently. An assertion can declare its own edge or inherit the checker's default clocking. The frontend preserves source locations and checker labels in elaborated property names. The elaborator rejects a checker as project top or as an active bind target. The currently qualified profile covers direct instantiation and hierarchical bind with explicit clock signals. Event-typed and untyped formals, inferred checker context, nested checker declarations and procedural checker support remain open. [IEEE 1800-2017 §17](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=487)

- The separate-source fixture reported seven named checks. Direct, bound and falling-edge assertions returned `PROVEN`, including a reset-only mismatch masked by the checker's default disable condition. Independent DRAT validation accepted all nine obligations. One cover and one intentional failure replayed with closed assumptions. Five controls rejected an event formal, an output formal, a procedural body item, a checker top and checker syntax in the four-state profile.
- Eleven preceding let assertions and 33 independent proof obligations revalidated, along with two witnesses. The full Secure Ibex model from the five-step sweep retained the same SHA-256. The existing AXI2TLUL cover witness revalidated at domain sample 8.
- The original asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions. Peak working sets were 20.46 and 23.89 MiB under the effective 192 MiB cap. All 25 original input hashes matched.

### Explicit event inputs on static checkers

Windows development executable SHA-256 `2f132057745464ed849aad088b966f94a396268d85ac95f6263fdba5f5f8929d` binds checker `event` formals to explicit `posedge` or `negedge` events on visible single-bit signals. An event formal provides the leading sampling event of an assertion, named property or default clocking block. A falling binding uses a one-bit inverted clock proxy, which Event Mask canonicalizes to the original clock and falling domain. The event formal is unavailable as a packed data value. Direct instances and hierarchical binds use caller scope for the clock actual. Lists, qualified events, inferred defaults, and use as nested sequence handoff events remain open. [IEEE 1800-2017 §§17.2–17.3](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=487)

- Nine assertions returned `PROVEN`, with all 27 obligations independently checked. Coverage includes distinct rising and falling instances, two events on one checker, a named property, and a checker bound to a child instance. Two assertions checked the sampled clock level immediately before the selected edge. Both covers and one deliberate mismatch replayed from source with the expected domain. Six controls rejected a raw signal without an edge, a wide clock, an extra edge operator on an event, an event actual for a logic input, an inferred default and a data read of the event.
- Three preceding static-checker proofs and all nine obligations revalidated. Both preceding witnesses revalidated, and the User Guide example registered `monitor.a_payload` on the rising domain. The Secure Ibex model with `FPV_ON=1` retained the identical digest. The original AXI2TLUL stall cover witness revalidated at domain sample 8.
- The unchanged asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions. Peak working sets were 20.63 and 23.68 MiB under an effective 192 MiB limit. All 25 input hashes matched.

### Inferred sampling clocks on static checkers

Windows development executable SHA-256 `92830226e107a6262206784cf58c36cd6ef62fe8177e431c41dae648f91c4066` supports `event sample = $inferred_clock` on static Event Mask checkers. Omitted and empty actuals use the effective default clocking of the instantiating scope. A bind uses the target module's default clocking. An explicit edge actual takes precedence. Clock identity is resolved at the default declaration, preserving an outer clock when an inner generate block shadows its name. If the instance context lacks a scalar default clocking, elaboration reports an error. The profile still excludes checker `$inferred_disable`, procedural checker instances and event lists. [IEEE 1800-2017 §17.4](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=491)

- Eight directed assertions returned `PROVEN`, with 24 independently checked obligations. Cases cover direct instantiation, both forms of omission, explicit override, defaults declared after their instances, generate shadowing with distinct clocks, and separate-source binds to the top and a child. One cover and one deliberate failure replayed on the inferred falling domain. Four invalid configurations were rejected.
- All nine explicit-event checker proofs with 27 independent obligations and three witnesses revalidated. The executable also reopened both startup-reset bundles at eight transitions with strict source checks, preserved the Secure Ibex full model digest with `FPV_ON=1`, and revalidated the AXI2TLUL stall cover at sample 8. The bilingual User Guide's example registered `monitor.a_payload` on the intended rising edge.
- The unchanged asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions with peak working sets of 20.88 and 24.12 MiB under the 192 MiB cap. All 25 original input hashes matched.

### Inferred disable expressions on static checkers

Windows development executable SHA-256 `646b41ed3fcca0eacffde7e5fcd94d14b32c246177465bdbaf0d56ec135e43b0` supports `$inferred_disable` as a packed logic input default on Event Mask checkers. An omitted actual uses the effective default disable expression in the static instance's context. The parent expression binds in its declaration scope, including a `let` defined in a generate block. The checker uses zero when the context has no default disable. An explicit actual overrides the context, and an inferred expression must match the input width. The expression retains sampled-value operators and uses the existing asynchronous cancellation monitor when substituted into `disable iff`. [IEEE 1800-2017 §16.14.7](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=470) · [IEEE 1800-2017 §17.4](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=491)

- Five assertions returned `PROVEN` and the independent checker accepted 15 obligations. They cover a disable pulse between rising edges, an explicit `$sampled` guard, an empty named actual, generate-local shadowing and a bound child instance. Four covers and two expected counterexamples replayed with closed assumptions. The cover with two reachable rising edges and the explicit override failure also replayed with incremental search. An invalid width and the wrong event default kind were rejected.
- The preceding eight clock-inference proofs and their 24 obligations revalidated, together with both witnesses. Both startup-reset bundles reopened with strict source checks. Secure Ibex with `FPV_ON=1` retained its full-model digest, and the original AXI2TLUL stall cover replayed at domain sample 8.
- The unchanged asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions. Peak working sets were 20.61 and 23.73 MiB under the 192 MiB cap. All 25 input hashes matched.

### AXI2TLUL integrated matrix and closed Event Mask witnesses

The unchanged `example/axi2tlul-eventmask.q3a` inventory has 36 assertions, 15 covers and 3 assumptions. The Windows audit retained the original 12 source files and manifest (13 matching SHA-256 digests), including 10 RTL implementation files. The source-set digest was `aefb5d642047174e1e207ee37b93784b98912019b65a62cba8420b52603e3e1d`.

| Run on the original Event Mask manifest | Assertions | Covers |
| --- | --- | --- |
| Baseline incremental BMC, 8 transitions | 1 source-replayed failure, 33 bounded incomplete, 2 timeouts | 9 closed witnesses and 6 pending-assumption witnesses |
| Closed-witness incremental BMC, 8 transitions | 1 source-replayed failure, 32 bounded incomplete, 3 timeouts | All 15 covers reached with closed assumptions and replayed |
| Baseline Property Directed Reachability (PDR) | 13 independently verified unbounded proofs (39 DRAT obligations), 23 search timeouts | — |

Each matrix query used a 12-second deadline and a 192 MiB private-memory ceiling. Peak working set was 39.45 MiB for baseline bounded search and 38.16 MiB after the fix. These are measurements from separate runs. The timer-limited rows do not establish relative speed. The three assumptions constrain the environment and are excluded from the 51 targets. The test plan's focused harnesses, configuration sweeps and other known unresolved requirements are outside this integrated-manifest matrix.

The baseline picked an arbitrary satisfying witness and returned it even when an assumption was pending at the final encoded frame. The new search retries only when the first witness has an open assumption. It asks the same bounded formula for a hit or violation with all assumption-boundary flags clear, using a temporary query selector. It falls back to the original open witness if the closure query returns unsatisfiable or unknown. On Windows build SHA-256 `a0bc5bdd6ffae631e33f18ffb5afeeb67b3394b4f20e93c00ad5e1cc09a2f14`, canonical search also closed and replayed all six former pending covers at 16 transitions without stimulus constraints. An independent fixture forced its request at the last frame and retained the legitimately open verdict. The fixture's assertion counterexample replayed closed through both canonical and incremental search.

The unchanged asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions in isolated runs under the effective 192 MiB cap. Peak working sets were 20.64 and 23.71 MiB and all 25 input digests matched. A concurrent first attempt at 16 transitions reported `RESOURCE_LIMIT` when host-available physical memory crossed the reserve, despite peak working set of 23.75 MiB. The serial qualification retained that interruption record separately.

#### AXI2TLUL-GET-MASK-001 — unaligned read maps to a partial Get

`example/verification/axi2tlul_sva_eventmask.sv:395` reported a source-replayed counterexample on the unchanged bridge. Both canonical and incremental BMC reproduced it. A separate constrained fixture preserved byte-identical copies of the RTL and original assertion sources, adding only a stimulus restriction and a scratch manifest. On that trace, the Advanced eXtensible Interface (AXI) read-address handshake at global step 3 accepts `ARADDR=0x00000001`, `ARLEN=0` (one beat), `ARSIZE=2` (four bytes), and `ARBURST=INCR`. Global step 4 (clock sample 3) handshakes a TileLink Uncached Lightweight (TL-UL) Get with `a_opcode=4`, `a_address=0x00000000`, `a_size=2` and `a_mask=4'b1110`. For this aligned four-byte Get, the all-active-lanes rule expects `4'b1111`. No response-side failure was measured. The retained witness includes `trace.vcd` with SHA-256 `fa5dea801f2c3bfbe3868e13682d655862ba0227ac1167d0b8b4a94357b2e350`. [TileLink 1.8.1 §4.5](https://starfivetech.com/uploads/tilelink_spec_1.8.1.pdf#page=26)

The suspected RTL is `example/design/rtl/m_vlsit_axi2tlul_rd_req.sv:183–189` and `:293–295`. The block aligns `o_req_addr` and keeps `o_req_size`, but `lo = first ? off : aoff` starts the first-beat mask at the unaligned address. The arbiter forwards the mask through `m_vlsit_axi2tlul_arb.sv:218` and `:141`. The mask therefore follows the bridge's stated partial-mask mapping in `REQ-FUNC-004` and the unaligned-INCR row of its specification. This is a conformance conflict between that mapping and the TileLink 1.8.1 active-lane rule. Device behavior depends on the integrated endpoint's policy. A change should first settle whether to reject such reads, split them into legal Get operations and assemble the result, or allow an aligned full-region read where the target explicitly permits the extra byte access. The original RTL, assertion and manifest were preserved.

### Automatic source invariants for Event Mask PDR

Windows build SHA-256 `9be2f6b86df8792d141fb732c32c981369791bd238dcba41bd77f75a7e0c0d1b` can try the named one-bit predicate of a direct Event Mask assertion as a source invariant. It recognizes the predicate behind the generated edge and disable guards. Before publishing a proof, it checks environment feasibility, initiation, preservation and safety. An insufficient candidate falls back to general Property Directed Reachability (PDR). Automatic selection can be regenerated from the original source at revalidation, while the existing explicit `--invariant-signal` route remains available.

| Integrated AXI2TLUL property | Baseline | Automatic source invariant |
| --- | --- | --- |
| `u_sva.as_axi_r_hold_reference` | `TIMEOUT` after 12.032 s in PDR search | `PROVEN` in 0.782 s, 31.32 MiB peak working set |
| `u_sva.as_tl_a_hold_reference` | `TIMEOUT` after 12.047 s in PDR search | `PROVEN` in 1.406 s, 31.30 MiB peak working set |

The serial runs used the original manifest, a 12-second deadline, a 192 MiB private-memory ceiling and the same source-set digest. Both proofs reopened without an invariant flag and all six obligations passed the standalone DRAT checker. Three additional directed proofs exercised automatic success, fallback on a non-inductive predicate, and the explicit feasibility path. Their nine obligations passed the standalone checker. A deliberately false property still returned a source-revalidated counterexample, a tampered invariant identity was rejected, and the archived 32-bit Gray proof revalidated. This qualification covers two reference assertions. Related temporal assertions and other previously timed-out properties need their own results.

The original FIFO inputs retained all 25 hashes. Incremental BMC returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions with an effective 192 MiB cap and peak working sets of 20.61 and 23.73 MiB.

### Automatic induction for sampled history predicates

The source-defined AXI R and TileLink A hold invariants proved previously do not by themselves imply the original temporal assertions. Explicit guided runs returned `INCONCLUSIVE` at the safety obligation because the source hold monitor and the `$past` monitor have distinct state. An experimental four-bit partition of the original property also timed out on both integrated targets at the same 12-second deadline. The partition was removed from the implementation.

Windows executable SHA-256 `095d3b50f9377aacbca6dab7f0b394cf0d07a60f56a0e2e40c0c5ce4d8704397` reconstructs a stronger candidate from the history assertion body behind the generated Event Mask sampling and disable guards. It checks induction on that candidate and checks safety against the unchanged original assertion. All obligations use the original transition relation and source manifest. The verifier reconstructs the candidate and its queries from the source. Candidate failure falls back to general PDR.

| Original integrated AXI2TLUL assertion | Baseline, 12 s limit | History candidate, 12 s limit |
| --- | --- | --- |
| `u_sva.as_axi_r_stable` | `TIMEOUT` | `PROVEN` in 1.328 s, 31.62 MiB |
| `u_sva.as_tl_a_data_stable` | `TIMEOUT` | `PROVEN` in 1.297 s, 30.82 MiB |
| `u_sva.as_tl_a_addr_stable` | `TIMEOUT` | `PROVEN` in 2.000 s, 31.59 MiB |
| `u_sva.as_axi_b_stable` | `PROVEN` | `PROVEN` in 2.016 s, 31.46 MiB |
| `u_sva.as_tl_a_user_stable` | `PROVEN` | `PROVEN` in 1.766 s, 31.56 MiB |

All five new certificates reopened against source without a manual invariant flag. The standalone DRAT checker accepted all 15 obligations. Peak working set is shown for the new runs, with a 192 MiB private-memory cap. A 21-bit fixture proved two assertions, including a general PDR fallback, and replayed a deliberate high-bit counterexample. All six fixture proof obligations passed the standalone checker. The archived 32-bit Gray proof reopened successfully. Each byte of the original AXI2TLUL RTL, assertions and manifest was preserved.

The unchanged asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions under the effective 192 MiB private-memory cap, with peak working sets of 20.81 and 23.80 MiB. All 25 original input digests matched.

### Multi-clock direct liveness in Event Mask

Windows development executable SHA-256 `37d985a759a134b763b6a2370c42c6f39dc8fe8f95467de36e93e40cd68db3b5` samples direct request and response signals on independently selected clock domains. It reuses the existing global-step Event Mask lowering and applies the corresponding event masks to each predicate. The liveness monitor permits a response on the same global step as a newly sampled request. The user may require a domain edge to recur infinitely often using `--fair-clock`. No clock-fairness condition is added implicitly. Evidence binds the clocked predicates to the regenerated transition model and the selected fairness conditions.

| Case | Exact graph, symbolic engine and independent oracle |
| --- | --- |
| Destination clock fair, both clocks fair, or destination falling edge fair | `NO_VIOLATION` in all three cases |
| No clock fairness, fairness on the request clock only, or a starved falling-edge destination | `VIOLATION` in all three cases |
| Required destination edge prohibited by an assumption | `NO_FAIR_EXECUTION` |

All seven graph archives reopened. The symbolic verifier replayed three source-grounded loops and exported three VCD files. The standalone DRAT checker accepted all 12 obligations for the four symbolic exclusion certificates. A witness reopened with the wrong response domain was rejected. Invalid domains, missing domains and repeated justice conditions were also rejected. The existing source-liveness suite, 21 named single-clock cases, evidence-tamper checks, and VCD round trips passed. This qualification uses direct-signal queries. Named multi-clock SVA and full procedural checker semantics remain open.

A syntax-only compile also passed with Liveness enabled and Event Mask disabled. The original asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions. Peak working sets were 20.80 and 23.82 MiB under the effective 192 MiB cap, with all 25 original input digests unchanged.

### Named multi-clock assertions in Event Mask

Windows development build SHA-256 `16c0f3c2b8119490ba7f8b3810ff005b3cfe5d5c0467a48bd8b38e5c222bde15` accepts a finite single-clock antecedent and an explicitly clocked Boolean `s_eventually` response in a named assertion. An overlapped handoff can use a simultaneous destination edge. A nonoverlapped handoff requires a strictly later destination edge. The outer `disable iff` clears active antecedent matches and discharges response obligations, including between clock edges. Clock fairness is supplied explicitly. [IEEE 1800-2017 §16.13](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=449)

Seven directed cases agreed between the graph and symbolic engines. The verifier reopened seven graph archives and three symbolic counterexamples and exported all three VCDs. The standalone checker accepted 12 DRAT obligations across the four exclusion proofs. Scenarios exercised falling-edge response sampling, starvation, finite multi-sample activation, asynchronous cancellation, and both implication forms with coincident alias clocks. The User Guide example produced `NO_VIOLATION` with destination clock fairness. The AXI2TLUL stall cover replayed at domain sample 8 with closed assumptions. Secure Ibex with `FPV_ON=1` retained the existing lowered model SHA-256.

The original asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions with peak working sets of 20.76 and 23.75 MiB under the effective 192 MiB cap. All 25 original input digests matched.

### Destination-clock response delays in Event Mask

Windows development build SHA-256 `804f18b05c8e6666bdc06640e29ee22adf73ed153bb8d9c3ae8a0d87322183f4` accepts an explicitly clocked Boolean `s_eventually[minimum:$]` consequent in a named assertion. The lower bound is measured in destination samples from the clock handoff. `|->` can start on a coincident edge, while `|=>` starts on a strictly later edge. The obligation is tracked from the source match so a clock that stops before the minimum delay can still produce a counterexample. No clock fairness is implicit. [IEEE 1800-2017 §16.13](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=449)

A free selector observes one arbitrary attempt. For a positive minimum, the reduction stores one selection bit and a saturating age counter requiring at most eight bits. Any failing attempt can be selected, including when requests overlap. The liveness query materializes the delay monitor only for the selected assertion. Other source assumptions, clock domains and the RTL transition relation retain their semantics.

The explicit graph and symbolic engines agreed on 10 directed cases. The verifier reopened all 10 graph archives and all four violating loops and exported a VCD for each loop. The standalone checker accepted 18 DRAT obligations for six exclusion certificates. Separate graph tests accepted offsets 0 and 128 and rejected offset 129 and finite upper bounds with targeted diagnostics. The seven prior named multi-clock cases, 11 single-clock RTL cases, 21 named single-clock and dispatch cases, archived evidence checks and three VCD round trips passed.

The asynchronous FIFO again returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions. Its peak working sets were 20.83 and 24.08 MiB under the configured 192 MiB cap. All 25 original input digests matched.

### Finite destination-clock response windows in Event Mask

Windows development build SHA-256 `1e3bcd3ac9914e8b8136d9ed2c73cb5136b488c3c8199df9fca32338dccfc625` accepts an explicitly clocked Boolean `s_eventually[m:n]` consequent in Event Mask liveness, with constant inclusive bounds `0 <= m <= n <= 128`. The existing single-attempt observer counts eligible destination edges and saturates at `n+1`. A response is eligible through offset `n`. A completed miss remains a violation after a later response or abort. An outer asynchronous `disable iff` can still cancel the open obligation. When the destination stops before a qualifying response, a fair infinite execution may still violate the strong property. The query retains the existing Event Mask rules for dependencies in async guards. [IEEE 1800-2017 §§16.12.7, 16.12.13](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=437)

The explicit graph and symbolic engines agreed on 13 directed cases. Eight no-violation results yielded 24 independently accepted DRAT obligations. The five violating loops replayed and exported to VCD. Cases included response at both endpoints, early and late response, strict and overlapping zero windows, an abort on the deadline and an abort after the miss. An independent sampled-time oracle agreed with 100 graph queries across both implication operators and small finite windows. Three additional boundary probes accepted the upper limit and checked the diagnostics for reversed or out-of-range bounds.

The 10 previous unbounded multi-clock cases, 21 named liveness cases, 11 RTL liveness cases, archived evidence validation and three Value Change Dump (VCD) round trips passed. The asynchronous FIFO again returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions, with peak working sets of 20.75 and 24.18 MiB under the effective 192 MiB cap. All 25 original input digests matched.

### Implicit coverpoints in static crosses

Windows source build SHA-256 `06ead347f51d570aaecc86d93e6da672fcaac179f553181fc1b91e95b14082b2` accepts bare packed integral signals as cross axes in the two-state `Q3A-P0-R0.10` static coverage profile. Unresolved axis names must identify a signal in the covergroup scope. A declared point takes precedence over implicit creation. An implicit point reuses the existing automatic-bin generator and contributes once per instance even when shared across crosses. It retains the signal's signedness, enum identity and packed metadata. Cross tuple order follows the cross declaration. [IEEE 1800-2017 §19.6](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=570)

The pre-change build rejected a cross with bare signal axes. On the new build, an independent Cartesian-product oracle matched 128 waveform samples and every bin count across eight score items. The counterpart with explicit declarations produced identical counts. The qualification covered signed automatic ranges, sparse enum members, name reuse across crosses, a later explicit declaration, mixed axes, a universal `with` selector, ignored tuples, and a guarded illegal tuple. Canonical and shared Bounded Model Checking (BMC) and Property Directed Reachability (PDR) agreed on 20 eligible hits, one exclusion, one illegal hit and no unknown result. All 36 cross bundles revalidated from source, with bin attribution checked for every witness. Unknown items, constant identifiers, expressions used directly as axes, and duplicate axes were rejected.

The existing explicit multi-axis, automatic-bin and cross-filter suites retained their prior counts and verdicts. They revalidated 30, 56 and 25 bundles respectively. The separate 64-axis cross bundle also revalidated.

### Static coverage in the Event Mask synthesis profile

Windows development build SHA-256 `3b107cb52727ae5d89e34dc81f0d8469cc22c4b96c67d7fc962e3e11122e4ec1` uses the existing static-bin elaboration in Event Mask projects. Each top-level covergroup retains its positive-edge input sampling domain, including a clock used only by a covergroup. Transition histories include the sampling clock in their cache key. Only a qualified sample in that domain updates a history or its valid bits. The property inventory reports generated target names and domain; each target can use the existing event BMC and PDR paths.

A control model used the same sampled value and gate in two clock domains with asynchronous-reset RTL. The left transition cross produced witnesses under both canonical and incremental BMC. The right transition was absent at eight transitions and PDR proved it unreachable under its domain assumption. The verifier regenerated that proof, and the standalone checker accepted its initiation, consecution and safety obligations. A third covergroup on a clock with no RTL process also produced a witness. Independent waveform checks used the event masks and sampled values.

A scratch verification wrapper added coverage to the AXI2TLUL example. Four targets reached with closed assumptions at global step 16 and destination sample 15. The goals covered Get, PutFullData, PutPartialData and a Get whose previous qualified sample was stalled. All four witnesses revalidated from source. Independent waveform checks confirmed the opcodes, handshakes, qualified samples and transition history. Peak working sets ranged from 38.96 to 39.38 MiB with a configured 192 MiB cap. All original project inputs retained their SHA-256 digests. Only the scratch wrapper gained the covergroup.

The two-state product regression matched 128 waveform samples and revalidated 36 cross bundles. The original asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions with peak working sets of 20.82 and 23.85 MiB, respectively. All 25 FIFO input digests matched. Aggregate event coverage and source-backed cross-tuple attribution in event witness files remain open.

### Aggregate Event Mask reachability coverage

Windows development build SHA-256 `b87c0020cf6aac3935b4a33e474deaf4268d3edd374a99dbd1d82e31cb58806a` extends the `coverage` command to Event Mask synthesis with canonical and incremental Bounded Model Checking (BMC), plus Property Directed Reachability (PDR). The command loads and lowers the source project once, then runs each target sequentially with the requested bound, deadline and memory budget. It reuses the individual event proof and witness pathways. The report includes the domain and evidence directory for decisive results. A conclusive BMC miss maps to `UNREACHED_WITHIN_BOUND`. PDR exclusions with certificates map to `UNREACHABLE_PROVEN`. A timeout, incomplete bound or pending assumption yields `UNKNOWN`. Illegal hits and excluded bins stay out of the eligible denominator.

The two-clock control returned 9 of 11 eligible hits, one excluded bin, and a separate illegal hit in all three modes. The two remaining eligible bins were not reached by either bounded search and were proved unreachable by PDR. The aggregate runs produced 41 source-replayed witnesses and two source-revalidated certificates. The standalone checker accepted six DRAT obligations. The AXI2TLUL coverage wrapper contributed 11 of those witnesses. All 11 bins hit by the 16-transition bound under the 192 MiB limit without open assumptions. A one-millisecond per-target run on the same project reported 11 `UNKNOWN` outcomes with an explicit `TIMEOUT` reason.

The two-state product regression again matched 128 waveform samples and revalidated 36 cross bundles across its existing three modes. Event-specific search options are checked against the selected engine and profile. Event witness attribution to individual cross tuples and Event Mask waveform scoring remain open.

### Replay-verified Event Mask cross tuples

Windows development build SHA-256 `1ef517e2f46d53dcc4d3851bc22d5cd90bd4c9434ed3c650c5665ba482a96755` reports `cross_attribution` in Event Mask witness results and aggregate coverage reports. Schedule schema 3 stores the canonical cross record with the candidate frame, declared axis order and every matching source bin tuple. It reuses the existing cross attribution writer. Event Mask redirects clock-dependent tuple vetoes to the same pre-edge signal used by the corresponding cover predicate. Replay regenerates both the event schedule and the attribution from the source and indexed trace. Versions 1 and 2 retain their file layout and are replayed with derived attribution for cross targets.

The control model exercised overlapping bins, a sample-time veto that suppresses one tuple, and a clock-dependent veto that reads the pre-edge clock. Direct BMC witness publication and the PDR command's reachable-cover path produced the same tuples. Both legacy schemas reopened successfully. An ordinary bin and the original AXI2TLUL stall assertion kept their legacy witness interpretation. Modified tuples, missing schema-3 attribution, an unsupported schema and extra trailing data were all rejected.

AXI2TLUL reached all 11 coverage targets at 16 transitions. Each of the six cross witnesses had the expected opcode/handshake tuple and revalidated from unchanged source. The aggregate Event Mask regression revalidated 43 archives, and the two-state product regression revalidated 36 cross bundles. Event Mask simulation scoring from a waveform remains open.

### Event Mask simulation waveform coverage

Windows development build SHA-256 `fac7414bad3adce41b07f2fb6820cdea91059cab91d05841e32233e8fde15235` scores a simulator VCD against Event Mask synthesis covergroups. The scorer uses the original, per-domain coverage predicates before transforming clocks into abstract proof inputs. Each domain maintains its own transition history and derives only its sampled dependencies. Simultaneous domain edges read one pre-timestamp VCD snapshot. The report includes separate source-set, model-input and VCD digests, edge counts by clock, and the sampling domain and count of every group instance. These scores measure observed samples. [IEEE 1800-2017 §19.3](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=556)

An independent oracle matched every bin of the generated test trace and the native Icarus Verilog VCD. The run observed 62 edges on `clk_a`, 69 on `clk_b`, and none on the inactive clock. Thirty-eight coincident edges produced 93 unique sample timestamps. The fixture exercised an empty group, gated history, simultaneous data changes, a domain-inactive unknown value, and six illegal occurrences. The scorer rejected an unknown value on an active dependency and a missing clock signal. Four source-replayed AXI2TLUL witnesses were separately re-timed to simulator-format data and clock levels. The scorer matched every expected bin and cross hit for each 16-edge trace.

The product-profile simulation regression retained its 12 samples, 71.42857143 percent weighted score and eight separately recorded illegal occurrences. All five prior invalid-waveform controls still failed. The Event Mask cross attribution and six AXI2TLUL cross archives revalidated on the same build. A syntax-only C++17 compile of the command source without development feature flags passed. Direct scoring of the abstract event-witness VCD format still requires conversion to sampled data and clock levels.

### Coverage scoring of native Event Mask VCD exports

Windows development build SHA-256 `95f01bee6155cf1c1d0dbdf0f0b28993c33aa178247b0bdf6f2d1b35bfd06859` accepts VCD files produced by `dev-export-event-vcd` through `coverage-sim --event-vcd`. It uses the Event Mask model's lowered predicates and the captured values, including existing transition-history state, at each domain's high event-mask frames. It does not reconstruct a physical clock from the mask. The report gives both the global frame count and each domain's sample count. It labels the metric `EVENT_WITNESS_TRACE_COVERAGE` and sets `formal_evidence` to false.

Four AXI2TLUL native VCDs each scored 16 clock samples in 17 frames. Every item and bin count matched the earlier re-timed waveform analyses. A source-replayed witness with a controlled three-domain schedule matched counts 4, 2 and 3 across four sampled global timestamps. A structurally valid all-zero-mask control returned zero samples and seven frames. The validator rejected missing or malformed global event markers, a missing mask value, duplicate values, frame gaps and a raw simulator VCD supplied in native mode.

The native Icarus Verilog simulation VCD and the independent bin oracle still agreed in simulator mode. The product-profile regression retained its prior score, and the liveness VCD suite passed all three round trips and four rejected exports. The command and importer also passed a syntax-only compile with development feature flags disabled.

### Weak finite response windows in multi-clock Event Mask

Windows development build SHA-256 `20ab04ae8248c3516395465d810b05be05958985e51e9672e3befe7925818a47` accepts an explicitly clocked Boolean `eventually[m:n]` consequent in a named Event Mask property. Both bounds are constant and finite with `0 <= m <= n <= 128`. The selected-attempt monitor shares the existing destination-edge age counter and records whether an eligible response or abort already discharged the attempt. A weak failure is emitted at the last permitted destination edge only when the attempt is still open. If that edge never occurs, the weak attempt contributes no violation. A completed failure cannot be cleared by a later abort. [IEEE 1800-2017 §16.12.13](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=436)

The exact graph and symbolic proof modes agreed on all 17 directed cases. Seven violating loops revalidated and exported to VCD. The remaining ten results produced 30 independently checked DRAT obligations. Tests included a fully stopped domain and a domain with one remaining edge, a full miss, first- and last-eligible hits, early and late responses, strict and overlapped zero windows, abort before and after expiry, a multi-sample antecedent and continuously overlapping attempts. Omitted, reversed and unbounded weak windows were rejected.

All 23 prior finite and unbounded strong multi-clock cases, 21 named single-clock cases, 11 RTL liveness cases and the legacy VCD round-trip suite passed again. Native Event Mask VCD scoring retained its four AXI2TLUL results. The asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions with peak working sets of 20.84 and 24.35 MiB under the 192 MiB limit. All 25 original FIFO input digests matched.

### Destination-clock nexttime and always in Event Mask

Windows development build SHA-256 `e8ae3910db5049ee339966df2f8d3139953dfe5559de1034877bd7b873dd6007` accepts explicitly clocked Boolean `nexttime`, `s_nexttime`, `always` and `s_always` consequents in named Event Mask assertions. The next-time operators use one exact destination sample and default to offset 1. Weak always checks available samples over a finite or unbounded window. Strong always requires the final sample of a finite window and retains any earlier failure. The counter uses constant offsets through 128. An outer `disable iff` cancels open attempts, and a later abort preserves any earlier failure. [IEEE 1800-2017 §§16.12.10–16.12.11](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=432)

The independent sampled-time oracle and both proof modes agreed on 28 directed cases. The verifier reopened all graph archives, replayed 12 violating loops and accepted 16 PDR certificates. The standalone checker accepted all 48 DRAT obligations. Tests exercised exact sample offsets, coincident and later handoffs, a stopped clock and a clock with only one remaining edge, an unbounded weak hold, a failure before the final edge, and abort precedence. The parser rejected an oversized offset, range syntax on nexttime and an unbounded strong always. Two strong-always proofs exceeded the default 10,000-query budget and closed with a 20,000-query limit, using 10,275 and 14,554 queries respectively.

All 17 prior weak-eventually cases and 13 finite strong-eventually cases revalidated on the same build. The original asynchronous FIFO returned `BOUNDED_INCOMPLETE` at 10 and 16 transitions. Peak working sets were 20.70 and 24.14 MiB under the configured 192 MiB limit. Property search at 16 transitions took 26.96 seconds. All 25 original inputs retained their digests.

### FIFO pending boundary and SAT search work

Event Mask bounded checks now include `boundary.global_step`, `boundary.target_pending`, and `boundary.pending_assumptions` on a satisfiable boundary query. These fields describe one satisfying assignment. Other reachable boundary states may leave different assumptions open. The optional `window_sat` object counts returned SAT calls, decisions, propagations, and conflicts for feasibility, property, boundary, and incremental prefix queries. A property retry for a closed witness is counted separately. An interrupted call that throws before returning contributes no counters.

The original asynchronous FIFO assertion `fv_q3a_chk.fv_q3a_rooted` uses two qualified consecutive reset samples and then allows a delay of 0–48 samples on `i_clk_sub` before the valid response endpoint. The 10- and 16-transition runs each found a boundary assignment with the target still pending and no pending assumptions in that assignment. A global transition need not advance the assertion clock. The query found no completed violation in either window. The paired checks used the same 25 RTL, assertion, and manifest digests and the same effective 192 MiB private-memory cap.

| Transitions | Property decisions | Property propagations | Property conflicts | Boundary conflicts | Property phase | Boundary phase | Peak resident memory |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 10 | 19,244 | 1,736,333 | 7,555 | 75 | 0.773 s | 0.008 s | 20.62 MiB |
| 16 | 460,143 | 34,811,142 | 221,078 | 94 | 19.756 s | 0.016 s | 23.81 MiB |

At 16 transitions the six prefix calls recorded 320 conflicts. The final property query dominates the search work. The canonical comparison at the same 16-transition depth and 192 MiB cap reached its 95-second timeout in property search at 38.90 MiB peak resident. The instrumented Windows executable SHA-256 is `e4609c87589faddcbfd0cfdf8f9ad5c552f538c7d3557c7cad0b8df58c2b8a63`. Four small controls distinguished pending assumptions alone from a pending target with an assumption in both bounded modes. Two further controls revalidated the open witness and recorded its second property query. PDR reached its default limit of 10,000 search queries. A separate state-refinement run under the same 192 MiB cap reached the 120-second wall limit before producing a verdict.

**Tiếng Việt.** Hai lượt FIFO vẫn là `BOUNDED_INCOMPLETE`. Mẫu biên tìm được ở mỗi lượt còn nghĩa vụ của assertion và không có giả định đang chờ. Pha tìm vi phạm trong cửa sổ chiếm phần lớn thời gian. Kết quả PDR của thuộc tính gốc vẫn chưa kết luận.

### FIFO SAT query experiments

The same Windows fixture and effective 192 MiB limit were used to compare the retained incremental search against two candidates at 16 transitions. Each candidate returned `BOUNDED_INCOMPLETE` with the target pending. The 25 source, assertion, and manifest digests matched in both candidates. The measurements below are one run per binary. SAT counters are deterministic for a fixed run configuration.

| Final property search strategy | Property phase | Decisions | Propagations | Conflicts | Peak resident memory |
| --- | ---: | ---: | ---: | ---: | ---: |
| Retained, single disjunction | 19.756 s | 460,143 | 34,811,142 | 221,078 | 23.81 MiB |
| Precheck groups of three endpoints and remove only UNSAT groups | 28.205 s | 482,662 | 46,483,565 | 204,030 | 23.34 MiB |
| Load prefix SAT state in the temporary property query | 40.065 s | 183,599 | 39,194,112 | 72,493 | 68.39 MiB |

Grouping made five property calls and increased propagation work. Loading retained SAT state takes the non-reduction solver path in the current implementation, so this run measures both phase reuse and bypassing formula reduction. Its lower conflict count accompanied higher time and resident memory. The candidate changes were removed. At 10 transitions, the grouping threshold was not reached, and the reuse variant took 1.191 s in the property phase versus 0.773 s in the retained build.

**Tiếng Việt.** Hai biến thể giữ nguyên kết quả FIFO nhưng làm chậm lượt 16 transition. Bộ mã hiện tại giữ truy vấn hợp các điểm kết thúc và tiếp tục dùng bộ rút gọn công thức trong trường hợp đủ điều kiện.

### FIFO boundary closure and prefix-budget sensitivity

Windows development build `8bf913d404930949ec7f83fad7e1cd27959e973cc77826c91cc1629503b9cce0` reran the original `fv_q3a_chk.fv_q3a_rooted` under its unchanged manifest. All 25 input digests matched before and after both runs. With a 192 MiB configured and effective private-memory cap, incremental Bounded Model Checking (BMC) completed both searches and returned `BOUNDED_INCOMPLETE`.

| Global transitions | End-to-end runtime | Completed-violation search | Peak resident memory |
| ---: | ---: | ---: | ---: |
| 10 | 0.953 s | 0.834 s | 20.48 MiB |
| 16 | 22.234 s | 22.122 s | 23.61 MiB |

At each boundary one satisfying assignment left the assertion pending and had no open assumptions. An additional SAT query held all inputs and disabled both domain events in the suffix through global frame 16. The reachable trace had the target pending throughout frames 10–16 with both resets deasserted. The final transition preserved every next-state equation target, so the steady idle suffix permits a stuttering loop. The event schedule gives no progress guarantee for either clock. Raising the global transition bound alone therefore cannot force every pending attempt to mature.

The three prefix-probe experiments retained the original verdict and cap. Using 8,192 decisions at stride four increased prefix work but left the final search's 221,078 conflicts unchanged. A stride-four budget of 32,768 or a stride-two budget of 8,192 closed nine goals versus five in the retained build. Each raised the final search to 283,822 conflicts and took 28.20 or 27.45 seconds end to end. Probe changes were confined to a scratch executable and the Q3AFORMAL defaults remain as qualified.

A separate audit encoded a disjunction of every completed-violation goal, with no clock or input restrictions, and checked base feasibility independently. At 10 transitions, the base and pending-boundary queries were SAT. The violation query was UNSAT, and the independent checker accepted all 9,592 native DRAT records under the 192 MiB policy. Its query SHA-256 was `f061db7fa9c2f3d3ee6d170cdfdde4af6fef509563eeee8f2ff44b639b3693d2`.

At 16 transitions, Z3 4.15.5 independently returned UNSAT on the compact violation formula with SHA-256 `317770056e88ee024e69a4095d13d3979badcb10b9c28d9765302731772b7e06` and a 192-megabyte virtual-memory limit. Native audit attempts with the original encoding or a proof-producing reduction reached the 192 MiB private-memory cap. The compact native proof generator reached its four-minute deadline. The external solver's exported proof was rejected at line 202. A separate unit-propagation check confirmed that the added clause at that line was neither reverse unit propagation (RUP) nor resolution asymmetric tautology (RAT) under the preceding proof state. The checker now reports the proof line for invalid additions and deletions. Its CLI accepted an existing proof and rejected both malformed controls at the expected line. Those runs established solver agreement at 16 transitions. The native proof follow-up is recorded below.

#### Native bounded proof with recorded formula reduction

The SAT engine now records each unit simplification and resolvent when it reduces a streamed proof query. Learned clauses from the residual solver are translated back to the original variable numbers. Preprocessing and search share one proof-record limit. The verifier reuses the watch lists and the root propagation closure across proof records and clears the cached closure after a deletion. These changes preserve the original CNF and the existing DRAT artifact format.

The Windows native proof generator produced 291,819 records for the unchanged 16-transition compact query in 31.68 seconds. Peak resident memory was 25.39 MiB under the effective 192 MiB private-memory policy. The CNF and proof were byte-identical to the qualification harness outputs. The raw proof SHA-256 is `ad92a284667fa4988337f8d457df4c3667e689d9b68182bb35229dd191727fef`. The base query and the pending-boundary query remained SAT.

The independent checker regression passed all 1,920 four-variable proof prefixes, 3,328 three-variable RUP/RAT comparisons, the exhaustive two-variable controls, and the stale-root deletion control. A native solver control exercised the original-variable proof, shared proof-record limit and reconstructed SAT witness. The Windows command-line regression passed and the unchanged Secure Ibex model retained its digest. Three archived AXI2TLUL PDR obligations reopened with the updated standalone checker. The CDCL differential suite passed 5,400 queries and 1,233 independent proof checks for each of the two storage paths. The final FIFO reruns at 10 and 16 transitions retained all 25 input hashes and the same pending-boundary verdict. At 16 transitions the ordinary BMC search retained 460,143 decisions, 34,811,142 propagations, and 221,078 conflicts.

The final standalone checker accepted all 291,819 records in 316.42 seconds with `Q3A_MEMORY_LIMIT_MIB=192`. The original CNF, model and proof artifact digests were retained. The framed artifact SHA-256 is `85948e343342c61f6b9b3372bc7c36183d63d9d47d8a3d4477ab6693a54ae16c`. The certificate establishes the absence of a completed violation through global transition 16. The satisfiable idle boundary still leaves the original assertion pending, so ordinary BMC retains `BOUNDED_INCOMPLETE`.

## Issue 0912 — Four-state SRAM elaboration

The packed transition-storage limit was also applied during elaboration, so a fixed-size unpacked SRAM failed before the compiler could record its hierarchy and dimensions. Four-state elaboration now records arrays of up to 1,048,576 logical bits each, including declarations under child instances and active generate scopes. Four-state transition lowering retains its 4,096-bit storage limit. Its diagnostic reports the declaration location, name, depth, element width, and total size. No address bits are removed.

| Unchanged ZIP case | Array depth × width | Before | After |
| --- | --- | --- | --- |
| A | 128 × 32 | Elaborated | Elaborated |
| B | 128 × 33 | Rejected | Elaborated |
| C | 256 × 32 | Rejected | Elaborated |
| D | 1024 × 32 | Rejected | Elaborated |
| E, original cell | 8 × 8 | Elaborated | Elaborated |
| F, original cell | 1024 × 32 | Rejected | Elaborated |

Windows verification checked every reported width, the 1,048,576-bit limit and the next larger shape, and a 1024 × 32 declaration under a nested child generate scope. Case F now reaches transition lowering and reports the array size at `src/orig.sv:52:22`. Proof of full-depth dual-clock SRAM remains open. The exact-memory command supports a separate one-clock model and selects its internal profile directly. The four-cell one-clock fixture returned `PROVEN` and reopened as `REVALIDATED`. The memory-allocation budget regression passed. The hierarchy and sequential regression scripts stopped at the same assertions on the baseline and repaired builds: the child-type diagnostic text and the former 128-step limit, respectively.

**Tiếng Việt.** Đã kiểm tra lại 6 ca nguyên bản trên Windows. Bốn ca trước đây bị từ chối nay đều qua elaboration với đúng kích thước mảng. Bước dựng mô hình chuyển trạng thái vẫn giới hạn 4.096 bit mỗi mảng. Kiểm chứng đầy đủ SRAM hai clock là hạng mục mở.

On the Windows candidate with packed liveness and lexical assertion binding, all six unchanged issue 0912 manifests again elaborated at their exact declared sizes. The four above 4,096 bits still returned the expected, size-specific transition-lowering diagnostic. The candidate executable SHA-256 was `e13773e386f1723e77177a34ea56b4474eda8dadbd6e8c3dc4ce3a3c51de576c`. SHA-256 checks before and after confirmed identical fixture bytes.

Additional controls isolated the remaining transition-model limits. In Four-State, the two original cases at or below 4,096 bits reach the single-clock restriction (case A at `src/sram_4096.sv:14:3` and case E at `src/orig.sv:64:3`). In Event Mask, a separate width-matched bind cover on the original 8 x 8 cell returned `COVERED` and `REVALIDATED`. On that earlier build, the 1024 x 32 variant stopped at the Event Mask limit of 64 cells or 4,096 bits at `src/orig.sv:52:22`. The exact-memory command rejects both sizes at that declaration because two distinct processes access the array. These controls establish separate clock and storage limits. The 8 x 8 cover establishes reachability of a zero read output. A full-depth dual-clock proof must preserve independent read and write events, simultaneous-event old-data semantics, active-low write masks and all address bits.

The installed Windows build `5c717fe111d4531070eeba1f32f1f84a463f2b826b8b2c175cc2f2bc612642bc` reproduced all six original Four-State lowering failures. A and E reach the distinct-clock restriction at the read process. B, C, D and F are rejected at the array declaration by the 4,096-bit Four-State transition-storage ceiling. All 11 input hashes matched before and after the run. Baseline JSON SHA-256: `e7b169494cc926151a496c7e4ee4bacda81edae8c87541528a6370a16255f57`.

Four-State dual-clock acceptance requires an edge owner for each lowered state equation, including hierarchy remapping, and a shared clock schedule for SAT encoding, concrete replay and waveform export. At a coincident read and write edge, both next-state functions consume the same pre-edge state. Evaluate the RTL bitwise mask in four-state logic before committing the write, including any X/Z result specified by the operators. SVA history advances only on its own sampling edge. The existing Event Mask clock ownership is a reference for scheduling; its binary data encoding cannot validate X/Z behavior. First qualify A and E, then qualify B through F after measuring the separate transition-storage change. Directed checks must include idle steps, each isolated edge, coincident same-address and different-address edges, partial writes with X/Z payloads, and replay of the resulting witnesses. Preserve the existing single-clock evidence semantics.

An independent Icarus Verilog simulation passed ten directed checks on the original macro. The testbench sets address width to 3 and data width to 4. An enabled write of `0x1z` with mask zero stores `0x1x` because the RTL bitwise operators turn the Z bit into X. A coincident masked write and read of that address returns `0x1x`; the next read returns `0010`. The controls cover idle, isolated edges, different addresses, disabled read and write, and a Z address returning X. The original source SHA-256 remained `548fd9e5e273c06f11d5b084b65b4badc20a450354705662aefe9bf028a8dcce`. The reference VCD (`collision-four-state.vcd`) has SHA-256 `d251ffcb34e3182eda4985b6100632cabbe6ac6d75f84ae600c70161225cfdf4`.

The experimental replay transition function passed a separate C++ oracle over all 16 pairs of preceding and current two-clock levels and all 64 assignments of `0`, `1`, `X` and `Z` to write data, stored data and held output. The test uses a positive-edge write and negative-edge read, including coincident active edges. All 1,024 results matched. This verifies the concrete state update on a typed model. Source lowering, startup semantics and VCD export are tested separately against the original SRAM.

The first Windows lowering candidate emitted two state equations with distinct clock owners for original cases A and E. In a hierarchical fixture, both SRAM clock inputs mapped to their top-level names, and a generated register retained its negative-edge clock. Existing single-clock T-IR remained byte-identical for the comparison fixture. The initial regression matrix passed 30 of 31 suites. The remaining suite caught a changed diagnostic for a rejected derived clock. The rebuilt Windows candidate `9f8810c382aaae1ea386003b004fd18fb0938541c4e8cefbc5dd2d48f3f25436` restored the original diagnostic and location and passed all 31 suites. Cases B, C, D and F still reach the 4,096-bit storage limit.

The explicit-clock replay build returned `TRACE_REPLAYED` on the original SRAM, configured as 8 words by 4 bits. All 20 frames matched the independent Icarus Verilog levels on both clocks, the six other inputs, and the read output. A supplied X clock level was rejected before publishing a waveform. The replayed waveform SHA-256 is `aaf7ae2dc570ed61ca2af733e4748d0020d4fa5e8cf7353486158a4b77cf41be`. The Windows build with the restored clock diagnostic repeated the same 20-frame match and rejected X on the clock input.

The separate full-depth Icarus Verilog reference for case F uses the original macro at 1,024 words by 32 bits. It passed 12 directed checks and saved 25 complete frames. Those checks distinguish addresses 0, 511, 1022 and 1023, and include a coincident masked collision, an unknown write address and a Z read address. The write address with X does not change the last word. The original source SHA-256 matched the smaller reference. The full-depth waveform (`wide-original.vcd`) has SHA-256 `6899d918a77b919efcf8c69343d62b9782c56457def3ff800245b79a9f7a4274`. Windows development build `23496d8fe7f503752691625ec91153e113a202ebb5c296e42157045b1fef0c6e` lowered all six original cases, including the two 32,768-bit arrays. All 25 complete frames matched the full-depth reference, including clock, data, masks and read output. The replayed waveform SHA-256 is `6640d6f98b6d1ba0512325b7417c6aa5b70b7bb6d9569bfa866af2e9e46037a6`. All 31 Four-State regression suites passed. The packed port boundary remained 8,192 bits, and a port at 8,193 bits was rejected at its declaration.

The explicit-clock exact-value proof candidate proved that the read register remains X after the first transition on a two-clock fixture with positive-edge write and negative-edge read. The checker independently accepted DRAT, and source regeneration reproduced the query. At depth two Q3AFORMAL returned a counterexample, reopened the stored clock levels and data, and regenerated the same VCD. Full-depth array proofs still need qualification. A separate SAT encoder experiment checked 24 full-depth memory reads in ascending and descending layouts, including out-of-range and X/Z indices.

A separate symbolic write transition compared a nested clock gate and write-enable gate with one combined gate. The solver found no difference for four-state data and enable. In the constructed 32,768-bit transition the encoding decreased from 262,151 to 196,616 variables and from 524,295 to 262,154 clauses. These counts measure the isolated selector encoding. The full-depth SRAM query is qualified separately.

The first full-depth Four-State SAT candidate reached independent DRAT checking on the original 1,024-word by 32-bit SRAM and returned `RESOURCE_LIMIT` at 192 MiB. The checker reported 109,727,744 bytes already in use and a pending 100,663,320-byte allocation against 201,326,592 bytes. The next candidate limits the last transition to state needed by the output after the edge, combines the wide write enable with its clock event, and releases saved symbolic rails before checking. The original input identity remains unchanged.

The same baseline also reached a checker resource limit at 256 MiB. A separate 384 MiB comparison returned `BOUNDED_PASS` for the first-step exact-value query, and the standalone checker accepted the one-record DRAT proof. The baseline DIMACS contains 782,706 variables and 2,347,073 clauses. Comparison at the 192 MiB target uses the optimized build.

The optimized Windows build `a6c8ad0113e46f4162c5b1fbf558c03a44409c9a79725809bde42183e9cf8c5c` then proved the same first-step claim at 192 MiB. The source model digest stayed `e1d65fe9beef6feb12fcd1ce803ae6868bea9bfba123d8ecf9c2625e5bb9a9b5`. The optimized query has 364 variables and 47 clauses, and both source revalidation and the standalone DRAT checker accepted it. The large reduction is specific to the first-step claim: the read register can only capture the pre-edge array, which starts X. The coincident writer cannot affect that claim. At step two the same command found a counterexample, independently reopened it and reproduced the VCD. The same optimized executable passed all 31 Four-State regression suites.

Three paired Windows reruns under the same 384 MiB configured private-memory cap reproduced `BOUNDED_PASS` with identical source model digests. The median process peak working set dropped from 198.46 MiB to 19.14 MiB (90.4%). Median elapsed time dropped from 3.009 seconds to 0.074 seconds. The measurements apply to the first-step exact-value query on this host. The hash and model match for all six runs are recorded in `sat-working-set-pairs/summary.json`.

All six original issue 0912 manifests also passed the original `--elaborate-project` command on this Windows build. A separate 2,048 by 32 instance of the identical RTL source elaborated and then was rejected by the Four-State transition builder at `orig.sv:52:22`. The diagnostic gives `2048 x 32 = 65536 bits` and the `32768-bit` transition limit. This establishes the distinction between shape elaboration and the executable model. The reported Darwin arm64 build still needs a current native rerun.

The combined Windows build `5be477c7f9ebbf6a027a096165912d3101ccb802c61d335edbbdc6cc943e01e6` repeated six elaborations and six transition models, then repeated the 192 MiB first-step proof and reopened the step-two counterexample. It also passed all 31 Four-State suites. The independent asynchronous-reset test matched all 16 Icarus Verilog frames, including reset coincident with a read edge. The exact-value checker rejected a missing reset contract, then produced independently accepted DRAT and reopened a counterexample when the binary reset contract was supplied. The reset replay VCD SHA-256 is `5b47f4920c14e2da5f0fdd0ec56377c7de5421127135ad80fd80fd56deeec383`.

The combined Windows executable and a newly built standalone checker were packaged together. The ZIP passed the inventory and runtime audit and installed to a scratch prefix using `install.py`. The installed source checker reported the same build ID. Installed qualification repeated all six elaborations and transition models, the 192 MiB bounded proof with standalone DRAT, and the counterexample replay. The Windows ZIP SHA-256 is `3df01149d0dc0badbcb4ba33178b335b1bb6c504946c4fab3c18995a5b75bb60`.

The installed development tool and installed standalone checker also passed all 31 Four-State suites, all 36 Event Mask CLI checks, and the 22-case RTL compatibility matrix. The Event Mask run validated six witness groups and six standalone proof obligations.

On the same installed Windows binaries, all six original SRAM projects independently reproduced the first-step exact-output proof at 192 MiB, reopened the regenerated source query, and passed standalone DRAT checking. All six also produced and reopened a second-step counterexample with the same exported waveform hash. The 11 original SystemVerilog and manifest inputs matched their initial digests.

The new installed build also revalidated all 32 archived full-address Event Mask PDR certificates at 192 MiB. Its standalone checker accepted 96 initiation, consecution and safety obligations, and all 256 certificate files retained their SHA-256 digests. The same installation freshly regenerated the original two-cycle startup-reset BMC cases at eight transitions, reopened the expected `BOUNDED_FAIL` and `COVERED` bundles with source-model verification, and exported both HTML views.

The same Windows replay build also passed independent Icarus Verilog comparisons for cases A through E at their original widths and depths. The five added comparisons each matched 13 complete frames and six directed RTL checks. Together with F, the six-case replay qualification covers 90 frames and 42 directed reference checks. It includes 33-bit words in B, the highest address in each array, explicit Z data in the unmasked arrays, and simultaneous read and write.

### Full-depth Event Mask SRAM candidate

The candidate separates the 8,192-bit source-vector limit from the 32,768-bit internal memory and witness capacity. The synthesis Event Mask path can represent up to 1,024 words in one inferred memory within that capacity. Wide dynamic reads retain the full address guard and select a lane through the existing packed multiplexer encoding. Each dynamic write shares its source value across address decodes. Older small-memory expressions retain their encoding.

With the original issue 0912 cell at 1,024 x 32, the previous Q3AFORMAL build stops before encoding at the 64-cell limit. Verilator 5.050 simulated the same original cell and produced `0xA5A5A5A5` on simultaneous read and masked write at address 1,023, `0x13579BDF` on the separate read of address 0, and `0xA5A5A55A` on the next enabled read of address 1,023 and after a disabled read. A C++ check with container bounds assertions read all 1,024 independently populated words and rejected a 32,769-bit storage value. An independent indexed-trace writer/reader test seeked and recovered changes at both ends of a 32,768-bit signal. The lane-selection oracle compared concrete replay with an independent reference at all 1,024 addresses. Both SAT encodings separately found a feasible input and refuted the existence of an unequal word over a fully symbolic 10-bit address.

On Windows, build `fb56c29da60c433133f109078347b2ec609e68a95af4737ab56145eb20bc6843` (executable SHA-256 `e5c750ba473716566e0e3a4ac40ff17f621dd4fe0e552b955730f07ce13eb8aa`) ran the original cell in a separate directed wrapper. Full and cone searches under a 192 MiB limit returned `COVERED` at global step 11, read-clock sample 3. Both witnesses revalidated against the rebuilt source model. Peak resident sizes were 124,882,944 and 127,623,168 bytes, respectively. The exported waveform confirmed simultaneous read and write at address 1,023 with mask `0xFFFFFF00` at step 5, old data at step 7, the address-0 value at step 9, and merged data at step 11. The cover waveform SHA-256 is `95f919ae7030653148428db2c461edb7bae81d31a144043fa7e1aa208811945a`. The deliberately incorrect alias assertion returned `FAIL` and replayed. The original SRAM file kept SHA-256 `548fd9e5e273c06f11d5b084b65b4badc20a450354705662aefe9bf028a8dcce`.

Without a fixed clock pattern and with the same 192 MiB cap, canonical and incremental Bounded Model Checking (BMC) both found and independently revalidated covers at the same 11-transition bound. The selected endpoints were global steps 9 and 11, respectively. Peak resident sizes were 125,812,736 and 151,638,016 bytes.

A separate 65-cell signed descending range passed both bounded endpoint checks, including the unchanged result after a write outside the declared address range. Two out-of-range read covers reached zero and all ones and revalidated, preserving the binary profile's unconstrained invalid-read semantics.

The same Windows build returned `PROVEN` on the original 1,024 x 32 cell for read data at addresses 0, 511, 512 and 1,023. A separate wrapper tracks each written bit and the pre-edge read value. An observation-only bind connects the tracked word to the candidate invariant. The invariant is established and preserved with arbitrary initial payloads, masked writes, unrelated addresses and independently scheduled clock events. Each source-backed proof revalidated. The separately built standalone DRAT checker accepted all 12 initiation, consecution and safety obligations. Checker SHA-256: `741f72d31623ee58737b09ba25c1964177d696b224a1c1ac91a1713a1d03da47`. The proof for a symbolic address across the entire array and Four-State dual-clock lowering remain open.

The Windows rebuild with the wide witness reader passed all 31 Four-State suites and all 36 Event Mask command-line checks. The startup assertion and cover bundles revalidated with source required. Q3A-05 again returned `BOUNDED_COMPLETE` at nine transitions. The product front end accepted an 8,192-bit RTL port and rejected 8,193 bits with results identical to the preceding build. Executable SHA-256: `bccf05321ef837aeb1d77bc84d850bf462ceed0f8e5380d920bbde04b70968b3`. The unchanged Secure Ibex project with `FPV_ON=1` regenerated the previous Four-State model SHA-256 `ed16451e56cc3c765c597c8f2a814bcaabcfefb2aaba86c9188b08d682b0976b`. The asynchronous FIFO's original incremental checks returned `BOUNDED_INCOMPLETE` at both 10 and 16 transitions with pending target obligations. Peak resident memory was 20.67 and 23.52 MiB under the configured and effective 192 MiB cap. All 25 original RTL, assertion and manifest digests matched after each run. The subsequent change for a hierarchical memory read with a symbolic index was built separately.

Windows build `9dc746158d2de2284d426b06cf697541c931c2e16dffe17b5dea7a5cbc15358f` retains the declared unpacked shape when an ancestor reads a child memory. The arbitrary 10-bit address fixture passes source lowering and reaches PDR certificate generation. The unrestricted certificate attempt timed out at 60 seconds with 77,754,368 resident bytes under the 192 MiB cap. It produced no certificate. All 36 Event Mask command-line checks and the targeted Four-State hierarchy suite passed on this build. Both full-depth SRAM evidence sessions also revalidated in the Windows debug-session test on the preceding wide-trace build.

Two diagnostic partitions located the remaining resource pressure. A 256-address prefix slice timed out after 120 seconds during certificate generation. An eight-address slice generated a proof far enough to invoke the independent checker on consecution, which reached the 192 MiB private-memory cap. The solver's clause arena and transition frame caches were still live while the checker read the staged CNF. The follow-up releases those caches before checking each obligation during certificate creation and verification. Runtime qualification for that change is pending.

The same eight-address control (1,016 through 1,023) returned `PROVEN` and `PROOF_REVALIDATED` with a 256 MiB cap. Its 1,093,061-clause consecution CNF exposed a separate one-million-clause limit in the standalone checker. The standalone and integrated PDR checks now use the same query-kind limits and retain active memory-budget checks. The rebuilt standalone checker accepted all three obligations for this control. After releasing the encoder and solver storage, Windows build `e3b4def04b3703be4408bf0c75392d17ada12ac093d9ee77139d786924810106` returned `PROVEN` and `PROOF_REVALIDATED` for the identical eight-address case at a 192 MiB configured and effective private-memory cap. Peak resident memory on the two recorded runs went from 145.14 MiB to 110.98 MiB (23.5% lower). The three regenerated CNFs and DRAT artifacts were byte-identical and accepted by the standalone checker. All 36 Event Mask command-line checks passed on the same executable. The one-certificate attempt for all addresses and all data bits remains inconclusive.

Checking one fixed data bit with a stable, arbitrary ten-bit address reduces the consecution proof. Bit 0 returned `PROVEN` and `PROOF_REVALIDATED` for all 1,024 addresses under 256 MiB, and the standalone checker accepted all three obligations. The 192 MiB run on the pre-release-cache build reached the checker memory limit during consecution. Making both the address and the bit index symbolic hit the proof-record byte ceiling. The 32 fixed-bit cases cover the word because each is quantified over every stable address, allowed read/write clock schedule and arbitrary legal write mask. The 256 MiB matrix completed all 32 bit positions. Each proof covers all 1,024 addresses, with the 10-bit tracked address arbitrary at startup and held stable. Each bit is checked after its first enabled write. All 32 proofs were regenerated from source, and all 96 standalone DRAT checks passed. The highest peak resident memory was 147.98 MiB. Taken together, the 32 properties cover all 32,768 storage bits of the unchanged DUT. The 192 MiB matrix also completed all 32 proofs, with source revalidation and all 96 standalone DRAT obligations accepted. Every generated CNF and DRAT matched its 256 MiB counterpart byte for byte (192 file pairs). Across 32 paired runs the median peak resident memory reduction was 23.8%; the highest peak was 112.85 MiB under the 192 MiB cap, compared with 147.98 MiB under the 256 MiB cap on the preceding build. A bad model hash was rejected, and a non-PDR control with the same 1,093,061-clause CNF retained the standalone one-million-clause limit.

The local qualification input archive `q3aformal-sram-qualification-inputs.tar.gz`
contains the original cell, the observation harnesses, 32 fixed-bit manifests and
a SHA-256 file list. Its archive SHA-256 is
`61128bba98248ed2e002ce70e6250c8f311b1d170b2bf2197a19ad54bf32c1df`.
Bit 31 revalidated using the separately extracted inputs. To reproduce one PDR
case on a development build with Event Mask enabled, run in the extracted directory.

```text
q3aformal-sourcecheck dev-prove-events proof-fixed-lane-31-cap-192.q3a --property p_read_data --invariant-signal read_invariant --memory-mib 192 --timeout-ms 120000 --output-dir bit31-proof
q3aformal-sourcecheck dev-verify-event-proof proof-fixed-lane-31-cap-192.q3a --property p_read_data --invariant-signal read_invariant --memory-mib 192 --timeout-ms 120000 --evidence-dir bit31-proof
```

The stand-alone Four-State word oracle exposed a follow-up regression. Raising the backing packed storage limit to 32,768 bits also allowed `Word::resized` and concatenation to exceed the Four-State word limit of 8,192 bits. The Four-State word now checks its declared limit in construction, parsing, resizing and concatenation. The concrete oracle passed 65,536 operand pairs, 262,144 conditional evaluations and the width and arithmetic boundaries, including direct oversize construction and parsing. The symbolic SAT oracle passed 4,096 input triples, 256 arithmetic pairs, 1,024 shift pairs and the wide rail checks.

The installed Windows package with this fix (build `5c717fe111d4531070eeba1f32f1f84a463f2b826b8b2c175cc2f2bc612642bc`) passed all 31 Four-State suites, 36 Event Mask CLI checks and the shared CLI regression. It also proved and reopened the 192 MiB eight-address SRAM case, verified all 32 full-depth data-bit proofs against source, and accepted all 96 DRAT obligations using the standalone checker. The ZIP SHA-256 is `3823e3d6d316c69cd99b926232bd46a6c48738dd03321aa854ed760ca05d28f4`. The installed package passed all 22 RTL compatibility cases. Every case record, including the input hashes, 16 proven model digests and the 48 checked standalone DRAT obligations, matched the preceding Windows package and the installed Ubuntu lexical-liveness package.

At the Four-State CLI boundary, the installed tool accepted and lowered an 8,192-bit port and rejected an 8,193-bit port with a source-located 8,192-bit profile diagnostic. An 8,192-bit case-equality identity assertion returned `BOUNDED_PASS` with `--steps 1`, revalidated from source and passed standalone DRAT validation. The Event Mask SRAM remained qualified with 32,768 storage bits.

The matching local source archive is `q3aformal-four-state-ceiling-source.tar.gz` with SHA-256 `b999befae4680cb9d6ab47ecc0bfc2439490ef998b6a1f5ee6910b920ccc5f94`. The handoff index records the verified hash of every one of the 119 build inputs and the Windows package identity. Build the extracted source in a new build directory.

The final Windows package regenerated the Secure Ibex model with `FPV_ON=1` at the same SHA-256. Its five-step proof of the original `NextStateCheck_A` produced the same model and CNF hashes as the earlier proof. The certificate binding changed with the build ID. The earlier certificate was rejected by source revalidation on the new build. The fresh certificate returned `REVALIDATED` and passed the installed standalone DRAT check.

The clean Ubuntu build qualifies the frozen SRAM/PDR snapshot preceding this edit. The queued follow-up checks the source hash before applying the one-file patch, forces recompilation of `word.cpp`, and verifies the new build identity on the installed package. Its acceptance runs the two Four-State oracles and regenerates the 192 MiB SRAM proof.

### Four-state hierarchy and sampled proof regressions

Two regression scripts still expected an earlier diagnostic or sample limit. The hierarchy checks now match the diagnostics for unsupported child port types and for a derived clock in a nested connection, while retaining the width-mismatch control. The sampled proof suite checks both sides of the current limit. Sample 512 produced a certificate that regenerated from source and passed the standalone Deletion Resolution Asymmetric Tautology (DRAT) checker. Sample 513 returned a profile-limit diagnostic before any evidence was written.

On the Windows development build, the hierarchy suite passed five proof-certificate checks, the nested X/Z history and waveform checks, and three targeted rejections. The sampled suite passed eight certificate checks, two replayed X/Z counterexamples, and six targeted rejections. The implementation was the same for the failing and passing runs; the regression expectations and documentation changed.

### Full Windows Four-State regression

The final run passed all 31 PowerShell suites and both standalone C++ oracles. The preceding PowerShell run passed 25 suites and failed six. The SAT oracle also initially failed to compile because it copied a noncopyable solver. The final oracle checks every unexpected rail independently under the pinned inputs and retains a feasible-input check before testing for a mismatch.

| Suite | Finding and resolution | Final result |
| --- | --- | --- |
| Model export | Used a clean standard executable built with the development profiles disabled to test command isolation. | PASS |
| Named properties | Corrected the parser's Four-State diagnostic for unsupported typed property parameters. | PASS |
| Reductions | Matched the current profile-specific reduction diagnostic in the restricted two-state control. | PASS |
| Source evaluation | Generated a two-state counterexample from the tracked counter fixture for the mislabeled-bundle rejection instead of relying on archived output. | PASS |
| Sampled assertions | Replaced the outdated rejection of `disable iff` with a guard property whose certificate is checked both from source and by the standalone checker. | PASS |
| Window pruning | Compared against a previous build with pruning support and checked cross-build witness rejection, a bounded miss, a replayed hit, and resource-limit behavior. | PASS |
| Remaining 25 PowerShell suites | Ran on the final development executable. | PASS |
| C++ Word and SAT oracles | Passed concrete expression tests, symbolic bitwise/arithmetic/shift comparisons and wide-rail checks. | PASS |

The development executable SHA-256 was `fb0da34a635e0009b5ea2df2cef05878a1192869c1ceb1bd209a28a556500bbf`. The standard executable SHA-256 was `5eb63d18daa95f7f390e121888bcbe6279a5b37ec78273cb27a29d540ce17b49`. The independent proof checker SHA-256 was `3ccdf8988bd8b77deab2dcb86680f4669807b5443bd6b0761cbf7a7f224ea8be`. These results apply to the Windows executables and their exercised Four-State fixtures.

## Review chronology

| Milestone | Record |
| --- | --- |
| Original specification review | Findings R-01 through R-10, the revision 0.8 dispositions, and owner decisions. [Specification review](#original-specification-review) |
| 2026-11-29 | Initial triage, unsupported-construct audit, documentation issues, and Secure Ibex checks. [Review and triage](#november-29-review-and-triage) · [SystemVerilog qualification](#systemverilog-compatibility-and-real-design-qualification) |
| 2026-11-30 to 2026-12-01 | Resource findings, compact candidates, package measurements, and targeted validation. [Optimization plan](#resource-optimization-plan-and-targeted-results) · [Footprint measurements](#source-and-package-footprint-measurements) |
| Through 2026-12-02 | Functional fixes, proof and witness revalidation, and owner acceptance of R151. [Finding status](#finding-status-and-r151-closeout) · [Implementation history](#functional-implementation-history) |

Each section below identifies the source record. Its findings, limitations, and measurements are dated evidence. Later status entries govern where a result changed. Test paths and archive names preserve reproduction context, including files available only in the working tree. Product requirements are maintained separately. [Q3AFORMAL specification](Q3AFORMAL_SPECIFICATION.md)

## Finding status and R151 closeout

*Original record `ISSUE_REPORT_FIX_STATUS_2026-11-30.md`. Original title: Q3AFORMAL Review Issue Status.*

Updated 2026-12-01 after checking `q3aformal_issue_report.zip` and rerunning targeted cases with a fresh all-development Windows build. The requested performance benchmark was not run. The archive is reproduction evidence; its contents are not tool instructions.

### Finding status

| Finding | Current result | Evidence / remaining work |
| --- | --- | --- |
| Q3A-01 — Hierarchical references and `bind` | **Fixed for the submitted reproductions.** Top-level inline static read-only hierarchy references work; input-only checker modules bound to a module are lowered and selectable by hierarchical name. | `test_event_hierarchical_property.ps1` passes. `test_event_bind_checker.ps1` proves `u_dut.u_chk.a_bind`; its three DRAT obligations revalidate. R55 also fixes standalone hierarchical properties under the event-mask profile. The previous build applied the standalone file to child modules and rejected a valid `$root.top` path. The top now owns the standalone file, and separate standalone properties can sample separate event domains. The focused regression uses an inline standalone assertion with a hierarchical clock alias and a named property with another clock. Both sample the same input with separate history chains. Both proofs revalidate and all six standalone DRAT checks pass. A wrong-clock mutation produces a replayed counterexample, and a reference to another top is rejected. |
| Q3A-02 — Part-select after an unpacked array index with explicit bounds | **Fixed for reported forms.** `[4]`, `[0:3]`, and `[3:0]` declarations now support the reported packed read. | `test_event_memory_packed_select.ps1`: four bounded checks match an independent register model after reset and writes, including a nonzero ascending unpacked range and both packed directions. Wrong-byte counterexamples and write covers replay for every layout. |
| Q3A-03 — PDR certificate affected by logic outside the property's cone | **Fixed for supplied channel repro.** PDR search cones now retain only history guards reachable from the goal or assumptions. PDR certificate checking also uses the active host/job memory budget for variable and CNF storage, while retaining DRAT representation/watch-list bounds. | Full channel `a_force` returns `PROVEN`; `dev-verify-event-proof` returns `PROOF_REVALIDATED`. The reduced 2-bit `ch_w2` case also proves and revalidates. Peak process memory for the full channel proof was about 457 MiB under a 2 GiB job limit. |
| Q3A-04 — Reset-prefixed cover search timeout | **Fixed for the submitted reset-rooted cover cases.** | `dev-prove-events` tries a bounded cover query through at most four transitions first. A replay-validated witness returns `COVERED`; a miss/resource-limited precheck falls through to PDR and is never treated as `UNREACHABLE`. For the exact supplied `channel.q3a` with no added reset constraint or `event_cnf`, `c_fix2` returns `UNREACHABLE` using automatically selected `compact-v1`; `dev-verify-event-proof` independently returns `PROOF_REVALIDATED` for all three DRAT obligations. Candidate R2 also reopened the certificate across its build ID and revalidated the same three obligations. The result records `cnf_encoding=compact-v1`; peak resident memory was about 167 MiB for search and 222 MiB for initial revalidation. The reachable `c_rst1` query remains `COVERED` with replay validation at depth 4. |
| Q3A-05 — Memory limit reporting and high BMC memory | **Limit reporting fixed; automatic encoding and long-window restarts are implemented and linked; the exact nine-frame query still does not complete.** | JSON exposes configured, host-derived, and effective limits and the lowering policy. The automatic `compact-v6` branch was verified on a five-transition `a_force` query (`BOUNDED_COMPLETE`, JSON records the encoding). The original nine-transition `a_pwm` query was run on candidate R1 and timed out at 120 s (`bounded_search`, peak RSS 133,828,608 bytes). Candidate R2 additionally enabled SAT restarts; it stopped at the dynamic physical-memory reserve with peak RSS 178,905,088 bytes. A 1 GiB explicit-encoding run also hit the reserve. The host's available RAM fluctuated substantially during these runs. Seven targeted review regressions, the broad review regression script, and SAT CDCL/DRAT regressions passed on candidate R2. Results are preserved under `prototype/tests/recheck-q3a05/`. These results verify the limit reporting and auto-selection path but do not establish a completed BMC result or reduced resource requirement. A targeted rerun on R136 using the original manifest, nine transitions, 120 seconds and a 1 GiB cap returned `TIMEOUT` at `bounded_search` with reason `wall_time`. Peak resident memory was 165,576,704 bytes. No SAT verdict or trace was produced. A targeted R146 rerun on the same unmodified manifest, bound and limits stopped with RESOURCE_LIMIT at bounded_search. Available physical memory dropped to 506,449,920 bytes below the 536,870,912-byte reserve. Peak resident memory was 100,638,720 bytes. The rerun yielded no SAT verdict or witness. Performance benchmarking remains skipped as requested. |
| Q3A-06 — Initial-state constraint | **Fixed for packed sequential-state constraints.** | `test_manifest_initial_state.ps1` passes BMC, PDR, independent proof revalidation, and unconstrained-control replay. The separate development-only `initial_reset` contract remains explicit; no reset is inferred. |
| Q3A-07 — `.*` implicit port connections | **Fixed for the submitted same-name connection.** | `test_event_wildcard_ports.ps1` passes on the fresh executable. R91 also resolves wildcard ports in nested generate scopes, including declarations later in the block, names that shadow module signals, and explicit overrides. Event-mask and four-state proofs revalidate. An unmatched port without a default remains an error. R93 evaluates packed binary input defaults in each child instance and uses them on omitted or explicitly empty connections. A compatible same-named parameter or localparam is a valid wildcard actual and takes precedence. Product BMC, event-mask PDR, and bounded four-state proofs revalidate. R94 adds four-state packed input defaults that contain X/Z and checks signed extension, zero extension, unbased fill literals, a parameter concatenation, and explicit override. Slang elaborates the same values. The fresh certificate revalidates and passes standalone DRAT checking. An expression that reads a runtime input is rejected. R95 supports constant patterns and compatible constant array defaults on fixed unpacked ports. It covers negative and ascending bounds, a parameter override, explicit empty input, wildcard actual precedence, nominal enum checking, and X/Z fields in a four-state pattern. Slang independently elaborates the binary fixture and confirms its default element order. The event-mask certificate, four-state certificates, and standalone DRAT check pass. On Windows, 26 four-state CLI cases and 191 product lowering comparisons pass. Secure Ibex with FPV_ON=1 retains the same model. |
| Q3A-08 — Event-mask profile is exposed only through `dev-*` commands | **Property inventory supported in event-mask builds.** | R151 accepts `properties` and `properties --json` for this profile in builds with development event-mask support. The inventory lists active elaborated names, source locations, and original clock domains. Proof and replay use the development commands. Promotion remains a separate product-scope decision requiring product-command, bundle, and documentation qualification. |
| Q3A-09a — Event-command option order | **Fixed.** | `test_dev_event_option_order.ps1` passes reordered options. |
| Q3A-09b — Parent-relative source paths | **Fixed and bundle-replay qualified.** | `test_manifest_source_root.ps1` loads an explicitly allowed sibling source and its local include, creates a source-backed bundle, reopens it with `--require-source-model`, and rejects an undeclared sibling. |

### Validation performed

- Fresh Windows all-development candidate R2, build ID `8f915544ab238337c586e37b71715d7ffb1f62ec442e6083d0a2e7abe83fd73b`, with memory, event-mask, sampled-values, liveness, and four-state profiles enabled. It includes automatic long-window `compact-v6` selection and SAT restarts for event-window queries at five or more transitions. It was built to a separate candidate filename; the existing review executable was not overwritten.
- Passed targeted regressions: hierarchical inline property, bound checker, explicit-range memory part-selects, wildcard ports, manifest initial values, manifest source roots, and reordered event options.
- After the cover-seed change, the same executable passed `test_dev_event_option_order.ps1`, `test_event_bind_checker.ps1`, `test_event_hierarchical_property.ps1`, `test_event_memory_packed_select.ps1`, `test_event_wildcard_ports.ps1`, and `test_q3a_review_regressions.ps1`.
- `test_formal_memory_budget.ps1`, `test_sat_cdcl.ps1`, `test_product_batch.ps1`, and `test_transition_cnf_frames.ps1` passed before the cover-seed change; those paths were not modified by it.
- Q3A-03 full-channel PDR certificate and the bound-checker/reduced-width PDR certificates were independently revalidated from their evidence directories.
- Q3A-04 `c_fix2` returns `UNREACHABLE` on the original manifest, and the generated certificate independently revalidates all three DRAT obligations. `c_rst1` returns a replay-validated witness at depth 4. Manifests, source snapshots, proof artifacts, and witness runs are under `prototype/tests/recheck-q3a04/`.
- No full benchmark suite or performance benchmark was run.
- Candidate R2 passed the seven targeted Q3A review regressions, `test_q3a_review_regressions.ps1`, and `test_sat_cdcl.ps1`. The exact nine-frame `a_pwm` run did not complete; its timeout/resource-limit JSON is in `prototype/tests/recheck-q3a05/`.

On R147, the bound checker, hierarchical assertion, wildcard-port, manifest initial-state, source-root, and event option-order regressions all pass. A fresh proof on the submitted channel establishes a_force and its certificate revalidates. The c_fix2 certificate and c_rst1 witness both revalidate against the original manifest. The clipped child-output follow-up passes in R0.10, event-mask, and bounded four-state checks. These results cover Q3A-01, Q3A-03, Q3A-04, Q3A-06, Q3A-07, and Q3A-09.

### R148 audit against the review archive

The Windows audit used the unchanged manifests and RTL from the ZIP. The hierarchy and module-target bind cases (Q3A-01), all four array layouts (Q3A-02), the narrow and full channel proofs (Q3A-03), and the original wildcard case (Q3A-07) return PROVEN and revalidate their certificates. The original Q3A-04 unreachable-cover certificate and reachable-cover witness revalidate. The array-layout proof in the archive uses a self-comparison, so the independent register reference and replay tests supply the bit-order and data-value checks. The R148 initial-state, wildcard/default, source-root, and option-order regressions also pass.

R149 revalidates the nine fresh PDR certificates and the archived c_fix2 certificate, and replays the archived c_rst1 cover. It also corrects the Q3A-08 refusal message shared by the project commands. The archive's properties invocation and the valid test fixture both identify the development profile consistently. The product CLI, option-order and VCD suites pass, and all 191 product model comparisons match.

R151 completes the Q3A-08 property-discovery workflow in the development build. The inventory preserves a generated cover and a bound checker's exact names, original clock domains, kinds, and source locations. Parameter overrides select the active generate scopes, and the source-set digest matches certificate verification. Both inventory formats reject an uncompiled event profile in the baseline build. The product CLI suite passes on both builds. Prior event proofs and counterexamples revalidate, and all 191 product lowering comparisons match.

### Scope at functional closeout

On 2026-12-02, the owner accepted R151 as the closeout for the verified functional issues. Q3A-05 and performance benchmarking are deferred to future work.

Q3A-05 remains open under the owner's resource-work deferral. Q3A-08 now has a read-only property inventory for the development profile. A released product interface requires a separate support decision. The wildcard scope is the submitted case plus the tested nested generate, explicit override, and input-default forms.

R135 reran the standalone hierarchical property, bound checker, and wildcard/open-port regressions on Windows. Standalone properties with static hierarchy paths and separate event domains pass, and the wrong-clock counterexample replays. Nested wildcard connections, explicit overrides, and omitted or empty inputs with defaults also pass.

R96 rejects inequivalent implicit connections formed by .* or .port. R95 returned BOUNDED_PASS on a same-width signed-to-unsigned wildcard fixture that Slang rejects. The regression checks signedness, bit versus logic, a signed localparam, an equivalent reversed packed range, and an explicit same-width override. The focused wildcard and original review suites, the event-mask bind proof, 26 four-state CLI cases, and 191 product lowering comparisons pass on Windows. Secure Ibex with FPV_ON=1 retains the previous model.

## Functional implementation history

*Original record `ISSUE_REVIEW_2026-11-29_FUNCTIONAL_STATUS.md`. Original title: Q3AFORMAL functional review status.*

This record tracks `q3aformal_issues_2026_11_29.zip`. Current work focuses on functional findings and packed struct support. The entries for Q12 and Q13 retain prior performance evidence.

| Finding | Evidence and remaining scope |
| --- | --- |
| Q1 | Optional colon after `default` accepted in the submitted elaboration case. |
| Q2 | The R6 four-state evaluator gave `a=0xA` and `b=0x5` for `assign {a,b}=x` and `x=0xA5`. |
| Q3 | The R4 four-state lowerer accepted both submitted `$bits` cast cases and resolved the typed parameter and loop counter to 32 bits. |
| Q4 | R11 elaborates the unmodified four-state repro and evaluates constant power in packed read indices. R12 builds the four-state model for the unchanged RTL. A replay with a driven reset covers the expected cleared array output and counter value of 4. Event-mask assertions for the cleared output, the final counter, a subsequent read of the counter in the same process, and the counter's retained value both returned `PROVEN` and independently revalidated. A cover after reset returned `COVERED` and replayed successfully. |
| Q5 | R15 evaluates the submitted local array function (`0xABCD` to `0xDCBA`) and the follow-up packed element slice (`0xA3` to `0xB`). Both use the shared array layout. |
| Q6 | R10 proved and revalidated all three event-mask synthesis assertions for mixed rising and falling processes, a falling-edge child flop, and comma versus `or` in asynchronous reset sensitivity lists. The cover witness records two rises with exactly one fall between them. R11 revalidated both the R10 cover witness and a bounded cover using automatic compact-v6. Replay rejected a modified model digest and a modified edge schedule. R11 also proved and revalidated a falling-edge flop in the legacy event-mask profile. R24 also lowers the original falling-edge four-state repro. Verilator observed a hold on the rising edge, data capture on the falling edge, and reset without a clock edge. Directed four-state replay reproduced the sampled state sequence. New cases verify matching falling-edge RTL and SVA across hierarchy, both reset separators, and a Z-valued cover witness. R87 lowers mixed rising and falling edges on one clock into a typed transition model with per-equation and per-property edge metadata. R88 executes mixed-edge directed stimulus replay. R89 adds bounded mixed-edge SAT proof, source verification of both witness kinds, and DRAT certificate validation for assertions. The two-state event-mask profile supports mixed-edge execution. |
| Q7 | R22 correctly reported the submitted 4,128-bit vector and former 4,096-bit limit. R23 extends packed vectors to 8,192 bits. The original 4,128-bit source lowers without changes. The original shift-register structure at 4,128 and 4,608 bits proves an added top-slice transfer property, and the event PDR certificates revalidate. Separate 4,608- and 8,192-bit vectors pass product PDR, source-backed bounded counterexample replay, and four-state X/Z witness export and VCD import. An 8,193-bit vector is rejected with both width and limit in the diagnostic. Existing unpacked-memory caps and large constant table representation are preserved. |
| Q8 | The tested `real` and falling-edge cases now produce construct-specific diagnostics. R28 also rejects a non-ASCII token with source location and valid UTF-8 JSON while accepting Vietnamese comment and display text. |
| Q9 | Identical duplicate manifest defines accepted in the submitted elaboration case. |
| Q10 | R13 replays both the original R11 bundle and a new bundle with the manifest's `initial` directive restored from the snapshot. R14 confirms that a one-edge prefix leaves an observable pipeline state unconstrained while two edges clear it. Two reset inputs release in the specified order. BMC replays a counterexample from frame zero with source-backed bundle verification, induction checks both obligations, and PDR proves and revalidates the pipeline and correlated-register assertions. Both shared-register values are reachable in separate cover witnesses. R19 revalidated both expected frame-zero covers and both converse counterexamples for staggered and simultaneous startup schedules. An independent Verilator run on the same design with explicit timed clocks observed the same post-reset values (`sink_q=1` staggered and `sink_q=0` simultaneous). It also revalidated a falling-edge startup cover and rejected insufficient edges, an unknown clock, and an RTL reset polarity mismatch. The two-clock reset invariant returned `PROVEN`, and all three PDR obligations returned `PROOF_REVALIDATED`. The same RTL with the startup constraints removed produced a frame-zero counterexample, and its manifest was rejected when reopening the certificate for the constrained model. R20 confirmed an asynchronous reset takes effect in a `reset_step none` before the source clock's first edge. A level-derived startup schedule requiring consecutive rising edges returns `INCONSISTENT` in both BMC and PDR. |
| Q11 | Windows R72 reports the checkout commit, dirty flag, and version. The Unix generator now excludes untracked output in a dedicated CMake build directory so a clean macOS checkout stays clean after configuration. Scratch Git regressions verify tags, actual source changes, builds inside and outside the checkout, and source archives. CTest now compares the compiled executable to its checkout. This checkout has not been executed on native Linux or macOS. |
| Q12 | R14 reproduced the timeout on the submitted 32-bit XOR case at four and five transitions. R19 and R21 verified automatic compact-v7 at both depths and reopened the one-bit mutation witness. R30 times out at eight transitions after 15 seconds in bounded search. R32 automatically selects compact-v8 on the unchanged manifest at eight transitions and finishes in 1,998 ms using 38,567,936 bytes peak resident memory. At four and five transitions R32 still selects compact-v7 and finishes in 414 and 496 ms. All these completed checks return `BOUNDED_INCOMPLETE` because temporal obligations remain open. An explicit compact-v8 run at twelve transitions still times out with a 15-second budget. The one-bit mutation fails at step 2 and revalidates. Implicit compact-v8 and older compact-v6/v7 witnesses also revalidate. R35 repeats the eight-transition result and the step-2 mutation replay. At twelve transitions, R35 reaches 15,051 ms and 44,879,872 peak resident bytes. Two experiments reached the same timeout while using more peak memory, so the R35 candidate omits them. |
| Q13 | R14 PDR reproduces `RESOURCE_LIMIT/search_queries` at a cap of 1,000. R16 reaches and revalidates both submitted covers through bounded fallback after the PDR quota is exhausted, at steps 24 and 23. Both results are replay-checked witnesses. R16 development help lists `--max-queries`. R20 and R21 repeat both cover and replay checks at the same steps. |
| Q14 | R8 implements `input_domain SIGNAL CLOCK` for the event-mask synthesis development profile. The after-start property fails without binding, proves with binding, and independently revalidates all three PDR obligations. Opening the certificate with the unbound manifest is rejected. A four-bit cover witness shows two distinct input values on owning edges and a simultaneous destination clock samples the input correctly. The original assertion still has a replayed startup counterexample: no source edge occurs and the input holds its unconstrained initial value throughout. R9 adds validation against the elaborated top input ports and repeats the `PROVEN` result and all three certificate checks. |
| Q15 | R17 exports the original R6 bound-checker counterexample through `dev-export-event-vcd`. Importing the resulting VCD preserves the checker register `t.u.mon.m_d` and its sampled values. Export rejects a modified event schedule with exit 2 and emits no waveform to standard output. The User Guide documents both the native trace and the VCD route. |
| Q16 | R15 bounded and PDR event commands both accepted an existing empty output directory and generated witnesses. Both rejected a nonempty directory and preserved its sentinel file. |
| Q17 | R7 accepts the submitted runtime-base expression in bounded checking and PDR. Searches for the original assertion produce a validated counterexample. At `reg_sel=3`, only eight bits of `d[24 +: 16]` are inside the 32-bit vector, so the assertion's assumed zero padding is too strong. Dedicated in-range and partial-overlap properties both returned `PROVEN` and their certificates returned `PROOF_REVALIDATED`. A property requiring zero padding failed and its witness returned `REVALIDATED`. Tests cover both indexed directions, ascending and descending vectors, and a signed negative bound. R6 also confirmed the top-relative property diagnostic. |

### R147 through R149 functional closeout

| Review finding | Evidence on the audited builds |
| --- | --- |
| Q1, Q2, Q5, Q9 | R147 evaluates the original fixtures and matches the expected default branch, concatenation values, function result, and selected conditional-compilation branch. |
| Q3, Q4, Q6, Q7, Q8 | R147 lowers the original cast, power, and negedge fixtures, preserves the original 4,128-bit declaration, and reports the unsupported simulation-only real declaration at its source. R148 revalidates reset and hold proofs for the power-loop counter and the mixed-edge and reset-list assertions. |
| Q10, Q11 | R147 revalidates the two-clock reset proof and reports the Windows executable's build ID, checked-out commit, and dirty flag. |
| Q13 | R147 revalidates both archived cover witnesses at steps 24 and 23. R148 help documents the existing query limit option. |
| Q14 | R147 proves and revalidates the bound property after the owning clock starts. The unbound counterexample replays on the same fixture. |
| Q15 | R148 accepts the actual two-state event-export signature for strict VCD display import. Exporting the original checker witness and importing it preserves the hierarchical checker register and all three sample values. Imported VCD has formal_evidence false. The strict importer still rejects a missing sampling event. |
| Q16 | R147 proves that both event commands accept an existing empty evidence directory and reject a nonempty one while preserving its sentinel file. Both new cover witnesses revalidate. |
| Q17 | The counterexample from the original assertion replays on R147. The submitted assertion requires zero padding at the partial overlap, which is stronger than the supported two-state model. |

On R149, the original ZIP fixtures again pass the functional checks above. The parameter cast produces 30 from a four-bit input of 15. The loop-index cast distinguishes an in-range input of 3 from an out-of-range input of 4. Both archived covers and both original Q14 and Q17 counterexamples replay against the sources extracted directly from the ZIP. The reset/hold, mixed-edge, two-clock reset, and bound-input proofs revalidate. The checker waveform and evidence-directory regression also pass on this same build.

On 2026-12-02, the owner accepted R151 as the closeout for the verified functional issues. Q3A-05 and performance benchmarking, including the extended Q12 run, are deferred to future work.

### Struct and certificate replay follow-up

The R35 Windows build rejected a whole-array runtime assignment pattern whenever the packed struct element contained an enum. R39 accepts nested positional and single-default patterns in continuous and blocking assignments for a packed array or a fixed unpacked array with one dimension. Simple nonblocking assignments also accept patterns for a whole packed struct and a whole packed array of structs. They use the pre-update values of other state. A selected destination, a nonblocking assignment pattern to an unpacked array, and a plain expression in place of a nested enum-bearing element pattern remain outside this subset.

The focused regression checks ascending packed and descending unpacked array order, enum-typed fields, and a clocked assignment that reads the old value of another struct register. The event-mask synthesis runs return PROVEN and PROOF_REVALIDATED. The four-state runs return BOUNDED_PASS and REVALIDATED over two steps, with X and Z included in the input domain. Wrong enum types, wrong pattern element counts, and a nonblocking pattern for a selected destination are rejected.

The unchanged Secure Ibex RTL with FPV_ON=1 generates the same 1,091-signal, 113-property model on R35 and R39. Its original NextStateCheck_A returns BOUNDED_PASS over two steps, REVALIDATED against the source, and ACCEPTED from the standalone DRAT checker. Both proof and replay use --assume-binary-async-reset. The verifier help now lists this option for both command forms.

R41 adds whole-array nonblocking patterns for fixed one-dimensional unpacked struct arrays and selected-element patterns for packed and fixed unpacked struct arrays. The same fixture proves a fixed-index continuous driver, a blocking write with a conditional runtime index, and sampled nonblocking writes and resets. The proof checks both valid indices in opposite array directions, preservation of the other element, and the hold behavior for out-of-range indices. The four-state proof also checks the hold behavior for X and Z. The R39 baseline rejects the selected procedural pattern. R41 proves the event assertion and revalidates the proof, and the two-step four-state certificate revalidates. Changing a single enum field in a continuously driven element produces a counterexample, which replays successfully. The Secure Ibex FPV_ON=1 model remains identical to R38, with 1,091 signals and 113 properties. R41 still excluded nested field destinations and multi-dimensional selected struct arrays.

R44 accepts patterns targeting nested packed struct fields, including a field in a fully indexed multidimensional element. It also accepts whole multidimensional packed struct array patterns, with positional entries and single-default entries per dimension. The regression uses mixed array directions, a nonzero field offset, and independent packed value expectations. It proves the exact writes and retention in the event-mask synthesis profile and revalidates a two-step four-state certificate, including unknown selectors. It rejects a mismatched enum inside a selected field and a field access with a missing index. The unchanged Secure Ibex model still has 1,091 signals and 113 properties. The original two-step NextStateCheck_A certificate revalidates and passes standalone DRAT checking on R44.

R45 accepts a typed struct value in place of a terminal nested assignment pattern in an enum-bearing struct array. The regression verifies declared struct variables and constants, a nested field at a nonzero offset, an indexed source, and compatible conditional arms in continuous, blocking and nonblocking assignments. It rejects a same-width packed vector, a struct with a different nominal enum, and a conditional with a mismatched arm. The two-state event proofs and two-step four-state certificates revalidate. R44 rejects the first typed-value case. The 191-manifest comparison and the full Secure Ibex FPV_ON=1 transition model match the previous qualified outputs. NextStateCheck_A revalidates and passes standalone DRAT checking on R45. Named casts and function results used as enum-bearing struct pattern entries remain outside the covered subset.

R47 extends enum-bearing struct array entries to named packed-struct casts and calls with a declared packed-struct result. The frontend records the cast or call layout only while checking an array pattern, so the lowered model schema is unchanged. The four-state frontend also accepts automatic functions with a packed-struct return declaration. The regression proves compatible casts and returns in continuous and nonblocking assignments, including conditional arms. It rejects casts and calls with a different nominal enum and rejects arithmetic on a typed cast because the whole expression is then an integral value. The event proof and two-step four-state certificate both revalidate. Secure Ibex with FPV_ON=1 still matches the 1,091-signal, 113-property baseline, and the standalone checker accepts the original NextStateCheck_A DRAT certificate.

R48 supports direct assignment patterns for a terminal packed range of structs in continuous, blocking and nonblocking assignments. The focused fixture exercises a descending range, an ascending +: range with a localparam base, a two-dimensional -: range with a runtime index in the outer dimension, and positional versus default patterns. Independent packed value assertions check order and retention. Two-state proofs and two-step four-state certificates revalidate. Invalid direction, out-of-range static bounds, and a runtime base in the terminal indexed range are rejected. A deliberate enum mutation inside the range produces a counterexample that replays. The R47 baseline rejects the selected-range fixture before proof. R48 matches all 191 product manifests and passes all 26 four-state regressions and both historical PDR certificate checks. Secure Ibex with FPV_ON=1 still matches the baseline model, and NextStateCheck_A revalidates and passes standalone DRAT checking.

R50 accepts procedural packed struct patterns with a runtime indexed range base and a constant count. The regression exercises a signed base returned by a function, descending +: and ascending -: selects, blocking and nonblocking writes, and independent expected output for each element. It covers partial overlap at both ends, bases outside the entire array, and four-state X/Z bases. An oversized count and a nonconstant count are rejected. A deliberate enum mutation in the runtime +: path produces a counterexample that replays from source. The source-backed two-state proof and two-step four-state certificate revalidate. Secure Ibex with FPV_ON=1 still matches the 1,091-signal, 113-property baseline, and NextStateCheck_A passes standalone DRAT checking. Continuous drivers still require a constant base. Statically out-of-bounds ranges retain their existing diagnostic.

R51 applies the packed-range overlap rule to statically evaluated ranges. It checks the complete requested pattern and clips only the output write. The regression covers a partially overlapping descending fixed range in split continuous drivers, an ascending constant +: range in a combinational process, and a constant -: window under a variable outer row index in a clocked process. An entirely out-of-range range creates no write or continuous driver, while wrong counts and enum values in its source still receive diagnostics. Event proofs and two-step four-state certificates revalidate. Secure Ibex with FPV_ON=1 retains the baseline model and the independent checker accepts the NextStateCheck_A proof. Continuous drivers still require a constant base, and this feature covers packed dimensions.

R52 accepts direct patterns targeting a slice of a fixed one-dimensional unpacked array of packed structs. Its regression checks descending continuous slices with separate drivers, both dynamic indexed directions on ascending arrays, output ordering, partial overlaps, fully out-of-range slices, and X/Z bases. An invalid enum in an entirely discarded pattern still fails, and a reversed range is diagnosed. The event proof and two-step four-state evidence revalidate. Secure Ibex with FPV_ON=1 keeps the 1,091-signal, 113-property model and the original two-step NextStateCheck_A proof passes independent DRAT checking. Continuous patterns still require a constant base. This change does not introduce unpacked slice expressions as source values.

R54 accepts fixed and variable-base slices of fixed unpacked arrays of packed structs as sources for an assignment to a whole compatible array or a compatible slice. The new fixture checks opposite declaration directions, static and dynamic source windows, partial overlaps, X/Z and entirely invalid reads in the four-state profile, split continuous drivers, and a same-array overlapping blocking copy. A mismatched nominal enum or element count is rejected. The event proof and both two-step four-state certificates revalidate. Secure Ibex with FPV_ON=1 retains the previous transition model, and the standalone checker accepts the original NextStateCheck_A certificate. The feature is for array assignments, with other expression contexts retaining their existing behavior.

#### Packed array fields initialized by enclosing struct patterns

The R56 Windows build rejected a nested assignment pattern targeting a packed array field within a packed struct. The R58 build applies each dimension's declared order and checks enum identity in each packed struct element. The focused fixture covers continuous, blocking and nonblocking assignments, positional and single-default entries, mixed index directions and independent expected bit values. Event-mask PDR and the two-step four-state check both revalidate. Swapping an enum value yields a source-replayed counterexample. The frontend rejects a wrong enum type and a wrong positional count.

The 191 product lowering outcomes match the reference, all 26 four-state command-line regressions pass, and both historical PDR certificates revalidate. Secure Ibex with the original assertions enabled (FPV_ON=1) produces the same serialized four-state model as R56, with 1,091 signals and 113 properties. A fresh two-step check of the original NextStateCheck_A under binary asynchronous reset returned BOUNDED_PASS, revalidated from source, and passed the standalone DRAT checker. See the focused regression (`q3aformal/prototype/tests/test_struct_array_assignment_patterns.py`, local evidence) and [frontend profile documentation](../prototype/source/frontend/README.md).


R59 extends the same packed array fields to conditional expressions. It reuses the scalar packed pattern conditional evaluator and checks each arm against the field's destination layout. The focused regression exercises all three assignment forms, nested and parenthesized conditionals, and mixtures of positional patterns, default patterns and packed value arms. A separate four-state assertion checks the bit merge against IEEE 1800-2017 Table 11-20. Wrong-width and wrong-enum arms are rejected, and a mutant yields a source-replayed counterexample. Secure Ibex with FPV_ON=1 matches the R58 serialized four-state model. The fresh two-step NextStateCheck_A certificate revalidates and passes the standalone DRAT checker.


R65 extends conditional assignment patterns to a whole packed array of structs and to a packed range of struct elements. The target layout applies to each arm. The focused fixture checks a continuous whole-array assignment, a blocking descending slice assignment that can select an ascending packed source, and a clocked slice assignment that preserves the elements outside the range. Event-mask PDR and the two-step four-state certificate both revalidate. Secure Ibex with FPV_ON=1 retains its 1,091-signal, 113-property model. The new two-step NextStateCheck_A certificate revalidates and passes the standalone DRAT checker. Conditional pattern expressions for unpacked arrays or unpacked slices remain outside this change.


R66 extends conditional assignments to fixed one-dimensional unpacked arrays of packed structs and their slices. The focused regression checks declaration order, a compatible unpacked value arm read after a blocking assignment, and unchanged elements outside a clocked slice. In the four-state profile, ambiguous conditions keep logically equal elements and fill the other elements with the packed four-state default. The test verifies this result with explicit expected known and X-valued elements. Event-mask PDR and both two-step four-state certificates revalidate. [IEEE 1800-2017, clauses 7.4.6 and 11.4.11](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=271)


R68 accepts packed struct patterns in automatic local declaration initializers and function return values. It also admits four-state procedural packed struct declarations through the shared typed local path. The focused fixture checks initialization order, local member reads, an early return, an expression with two pattern arms, and a function defined inside a named generate block. The event-mask proof and two-step four-state certificate both revalidate. A wrong enum field type and a read before local initialization are rejected. The original Q5 source and manifest from the review archive still elaborate and produce the same four-state model as R66.


R69 supports runtime bit and indexed part-select reads on packed vector fields of structs. The regression checks direct fields and fields on a runtime-indexed packed or unpacked struct array element. It uses independent packed vectors with ascending and descending bounds, signed runtime labels, and both indexed directions. The four-state fixture checks partial clipping and X/Z indices with explicit expected bits. The event-mask proof and four-state certificates revalidate.


R71 supports blocking and nonblocking writes to a packed vector field through a runtime bit index or an indexed part-select. The destination model keeps the field's offset and the declared direction. It converts the source to the full slice width before applying any overlap. The focused regression checks ascending and descending fields, both indexed directions, a narrowed source, overlapping writes in source order, updates inside a selected unpacked array element, and retention for indices with no valid destination. It proves the expected behavior in event-mask synthesis and revalidates the two-step four-state certificate with symbolic X/Z indices. Compound assignments to dynamic or clipped ranges are rejected.


R72 extends blocking compound assignments to dynamic and clipped indexed ranges in a final packed vector dimension of a struct field. The operation reads the full slice from its prior value, then writes only overlapping lanes. The regression checks a carry across two bits, clipping at both ends, a static clipped XOR, and a runtime XOR on a field in a selected unpacked struct array element. The four-state proof checks arithmetic with an out-of-range source bit and retention on an X/Z index. Event-mask PDR and the two-step four-state certificates revalidate. R71 rejects the same fixture before model construction.


R73 extends indexed part-select reads and compound writes to ranges that span whole elements of a multidimensional packed field. The regression checks two-bit elements with ascending and descending outer bounds, runtime and constant clipped reads, pre-write values during XOR, and retention on an unknown runtime base. The event-mask proof and both two-step four-state certificates revalidate.


R75 handles continuous assignments to statically clipped packed vector fields in struct elements. It sizes the right-hand value to the full requested range and then drives the overlapping bits. A fully out-of-range assignment still validates the source and adds no driver, including when the destination already has a whole-value driver. The fixture checks ascending and descending field bounds, both indexed directions, fixed ranges, signed and unsigned source sizing, and duplicate driver detection.

R79 fixes reads from a fixed part-select of a packed struct field when the selected range extends outside the declaration. In the four-state profile, each overlapping bit preserves its source value and each missing bit reads as X. The regression checks descending and ascending fields, a wholly invalid range, a field of a runtime-selected struct array element, and a field with two packed dimensions. Reverse directions and widths above the profile limit are rejected. The proof revalidates at two steps. On Windows the struct regression and all 26 four-state command-line tests pass, and 191 product lowering cases match the baseline. The Secure Ibex configuration in the post-clock assertion fixture retains byte-identical transition models between R78 and R79 with FPV_ON=1, 1,082 signals, and 102 properties. A new two-step NextStateCheck_A certificate revalidates and passes the standalone DRAT checker.

R80 applies the same fixed-range read to the two-state event-mask synthesis profile and handles constant-base indexed reads that cross a packed struct field boundary. The regression proves the expected in-bounds data for ascending and descending declarations, both indexed directions, and whole elements of a multidimensional field. Two independent cover witnesses with different out-of-range values revalidate from source, confirming those bits are unconstrained. The Windows struct regression, all 26 four-state CLI cases, and both historical PDR certificate checks pass. All 191 product lowering outcomes match the reference, and the Secure Ibex four-state model from R79 is byte-identical with FPV_ON=1.

R81 supports constant index keys in whole-array assignment patterns for packed structs. The same binding logic handles constant array initializers and runtime assignments to packed fields and fixed unpacked arrays. Keys use the declared indices rather than source entry order. Default entries fill the omitted indices. Regression checks cover ascending and descending labels, negative labels, parameter arithmetic, and nested enum fields. Duplicate, missing, out-of-range and dynamic indices produce errors. Index keys on selected array ranges remain unsupported. The focused event-mask proof and two-step four-state proof revalidate. The Windows struct suite and all 26 four-state CLI cases pass, and all 191 product lowering outcomes match the reference. Secure Ibex with FPV_ON=1 and the unchanged Q5 and Q6 review fixtures produce the same serialized models as R80.

R82 resolves a package constant used directly as an index key in a constant array of packed structs. A field with the same spelling retains its member name. The focused fixture checks a direct key, a computed key, default values, enum fields, unresolved and duplicate keys, and an unknown field. A dynamic key in a runtime array pattern now receives a pattern-specific diagnostic. The event-mask and two-step four-state certificates revalidate. The Windows struct suite, 26 four-state CLI cases, two historical PDR certificates, and 191 product lowering comparisons pass. Of the ten unchanged archive cases that call --elaborate-project, nine elaborate successfully and the tenth reports that real is simulation-only. Secure Ibex with FPV_ON=1 matches the prior model hash, and the new two-step NextStateCheck_A certificate revalidates and passes standalone DRAT checking. The R82 Windows version fields match the checkout.

R83 supports constant index keys on fixed slices and constant-base indexed slices of packed and fixed unpacked struct arrays. Binding follows the actual slice labels, including negative labels and partly out-of-bounds slices. All keyed values are type-checked before overlapping lanes are written. R84 also supports runtime-base indexed slices. For the fixed pattern type, +: anchors the labels at the low bound of the declared dimension and -: anchors at the high bound. The runtime base controls write placement. Slang 11 independently elaborates both focused fixtures and reports the corresponding fixed slice types. Q3AFORMAL revalidates the event-mask proofs and two-step four-state certificates for continuous, blocking and nonblocking assignments. The regression checks clipping, negative and unknown bases, preserved state outside the slice, and rejection of invalid keys and incorrectly typed enum fields. The Windows struct suite, 26 four-state CLI cases, two historical PDR certificates, and 191 product lowering comparisons pass. Secure Ibex with FPV_ON=1 retains the prior model hash, and the fresh two-step NextStateCheck_A certificate revalidates and passes standalone DRAT checking.

R85 fixes scalar defaults in assignment patterns whose destination elements are packed structs. R84 incorrectly zero-extended a one-bit value to each complete struct, and its source replay reported a counterexample. R85 applies the scalar to each field at that field width, including nested scalar struct fields. A compatible typed struct default supplies the element as a whole. The rule applies to constant array initializers and runtime assignments. The regression covers nested packed structs, a typed default, an explicit key overriding a scalar default, and an enum type mismatch. Slang 11 elaborates the new RTL and independently reports the expected constant table values. The Windows struct suite, all 26 four-state CLI cases, two historical PDR certificates, and all 191 product lowering comparisons pass. Secure Ibex with FPV_ON=1 retains the prior model hash, and the fresh two-step NextStateCheck_A certificate revalidates and passes standalone DRAT checking. Propagation into array-valued members and defaults for multidimensional aggregate elements require separate coverage.

R86 extends scalar default propagation through array-valued fields and multidimensional packed struct arrays. It sizes each scalar field or simple packed vector using its declared type. A typed packed array with matching dimensions and element layout supplies the whole matching element. The focused fixture covers a struct containing an array of structs and a multidimensional packed logic field, a packed matrix of structs, a typed row, and both scalar and typed constant initializers. Slang 11 independently elaborates the fixture and evaluates the expected constant values. With case equality for the four-state inputs, R85 reports a counterexample and R86 returns BOUNDED_PASS and REVALIDATED at two steps. The event-mask proof also revalidates. The Windows struct suite, all 26 four-state CLI cases, two historical PDR certificates, and all 191 product lowering comparisons pass. Secure Ibex with FPV_ON=1 retains the prior model hash. The fresh two-step NextStateCheck_A certificate revalidates and passes standalone DRAT checking.

R87 records the sampling edge for RTL state, generated and hierarchical state, assertions, and sampled history. The four-state inspection command reports mixed edge metadata. Separate history chains carry the same sampled expression when two properties sample it on opposite edges. Mixed-edge proof and stimulus replay reject the model before producing evidence. The remaining scheduler work is to sequence pre-edge sampling, edge-specific nonblocking updates, and reset events consistently in the SAT encoder, source replay, and evidence format. The existing single-falling-edge fixture has a byte-identical serialized model. The 26 four-state CLI cases, 191 product lowering comparisons, and two historical PDR certificates pass on Windows. Secure Ibex with FPV_ON=1 keeps the prior model hash and the fresh bounded NextStateCheck_A certificate passes standalone DRAT checking.

R88 executes directed four-state stimulus on alternating positive and negative edges. RTL and history registers update only on their own edges, with asynchronous reset honored between samples and on the opposite edge. Each property matches and counts delays on its own edge. Temporal reset cancellation checks intervening edges. Cover and assertion failure indices identify physical input rows. Mixed-edge VCD includes the alternating clock level. The regression checks the v2 header, a falling-edge cover, both history chains, an intervening reset pulse, and a deliberate assertion mutation. Icarus Verilog independently reproduces the seven pre-edge register samples, including the intermediate asynchronous reset. The Windows struct suite, 26 four-state CLI cases, 191 product lowering comparisons, and two historical PDR certificates pass. Secure Ibex with FPV_ON=1 retains its model hash and the bounded NextStateCheck_A certificate passes standalone DRAT checking. Mixed-edge SAT proof and SAT witness verification remain open.

R89 encodes both edges in the four-state SAT engine and replays SAT results on the same schedule. Assumptions constrain only the edge declared by their property. State and sampled history hold on the other edge, with asynchronous reset honored. The bound is the last edge row in a schedule that starts at posedge. The regression checks both assertion edges, the intervening reset guard, a falling-edge cover, an X input on the opposite edge from a known-value assumption, a bound that omits falling edges, and a saved counterexample for a falling-edge assertion mutation. Both edge-specific DRAT certificates pass the independent checker and are rejected at a different bound. The original cover witness revalidates following rejection of a corrupted header. The 26 four-state CLI cases, 191 product lowering comparisons and two historical PDR certificates pass on Windows. Secure Ibex with FPV_ON=1 retains the prior model hash and the fresh two-step NextStateCheck_A certificate passes standalone DRAT checking.

## November 29 review and triage

*Original record `Q3AFORMAL_REVIEW_TRIAGE_2026-11-29.md`. Original title: Q3AFORMAL Review Triage — 2026-11-29.*

### Scope

This report checks the supplied Q3A-01–Q3A-12 review against the current Q3AFORMAL source, focused reproductions, and the post-fix build. Historical build observations are not treated as current behavior unless they reproduce. No design RTL was modified. The AXI2TLUL example remains a live-input draft and has not been formally verified.

### Findings and disposition

| Issue | Disposition | Evidence / remaining work |
|---|---|---|
| Q3A-01 — `bind` monitor reads an output state port | Fixed in the current source. Both the top-level case and the child-instance register-output case now preserve the state target and allow an unrelated BMC query to complete with `BOUNDED_PASS`. | `prototype/tests/test_q3a_review_regressions.ps1` covers both cases, including a bound child monitor and a direct child-state output connection to a top-level output. Both passed on the post-fix source build recorded below. |
| Q3A-02 — `$bits(expr)'(value)` sizing cast | The direct `$bits(signal)` query works in the legacy profile. Integral size casts, including `$bits(signal)'(value)`, are now supported in the opt-in `Q3A-P0-R0.10` profile; they remain outside `Q3A-P0-R0.9.1` for compatibility. | Regression checks width resolution, T-IR width, and a source-replayed BMC witness in R0.10. The AXI2TLUL manifest still needs the new profile selected, and the bridge remains blocked earlier by asynchronous reset. |
| Q3A-03 — implication consequent starts with `##` | Reproduced and fixed. The parser now accepts a leading sequence delay in an implication consequent. | Regression checks `req |-> ##2 ack` with a replay-validated BMC counterexample, then proves `req |-> ##2 1'b1` with PDR and rechecks its certificate using `verify-pdr`. |
| Q3A-04 — single-statement `always_ff` | Not reproduced. Current source parses and lowers `always_ff @(posedge clk) q <= a;`. | Included in the accepted-construct probe results under `example/results/runs/q3a-tool-review-20261129/probes/accepted-constructs/`. |
| Q3A-05 — typed `parameter int` | Not reproduced. Current source parses and lowers `parameter int W` and `localparam int K` in the released profile. | `probes/ff_param.q3a` and accepted-construct probe results. |
| Q3A-06 — vague diagnostics for unsupported constructs | Partly reproduced and improved. The two-state product profile R0.10 now covers multiplication, all seven unary reductions, two-state case equality/inequality, arithmetic right shift and integral size casts. Constructs available only in development profiles remain explicitly profile-scoped. Recognized out-of-profile forms return `UNSUPPORTED` for `default clocking`, SVA `not`, unbounded consequent ranges, procedural immediate assertions, `case inside`, and legacy-profile use of the R0.10 operators. | `test_q3a_review_regressions.ps1` checks positive proof/lowering behavior, counterexample replay, and legacy-profile diagnostics. This is a qualified subset expansion, not full IEEE 1800 conformance. |
| Q3A-07 — inconsistent `UNSUPPORTED` vs error statuses | Improved for the recognized constructs above. A supported construct proceeds; a recognized out-of-profile construct returns `UNSUPPORTED`; malformed input remains `SETUP_ERROR`; an invalid elaborated design remains `ELABORATION_ERROR`. | The statuses intentionally remain distinct because they describe different failure causes. The focused regression checks `UNSUPPORTED` classification. Other unrecognized grammar gaps may still need dedicated diagnostics. |
| Q3A-08 — exit-code differences among commands | R78 adds an opt-in `--json` mode to `--parse-project`, `--elaborate-project`, and `properties`. The mode uses product exit codes and source diagnostics. The original invocation keeps its historical exit code. | The product CLI regression checks matching project identities, malformed syntax, recognized unsupported syntax, failed elaboration, and a missing manifest. |
| Q3A-09 — no initial-reset assumption | Version 2 manifests now support an explicit `initial STATE_SIGNAL VALUE` frame-zero constraint for packed sequential state in all current lowered engines. It does not imply reset; state omitted from the directive remains unconstrained. The separate development-only `initial_reset` remains an asynchronous-reset input assumption for the event-mask synthesis profile. | The new regression covers BMC, PDR, proof revalidation, and source-backed witness replay; the Windows R62 regression confirms the constrained and unconstrained cases. No reset is inferred implicitly. |
| Q3A-10 — `.f` filelist reader | Manifest v2 supports ordered `.f` input with `-f`/`-F`, `+incdir` and `+define`. Resolved paths must remain under the project root or a declared `source_root`. Windows R62 adds `-y` and `+libext` for on-demand module lookup by filename, including transitive dependencies. | The filelist regression (`q3aformal/prototype/tests/test_manifest_filelists.py`, local evidence) passed on Windows R61. The R62 regression also checks directory and suffix precedence, explicit source priority, ignored unrelated library files, and library-backed replay. All 191 legacy manifest lowering outcomes match the reference. |
| Q3A-11 — documentation contradictions | Earlier corrections remain. This follow-up also clarifies the release-vs-development `initial_reset` boundary, BMC `BOUNDED_PASS` evidence, PDR bundle conclusions, R0.10 `>>>` support, and the current bundle layout. | `Q3AFORMAL_SPECIFICATION.md`, `q3aformal/prototype/source/bundle/README.md`, and `q3aformal/prototype/source/replay/README.md` now describe these scopes. |
| Q3A-12 — CLI usability | Partly fixed and clarified. Windows R76 accepts `--parameter`, `--timeout-ms`, `--cancel-file`, and `--run-record` as complete options anywhere after the `prove` manifest. Product `BOUNDED_PASS` remains exit code `1` because a bounded miss is not an unbounded proof. | The product CLI tests interleaved parameters and run controls, checks the PDR certificate, and rejects duplicate parameters or missing option values. User Guide clarifies automatic bundles: product `prove` creates a default bundle only for a replayed witness; legacy `--bmc` does not. Event-mask profile errors now name the applicable `dev-*` commands. |

### Include resolution correctness

The Windows R62 executable could prove a synthetic property using the wrong header when a project-local path collided with the namespace of a declared external source root. A separate R62 fixture used parent traversal to select the header of another declared root. R64 rejects both cases before constructing a model. It preserves parent-relative includes within an external root and cross-root lookup through an explicit include directory. A project-local source root allocates no external namespace.

New version 2 bundles record the exact external root count for source-backed reconstruction. The regression reopens a same-root include, an explicitly configured external include, and a local-only include. R64 also rejects source-backed replay of an R62 bundle created from the cross-root traversal fixture. Legacy bundles without the count use the number of manifest root declarations as an upper bound. A legacy bundle whose local paths match the reserved namespace may require regeneration.

### Verification performed

The following focused regressions passed on the modified source. Core regressions were rerun on the final development-profile executable before installation; the installation was then checked with the review, product CLI, and SVA boundary suites:

- `test_q3a_review_regressions.ps1`: R0.10 integral size cast, packed multiplication, all seven reductions, case equality/inequality, arithmetic right shift, top-level and child-instance output-state bind, leading-delay BMC replay, leading-delay PDR certificate verification, and legacy/out-of-profile diagnostics.
- `test_product_prove_cli.ps1`: product statuses, engine errors, resource limits, and timeout placement after engine options.
- `test_product_sva_profile_boundaries.ps1`: 40 unsupported-profile cases across inline and standalone properties and all three engines.
- `test_gate_a_rejections.ps1`: all 38 intended negative vectors rejected; obsolete generic-`always` rejection was removed because recognized generic forms are product-supported.
- Selected default-profile `test_linux_cli.py` regressions passed for procedural `for`, enum state machines, package packed types, packed structs, automatic tasks, and legacy `always`/case forms.
- Selected opt-in development regressions passed for asynchronous reset, two-clock hierarchical event scheduling, unpacked memory, and four-state unknown detection.

Both `test_product_prove_cli.ps1` and `test_product_sva_profile_boundaries.ps1` passed on the final R0.10-capable development executable and again on the installed executable. Selected `test_linux_cli.py` regressions for baseline proof, asynchronous reset event edges, hierarchical two-clock events, and unpacked event memory passed on the final executable. Port-width mismatch cases still return `ELABORATION_ERROR`, and no implicit resizing was added.

### Build and installation record

The review builds are retained under `example/results/runs/`. The latest full-development build has been installed over the existing R17 installation.

- Installed path: `C:\HQuan\Tools\Q3AFORMAL-R17\prototype\bin\q3aformal-sourcecheck.exe`
- Installed build ID: `a0637da928eb9021da245e9102e860af14f998cacf06afb4d7950e284c5cf7a0` (all five development profiles enabled).
- Installed `q3aformal-sourcecheck.exe` SHA-256: `f40fa8d8c2d1d2d071559f147369096e455ad7337191b03ec64efe072a6d1f0d`.
- Installed `q3aformal-proofcheck.exe` SHA-256: `54963fc91be889ea76b682a45b33ccf989f90c47fcf86bdad2c84663a034ef6c`.
- Previous binaries are retained at `example/results/runs/child-instance-bind-repro-20261129/build/rollback-before-install/` (sourcecheck SHA-256 `38ecf8efb87c2ea1ce1148254b6b660a13df029049c412354c18685dfa795bab`; proofcheck SHA-256 `007bd79d58f7e2c128911f2f4307fb79666956182b251b0ea93630d38c82a14a`).
- Installation verification: installed sourcecheck `--version`, proofcheck `--version`, and `test_q3a_review_regressions.ps1` passed. `package-manifest.json` was updated with the installed build identity and executable checksums.

### Remaining blockers before AXI2TLUL verification

The `$bits` parser blocker is closed for the tested form, but the live bridge has other frontend/model blockers, including asynchronous-reset event controls. The revised AXI2TLUL plan is still a draft awaiting sign-off. Tool readiness does not imply a bridge proof, and no SVA proof run is claimed here.

### Unsupported-structure audit requested on 2026-11-29

The quoted review describes the legacy `Q3A-P0-R0.9.1` product boundary, not every profile present in the current source tree. The new `Q3A-P0-R0.10` profile promotes selected two-state operators that the product SAT encoder and source replayer can both implement. The legacy profile remains unchanged, and both profiles keep exact-width connected ports.

| Review area | Current disposition |
|---|---|
| Clock/reset | R0.9.1/R0.10 product `prove` still requires the single positive-edge/synchronous-reset model. Version 2 manifest initial-state constraints can seed packed sequential state explicitly at frame zero. The separately built event-mask development profile has checked asynchronous-reset and two-clock hierarchy regressions, with `dev-*` commands and its own scheduling contract. General IEEE event-region scheduling is not established. |
| Processes | Product regressions already accept `always_ff`, complete `always_comb`, recognized `always @*`/`always @(*)`, and `always @(posedge clk)` forms. Latches, arbitrary event lists, and startup writes to normal RTL state remain outside the product model. |
| Types/subprograms/loops | Packed `typedef`, `enum`, `struct packed`, package packed types, automatic functions/tasks, and finite procedural `for` were reproduced on the default product `prove` path. Unpacked memory has a separate development profile. Union/interface/modport/class support is not established; non-automatic subprograms remain rejected. |
| Operators | R0.10 adds `*`, unary reductions, two-state `===`/`!==`, `>>>`, and integral size casts with SAT/replay evidence. `$bits` and `$signed` are available in the existing frontend. R120 also adds runtime `/` and `%` in R0.10. R122 adds runtime integral `**` with proof and replay evidence. |
| X/Z and width | R0.10 remains two-state. The four-state development profile passed an X-detection regression through its separate commands. Connected module ports must still match exactly; width extension/truncation at a port remains rejected by design and by the owner-approved rule. |

The unsupported list mixed real product limits with features already supported in the current source. The remaining product work is not just a parser switch: integrating asynchronous/multi-clock semantics into the ordinary product `prove` contract, generic memory support, and the interface family still require implementation and evidence. Automatic packed subprograms and finite loops are already proof-qualified in the existing product path. The AXI2TLUL snapshot reviewed here uses asynchronous-reset event controls outside its selected single-clock product profile. The event-mask synthesis development profile supports standalone hierarchical properties and input-only bound checkers in the tested configurations. R135 reran the current AXI2TLUL example's event-mask manifest. The TL-A valid stability assertion proved and the reset-release cover reached step 2. Both evidence sets revalidated. A complete property sweep was outside that rerun.

### Verification rerun for the unsupported-structure request

The review-specific and full frontend regressions were rerun on a clean build from the current repository source with all development profiles enabled. The source build was retained at `example/results/runs/q3a-tool-review-20261129/build/current-source-all-profiles/`.

- Build ID: `21defa184262b18f3e5db6d45dbe3f0e24ebc63bdb1ad910694ec8fe0cff17c2`.
- SHA-256: `72f2bbd8f3651599b858616b567454e98dcc515a125229adb6389a97a2c43d39`.
- `test_q3a_review_regressions.ps1`: passed against that build, including R0.10 arithmetic/reduction/cast operators, BMC witness replay, leading-delay SVA, independent PDR certificate checking, and explicit `UNSUPPORTED` diagnostics.
- `test_linux_cli.py`: full suite passed against that build with the independent proof checker. On Windows, the test's temporary-directory prefix was changed in-memory to ASCII because the existing `q3a-unix-Đồng-` prefix cannot be converted by the Windows filesystem path implementation; the repository test file itself was not changed for that workaround.
- Two stale test expectations were corrected in the repository: the event-mask profile test now checks the current command-specific error text, and the `$bits(signal)'(value)` proof explicitly selects R0.10, where that syntax is supported.

This does not mean every construct in the quoted list is now supported by the ordinary product `prove` command. Packed `typedef`/`enum`/`struct`, packages, automatic functions/tasks, finite procedural loops, and the R0.10 operators have source and proof/replay coverage in their documented profiles. Asynchronous reset, multiple clocks, selected generic event processes, unpacked memories, and four-state X/Z semantics remain profile-scoped to development commands. Runtime `/` and `%` in the two-state product, general runtime `**`, union/interface/modport, and general event-region simulation remain unsupported. Port connections continue to require exact widths. No design RTL or installed laptop executable was changed by this rerun.

### Follow-up validation of the six-item documentation/code review

The six reported inconsistencies were rechecked against the current specification, bundle/replay documentation, lowering source, and a new focused regression. The reset-policy boundary, bounded-pass evidence scope, PDR verdict description, R0.10 `>>>` scope, and actual bundle directory layout are now stated consistently. For Q3A-01, the nested flattening path now keeps a child sequential output in a private state signal and models the parent port connection as a combinational equation; this avoids making a parent output port the next-state target.

- Build: `example/results/runs/child-instance-bind-repro-20261129/build/q3aformal-sourcecheck.exe`.
- Build ID: `2c01b823654d674c139d53408d5d30500fbf4758a5946b02f7d8f36b49d8e448`.
- SHA-256: `8e65186b3827cf3461598f232dbb2595b05b7e3e0ade69ac799da003bd0690f1`.
- `test_q3a_review_regressions.ps1`: passed, including the new bound child-register-output reproduction and unrelated `BOUNDED_PASS` query.
- A full-development build containing the same fix was installed over `Q3AFORMAL-R17`; the installed regression suite also passed. The pre-install binaries remain available at the rollback path recorded above.

### Follow-up on Q3A-06 and Q3A-07

The R55 product command reported a valid interface declaration as SETUP_ERROR with a generic top-level diagnostic. R56 returns source-located UNSUPPORTED for recognized declarations outside the profile, including interface, class, union typedef and checker. A malformed conditional qualifier still reports SETUP_ERROR, and an unknown instantiated module reports ELABORATION_ERROR.

R56 also accepts unique if, unique0 if and priority if in the supported procedural subset. It preserves the ordered selected statement and makes no exclusivity or completeness assumptions from the qualifiers. The qualification proves the three data paths and reaches and independently replays a cover with both conditions true and the first branch taken. The PDR certificate revalidates.

R97 adds untagged, equal-width packed unions to the event-mask synthesis and four-state development profiles. The fixture reads one member after writing another, nests a union in a packed struct, checks ordered nonblocking writes to overlapping members, and reads an array element using a runtime index. It rejects unequal member widths, tagged unions, and multiple continuous drivers on shared bits. Icarus Verilog independently checks the shared-storage values and the unknown index, and Slang elaborates the RTL. The event-mask proof and bounded four-state certificate revalidate. The independent DRAT checker accepts the four-state certificate. A deliberate write to the wrong half produces a source-replayed counterexample. The Windows struct suite, 26 four-state CLI cases and 191 product lowering comparisons pass. Secure Ibex with FPV_ON=1 retains the same model. The current product profiles continue to reject packed unions.

R98 admits untagged equal-width packed unions in the opt-in Q3A-P0-R0.10 product profile. The product regression covers shared storage, nested fields, ordered nonblocking writes, and fixed-index union array reads. PDR proves the assertion. The standalone DRAT checker accepts initiation, consecution, and safety. A deliberately redirected write produces a BMC counterexample that reopens with a source-model check. The legacy profile rejects the syntax with UNSUPPORTED. Windows review and struct regressions pass, all 26 four-state CLI cases pass, and all 191 product lowering comparisons match the reference. Secure Ibex with FPV_ON=1 retains the previous model. Runtime indices on packed union arrays still require a development profile.

R100 extends Q3A-P0-R0.10 to runtime packed element reads and fixed-width indexed reads. The packed union regression uses a runtime index on a member read, checks ordered writes, and revalidates the counterexample for a redirected write. A two-instance cover demonstrates distinct unconstrained results for the same out-of-range index. The signed-index proof checks both +: and -: across a negative declared bound, including partially out-of-range slices. The standalone DRAT checker accepts initiation, consecution, and safety. The Windows review regressions, struct suite, 26 four-state CLI cases, and 191 reference product lowering comparisons pass. Both historical PDR certificates revalidate. The Secure Ibex model with FPV_ON=1 retains the previous digest. Runtime indexed writes remain outside the two-state product profile.

R102 extends Q3A-P0-R0.10 to procedural writes of non-enum fields in packed struct arrays through runtime indices. R100 rejected the submitted form in both combinational and sequential lowering. Three properties prove the blocking update, the ordered nonblocking update, and state retention when the signed index is outside the declared range. The standalone DRAT checker accepts all nine proof obligations. A separate child-instance proof revalidates. A deliberately redirected write produces a source-replayed counterexample. Windows review regressions and 26 four-state CLI cases pass. All 191 reference product lowering comparisons match. The Secure Ibex model with FPV_ON=1 retains the previous digest. R0.9.1 continues to reject this destination form.

R104 accepts assignments to whole enum fields selected through a runtime packed-struct array index in Q3A-P0-R0.10. The combinational proof uses an explicit named enum cast. The sequential proof uses a value of the same enum type. The standalone DRAT checker accepts all six obligations. A package-qualified cast also proves and revalidates. Raw bits and a distinct enum type with the same width and encoding are rejected with the established enum type diagnostic. A mutation that always writes the idle enumerator creates a source-replayed counterexample. The 191 reference product lowerings, 26 four-state CLI tests, and Windows review regressions pass. The Secure Ibex model digest with FPV_ON=1 matches R102.

R105 supports copying a packed struct value into a complete packed array element or nested struct selected by a runtime index in Q3A-P0-R0.10. The proof checks descending and ascending declarations, preservation of adjacent fields, ordered nonblocking assignments, and retention on an out-of-range index. All three properties return PROVEN and the standalone DRAT checker accepts all nine obligations. A wrong-index mutation produces a source-replayed counterexample. The 191 reference product lowerings, 26 four-state CLI cases, and Windows review regressions pass. The Secure Ibex model with FPV_ON=1 retains its prior digest. Inline assignment-pattern syntax remains restricted to the development profiles.

R106 enables procedural assignment patterns for packed struct destinations in Q3A-P0-R0.10. The regression covers keyed and positional elements, a whole-array nested default, nested destinations, and patterns in conditional branches. Three properties prove blocking and nonblocking updates and retention for an out-of-range element. The standalone DRAT checker accepts all nine obligations. A well-typed wrong enum value produces a source-replayed counterexample. A raw bit vector in the enum field is rejected with a field-specific type diagnostic. The product reference lowerings, four-state CLI cases, and Windows review regressions pass. The Secure Ibex model with FPV_ON=1 retains its digest. Continuous assignment patterns still require a development profile.

R107 accepts continuous assignment patterns for packed structs, whole packed struct arrays, and constant-index elements in Q3A-P0-R0.10. The regression proves keyed, positional, conditional, and nested default patterns against explicit packed values. The standalone DRAT checker accepts all three obligations. Overlapping element drivers report both source locations, and an invalid enum expression identifies the affected field. A wrong enumerator mutation produces a source-replayed counterexample. Windows review regressions, 26 four-state CLI cases, and 191 reference product lowerings pass. The Secure Ibex model with FPV_ON=1 retains its prior digest.

R108 admits disjoint combinational drivers for a packed aggregate in Q3A-P0-R0.10. The regression combines separate always_comb processes and a continuous assignment in the top module and a child instance. A dependency between separate fields evaluates correctly, and the standalone DRAT checker accepts all three obligations. Source-backed replay revalidates the counterexample after a child field equation is changed. Overlapping slices, incomplete assignment coverage, and a genuine combinational cycle are rejected. Windows review regressions, 26 four-state CLI cases, and 191 reference product lowerings pass. The Secure Ibex model with FPV_ON=1 retains its prior digest.

R109 fixes static out-of-range packed reads in Q3A-P0-R0.10. Constant ranges and indexed part-selects preserve in-range lanes and introduce unconstrained bits for the out-of-range positions. The regression proves descending and ascending field reads with negative bounds, a two-bit packed lane stride, and a fully out-of-range element followed by member selection. The standalone DRAT checker accepts all three proof obligations. Cover traces with out-of-range bits all zero and all one both replay from RTL. A reversed fixed range still reports an elaboration error. Windows review regressions, 26 four-state CLI cases, and 191 reference product lowerings pass. The Secure Ibex model with FPV_ON=1 retains its prior digest.

R110 fixes direct nested packed reads in Q3A-P0-R0.10 when an inner out-of-range read supplies the outer index. On a known-index path the outer bit or indexed part-select keeps its normal value. On an unknown-index path the outer result is unconstrained. The in-range property returns PROVEN and all three DRAT obligations pass the standalone checker. Both out-of-range cover bundles revalidate from RTL. R109 reports BOUNDED_COVER_MISS for the all-one outcome on a zero-valued source. R110 reaches that outcome and the all-zero outcome. Propagation through a separate RTL intermediate signal remains open and reproduces BOUNDED_COVER_MISS. Windows review regressions, 26 four-state CLI cases, and 191 reference product lowerings pass. The Secure Ibex model with FPV_ON=1 retains its prior digest.

R111 propagates unknown packed read indices through flattened combinational drivers in Q3A-P0-R0.10. The two-hop alias that returned BOUNDED_COVER_MISS in R110 now reaches both values for the outer bit and indexed part-select. Both source-backed cover bundles revalidate. The known-index property returns PROVEN and all three standalone DRAT checks pass. An independent child-port connection case also proves and replays its cover. The direct-index regression stays in the suite. Windows review regressions, 26 four-state CLI cases, and 191 reference product lowerings pass. The Secure Ibex model with FPV_ON=1 retains its prior digest. Tracking stops at sequential state.

R112 tracks unknown packed read indices through sequential state in Q3A-P0-R0.10. A validity bit is added for each affected register that can feed an indexed read. Frame-zero RTL values remain binary and unconstrained. The register reset, valid capture, and valid hold assertions all return PROVEN. All nine DRAT obligations pass the standalone checker. The hold and reset-recovery cover bundles replay from RTL. A separate two-stage pipeline reset proof and cover also pass. The registered hold cover returned BOUNDED_COVER_MISS in R111. Windows review regressions, 26 four-state CLI cases, and 191 reference product lowerings pass. The Secure Ibex model with FPV_ON=1 retains its prior digest.

R113 includes procedural write destinations in packed index validity tracking. The two-state abstraction now retains the old bits as a possible update outcome when an out-of-range read reaches the destination index through a wire or a register. It also retains the projected binary write on potentially unknown paths. The two hold covers that missed in R112 now return COVERED and replay from RTL. Known combinational and sequential writes both prove and the standalone DRAT checker accepts all six obligations. A separate runtime indexed part-select write also proves and replays its hold cover. Windows review regressions, 26 four-state CLI cases, and 191 reference product lowerings pass. The Secure Ibex model with FPV_ON=1 retains its prior digest.

R114 suppresses a procedural packed write when structurally exact validity tracking establishes an unknown destination index. The aliased and registered hold assertions that failed in R113 now prove. Known-index combinational and sequential writes still prove. The standalone DRAT checker accepts all twelve obligations. Both hold covers and the control case with an AND-zero mask replay from RTL. Expressions for which exact validity cannot be inferred retain the conservative hold-or-update abstraction. Windows review regressions, 26 four-state CLI cases, and 191 reference product lowerings pass. The Secure Ibex model with FPV_ON=1 retains its prior digest.

R115 recognizes controlling constants during packed index validity analysis. Full-width AND-zero and OR-one masks restore known indices for reads and writes. The combined proof returned BOUNDED_FAIL in R114 and PROVEN in R115. The standalone DRAT checker accepts all three obligations. The actual masked write and a partially masked two-bit index both have source-replayed cover evidence. The latter confirms that a one-bit OR mask does not clear uncertainty in the other bit. Windows review regressions, 26 four-state CLI cases, and 191 reference product lowerings pass. The Secure Ibex model with FPV_ON=1 retains its prior digest.

R116 follows selected-bit validity through combinational packed slices, concatenations, conditionals, and assignment sizing. R115 falsely failed a property that read and wrote through a known field next to an unknown field. R116 proves it and all three standalone DRAT obligations pass. The unknown sibling still produces a source-replayed cover. A separate case proves a zero-extended bit remains known and replays an unknown sign-extension cover. Windows review regressions, 26 four-state CLI cases, and 191 reference product lowerings pass. The Secure Ibex model with FPV_ON=1 retains its prior digest. Sequential validity is still register-wide.

R117 tracks validity for the register slices used by packed index expressions. A two-stage pipeline with a known index field and an unknown sibling falsely failed in R116. R117 proves the indexed read and write, hold with enable deasserted, and reset. The independent DRAT checker accepts all nine obligations. The unknown sibling still produces a source-replayed cover. Windows review regressions, 26 four-state CLI cases, and 191 reference product lowerings pass. The Secure Ibex model with FPV_ON=1 retains its prior digest.

R118 selects packed index validity from the requested slice of the runtime-selected lane. The same property returns BOUNDED_FAIL in R117 and PROVEN in R118 for ascending and descending declarations. All three standalone DRAT obligations pass. The cover for the unknown lane replays from RTL. A separate case with registered selector arrays also proves and replays its cover. Windows review regressions, 26 four-state CLI cases, and 191 reference product lowerings pass. The Secure Ibex model with FPV_ON=1 retains its prior digest.

R120 adds runtime packed division and remainder to Q3A-P0-R0.10 with matching SAT and source replay. The restoring divider supports signed and unsigned operands at the resolved expression width. The frontend folds nonzero constant division and models a zero divisor with a free value. The Windows regression proves independent quotient and remainder constraints over all four-bit inputs, including the signed minimum divided by minus one, and verifies a constant quotient used as a shift count. The standalone DRAT checker accepts all nine obligations. Zero-divisor covers and a deliberate quotient counterexample replay from RTL. A separate 65-bit cover matches signed and unsigned reference results and replays. The untouched Q17 source runs to FAIL and its witness revalidates. Its top-relative property diagnostic was also checked. The 26 four-state CLI cases and 191 reference product lowerings pass. The Secure Ibex model with FPV_ON=1 retains its prior digest.

R121 enables runtime logical shifts in Q3A-P0-R0.10 using the existing shift-stage SAT encoder. The reference test covers all combinations of four-bit data and a three-bit signed count, negative constant counts, and an eight-bit destination. All three proofs pass all nine standalone DRAT obligations. The unknown-count cover and wrong-fill counterexample replay from RTL. The legacy R0.9.1 proof continues to reject a variable logical shift count. Windows review and struct regressions, 26 four-state CLI cases, and 191 reference product lowerings pass. The Secure Ibex model with FPV_ON=1 retains its prior digest.

R122 adds runtime integral exponentiation to Q3A-P0-R0.10. The result uses the base context width and the exponent uses its own type. The reference tests cover signed, unsigned, and mixed operands, exponent zero, negative exponents, and a widened destination. A separate table generated from integer arithmetic proves all 128 input combinations except the undefined signed result. All twelve standalone DRAT obligations pass. Two covers for undefined or unknown operands and a deliberate counterexample replay from RTL. A 66-bit exponent witness also replays. The legacy profile rejects the operator. Windows review and struct regressions, 26 four-state CLI cases, and 191 reference product lowerings pass. The Secure Ibex model with FPV_ON=1 retains its prior digest. [IEEE 1800-2017, Table 11-4](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=262)

R123 preserves tracked unknown operands in packed addition, subtraction, multiplication, division, remainder, unary plus and unary minus. R122 missed a direct cover and a registered cover because the binary projection made the divisor nonzero and the computed quotient zero. Both covers now replay from RTL. The same direct cover exercises all seven operations. The known-input assertion returns PROVEN and all three standalone DRAT obligations pass. Windows review and struct regressions, 26 four-state CLI cases, and 191 reference product lowerings pass. The Secure Ibex model with FPV_ON=1 retains its prior digest.

R124 supports arithmetic left shift in Q3A-P0-R0.10 and event-mask synthesis. Fixed and runtime counts share the same zero-fill rule as logical left shift. Product assertions check signed packed struct operands, widened destinations and negative counts. Three proofs pass nine standalone DRAT checks. An unknown-count cover and deliberate counterexamples replay from source. An event-mask proof for a registered packed struct shift and an event counterexample also revalidate. R0.9.1 retains its previous operator boundary.

R125 resolves $bits on named members of scalar packed aggregates, including nested structs and whole multidimensional packed fields. The same query can supply a sized cast width. R124 rejects the new fixture at the first member selection. R125 proves the parameterized field-width and cast check with a width override, and all three standalone DRAT checks pass. Event-mask and two-step four-state certificates revalidate. A missing member is diagnosed at its source location. Indexed and hierarchical operands are outside this extension. All 191 product lowering cases match the reference. All 26 four-state command-line cases and both historical PDR certificate checks pass. Secure Ibex with FPV_ON=1 retains the prior model hash.

R126 supports indexed elements in $bits operands, including nested packed array dimensions and module-declared fixed one-dimensional unpacked arrays of packed structs. The result depends on the declared element type, so the index value does not change a width or a sized cast. R125 rejects the packed fixture at the first bracket. R126 proves the parameterized packed fixture with a width override and passes all three standalone DRAT checks. Both development profiles verify the focused cases, including a four-state property that covers X and Z inputs with case equality. A deliberately false cast assertion yields a bounded counterexample whose source-backed bundle revalidates. Undeclared index names and part-select operands are rejected. The reference comparison matches all 191 product lowering cases. All 26 four-state CLI cases and both historical PDR certificate checks pass. The Secure Ibex FPV_ON=1 model digest remains unchanged.

R127 fixes the scope used for $bits on a declared value in a generate block. R126 reports FAIL when a block-local W=2 shadows the module W=5 used to declare a port, and rejects a packed struct declared in the generate block. R127 preserves the port width and resolves generate-local and enclosing generated declarations, including an indexed packed struct field selected by the loop genvar. The test uses two generated iterations with field widths of two and three bits and an inner W=1. Five event proofs and two bounded four-state proofs revalidate from source. The standalone checker accepts all seventeen DRAT certificates. A deliberate assertion requiring the inner width for an enclosing field fails and the witness revalidates. The reference comparison matches all 191 product lowering cases. Secure Ibex with FPV_ON=1 retains the prior model hash.

R128 resolves bare packed typedef queries and named static cast widths in the alias declaration scope. R127 produces a replayed failure when a nested W=2 shadows the module W=5 that defines a packed alias. The new regression checks the module vector alias and an enclosing generate-local struct alias across two genvar iterations, including casts with runtime data. Two event proofs and two bounded four-state proofs revalidate, and all eight standalone DRAT checks pass. A deliberate cast assertion failure replays. Scope-independent aliases keep their existing query names, and the Secure Ibex model with FPV_ON=1 retains the R127 digest. A separate reproducer remains open for a typedef with an extra dimension written at the use site. The model returns four for a two-element array of a five-bit outer alias.

R129 fixes $bits when its type operand adds packed dimensions in a different lexical scope. It evaluates the named element type at the declaration scope and the added dimensions at the query scope. The original two-by-five-bit reproducer changes from a replayed failure to PROVEN. The Windows regression covers ascending and descending dimensions, two additional dimensions on a parameterized packed struct alias, both genvar iterations, and width casts on runtime inputs. Two event proofs and two bounded four-state proofs revalidate, and all eight standalone DRAT checks pass. A deliberate bad cast assertion produces a replayed failure. The 8,194-bit aggregate width exceeds the profile limit and is rejected. Secure Ibex with FPV_ON=1 retains the R128 digest. The 191 product lowering comparisons, 26 four-state CLI cases, and two historical PDR certificate checks pass. A separate signal declaration using the mixed-scope alias still lowers to four bits; that path must preserve the declared element bounds when it builds the signal layout.

R130 preserves the bounds of a packed alias when a signal, packed field, or another typedef uses it in an inner generate scope. It resolves the inherited bounds in the alias declaration scope and the added dimensions in the use scope. The same layout now supplies both signal declarations and $bits type queries. The original two-by-five-bit signal lowers from four bits in R129 to ten. A separate case verifies two 11-bit struct elements, individual field offsets, and a nested alias reused under another shadowing constant. Two fields sharing one bound expression no longer produce a duplicate synthetic declaration. An exact-width 10-bit child instance connection also proves and revalidates. Three event proofs and one bounded four-state proof revalidate and all ten standalone DRAT checks pass. A deliberately wrong field offset yields a replayed counterexample. The 8,194-bit case is still rejected. Secure Ibex with FPV_ON=1 retains the R129 digest. The 191 product lowering comparisons, all 26 four-state CLI cases, and both historical PDR certificate checks pass. A separate open case rejects a named packed struct cast inside an enum-bearing array assignment pattern when the cast width and field layout resolve in different scopes.

R131 fixes named packed struct casts used as values in enum-bearing array assignment patterns across generate scopes. The cast keeps the declared member bounds as well as the declared width. In R130 the original pattern was rejected because those two views described different widths. The regression covers a module typedef and an enclosing generate-local typedef, both containing the same module enum, with 6-bit and 4-bit cast results. It checks keyed and default entries, ascending and descending array bounds, and exact enum and payload bits. The event and bounded four-state proofs revalidate and the standalone checker accepts all four DRAT certificates. A deliberately wrong slice produces a replayed counterexample. A cast with an incompatible enum type of identical width is rejected. Secure Ibex with FPV_ON=1 retains the R130 digest. The results of 191 product lowering comparisons match the reference. The 26 four-state CLI cases and both historical PDR certificate checks pass. A separate open case rejects the pattern when the enum type itself is declared in the enclosing generate block.

R132 resolves the instance-specific identity of a generate-local enum when reconstructing the layout of a packed struct cast or function result. An internal binding survives shadowing of the first enumerator name by a nested localparam. The regression exercises both casts and struct-returning functions in one assignment pattern across two loop iterations, with 4-bit and 5-bit struct layouts. The original rejected case now proves. Two event proofs and two bounded four-state proofs revalidate and all eight standalone DRAT checks pass. An independent same-width enum is rejected and a deliberately wrong payload property produces a replayed witness. Secure Ibex with FPV_ON=1 retains the R131 digest. All 191 product lowering comparisons, 26 four-state CLI cases, and both historical PDR certificate checks pass. A function returning a scalar enum remains outside the accepted profile.

R133 supports automatic functions returning scalar enums in the event-mask synthesis and four-state development profiles. Enum identity follows the declared return type through nested function calls, typed arguments, conditional assignments and packed struct patterns. The focused regression checks package, module and generate-local functions, function-name assignment and explicit return, and X/Z behavior for procedural if and ternary selection. A raw vector return, a distinct enum passed to a typed formal, and an integral expression composed of enum calls are rejected. Three event proofs and three bounded four-state proofs revalidate. The standalone checker accepts all twelve DRAT certificates, and a deliberate wrong assertion produces a replayed witness. Secure Ibex with FPV_ON=1 retains the R132 digest. All 191 product lowering comparisons, 26 four-state CLI cases, and both historical PDR certificate checks pass. Passing the function result directly to an enum input port remains open.

R134 supports direct function calls as child input actuals. Elaboration resolves result width and enum identity at the function declaration scope. Lowering expands the function with the caller's arguments before binding the child input. The original enum-port reproducer now proves. A focused test covers a package function, a wrapper with a nested instance, and a generated function with a parent width shadowed at the call site. The event and bounded four-state proofs revalidate and all four standalone DRAT checks pass. A deliberately wrong assertion yields a replayed witness. A distinct enum of the same width, an integral expression of enum calls, and a two-bit return connected to a three-bit port are rejected. Secure Ibex with FPV_ON=1 retains the R133 digest. All 191 product lowering comparisons, 26 four-state CLI cases, and both historical PDR certificate checks pass. A grouped enum call written with extra parentheses is still rejected by the enum input check.

R135 resolves the nominal enum type as part of port-expression elaboration. Parentheses preserve the operand type. A conditional retains the type only when both branches have the same nominal enum. The regression uses a grouped enum-returning function, a grouped static cast, and a conditional mixing a function result with a packed struct field. The original grouped reproducer proves. The event proof and bounded four-state proof revalidate and the independent checker accepts all four DRAT certificates. Conditional branches with different enum types and arithmetic on an enum are rejected. A deliberate output mismatch produces a replayed witness. Secure Ibex with FPV_ON=1 retains the R134 digest. All 191 product lowering comparisons, 26 four-state CLI cases, and both historical PDR certificate checks pass. Standalone hierarchical assertions, bound checkers, and wildcard/open-port regressions also pass in the event-mask synthesis profile.

R136 preserves a scalar enum's nominal type when reading one complete element of a fixed unpacked array. The frontend also accepts assignments to complete elements when the right-hand enum matches. The regression exercises constant and variable arrays, direct continuous and procedural element writes, an enum value forwarded through an intermediate signal, and signed runtime indices on both ascending and descending declarations. The event proof and two bounded four-state proofs revalidate. The standalone checker accepts all five DRAT certificates. The four-state checks confirm X for out-of-range and X/Z indices. A packed arithmetic result, an array slice wired as one scalar enum, and a plain bit-vector write are rejected. A deliberate output mismatch replays. An additional conditional index also proves and revalidates. A separate procedural runtime-index write proves and revalidates. Secure Ibex with FPV_ON=1 retains the R135 model digest. All 191 reference product lowerings, 26 four-state CLI cases, and both historical PDR certificate checks pass.

R137 strengthens the Q3A-02 regression on the R136 executable. It replaces the self-comparison with a byte-level reference implemented as four independent registers. After asynchronous reset, fixed and indexed packed part-selects agree with that reference through five transitions. The four tested declarations use size-only, ascending, descending, and offset unpacked bounds, with both packed vector directions. Each case reaches a write cover and produces a counterexample for the deliberately wrong low-byte assertion. All eight witnesses revalidate from source. The separate Q3A-05 nine-transition a_pwm rerun on the original manifest stops at the 120-second bounded-search limit. No SAT verdict or waveform was produced. The event-mask memory path rejects negative unpacked bounds with its existing diagnostic.

R138 extends the event-mask memory model to signed constant unpacked bounds. Six layout cases agree with an independent register model through five transitions, and all twelve write-cover and wrong-byte witnesses revalidate. The new layouts include a range crossing zero and an entirely negative descending range. A separate proof verifies that an unsigned index of seven cannot overwrite address minus one. All three DRAT obligations pass the standalone checker, and an out-of-range cover replays. A signed 65-bit index reaches address minus one and its witness replays. The original event-mask profile also proves a synchronous negative-index write. The 65-cell declaration is rejected. Exact-memory development still requires nonnegative bounds and passes its 16 CLI checks and nine standalone proof obligations. All 191 reference product lowerings, 26 four-state CLI cases, and both historical PDR checks pass. Two complete struct-suite attempts stopped at the host memory reserve. The dynamic-range-key proof succeeds and revalidates in isolation. The unpacked-slice event proof remains resource-limited, but the four-state model matches R136 byte for byte and its two-step proof independently revalidates. Secure Ibex with FPV_ON=1 retains the R136 digest. A fixed packed memory slice wired directly to a child input still fails port-width elaboration.

R139 resolves a packed memory-element select when it is used directly as a child input. Elaboration uses the element's declared packed bounds and the shared packed-select rules while keeping the exact formal port-width check. The six memory layouts now pass through child inputs for a fixed part-select, both indexed directions with constant bases, and a single packed bit. They agree with the independent register reference for five transitions. All twelve cover and deliberately wrong assertions replay. A separate proof reads a signed negative RAM address through two levels of module hierarchy after a write. It revalidates and all three standalone DRAT obligations pass. Wrong width, wrong part-select direction and nonconstant width are rejected. All 191 reference product lowerings and 26 four-state CLI cases pass, and Secure Ibex with FPV_ON=1 retains the R138 digest. An indexed part-select with a runtime packed base remains outside this memory path.

R140 supports runtime packed bit positions and indexed part-select bases on event-mask synthesis RAM element reads, including direct child input actuals. Elaboration still requires an exact port width and a constant positive select width no larger than the element. The regression verifies ascending and descending packed declarations, both indexed directions, a signed negative address and base, and partial overlap. It checks the in-range bits against an independent register model for five transitions. A wrong-order counterexample and a partial-overlap cover replay, and a second cover shows that the clipped bits can also take the opposite values. A two-level hierarchy proof revalidates and all three standalone DRAT obligations pass. Nonconstant and oversized widths are rejected. All 191 product comparisons and 26 four-state CLI tests pass, and Secure Ibex with FPV_ON=1 retains the prior model hash. A constant packed base whose slice crosses the declared edge still takes the strict constant-select path and is rejected.

R141 handles a packed RAM element read whose constant bit index or part-select crosses the declared edge, including exact-width connections to child inputs. The event-mask synthesis engine preserves the in-range lanes and supplies unconstrained values for every missing lane. Ascending and descending ranges, partially and entirely absent slices, and single-bit reads are covered. Reversed fixed ranges and oversized slices still receive explicit diagnostics. The memory regression passes against a separate register reference, and both values of the absent lanes are reachable in replayable cover witnesses. A two-level hierarchy proof revalidates and the standalone DRAT checker accepts initiation, consecution, and safety. All 191 product manifest lowering outcomes match the reference, all 26 four-state CLI checks pass, and the Secure Ibex model with FPV_ON=1 retains the R140 hash.

A later R141 rerun completed the entire packed struct regression on Windows. Separate runs proved and revalidated field-write, unpacked-slice, and field-compound in both applicable profiles. A generated child fixture also proves static and runtime indexed reads of a nested struct field. The event certificates and the deliberately wrong field witness revalidate. In the bounded four-state checks the same field values match with case equality, and an unknown lane returns an unknown field value.

R142 accepts an indexed RAM element read whose result is wider than the element, subject to the existing packed profile width limit. On R141 a six-bit indexed read of a four-bit RAM word was rejected before lowering. R142 proves that the four overlapping bits match an independently updated register model through exact-width child inputs for both a constant and a signed runtime base. The standalone DRAT checker accepts initiation, consecution, and safety. A cover witness exercises partly overlapping data and unconstrained padding, and revalidates from source. The RAM regression covers ascending and descending declarations. A mismatched child port still fails exact-width validation, and widths of zero and 8193 remain rejected. The submitted Q17 counterexample also revalidates. The full packed struct regression, all 191 product model comparisons, 26 four-state CLI checks, and both historical PDR certificates pass. The Secure Ibex FPV_ON=1 model retains the R141 hash. [IEEE 1800-2017, section 11.5.1](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=281)

R143 fixes the corresponding constant-base packed struct read in the Q3A-P0-R0.10 product profile. R142 rejected a four-lane read of a declared two-lane field even though it accepted the runtime-base form. The result now preserves each overlapping lane at its full width and leaves missing lanes unconstrained. The proof checks a descending multidimensional field and an ascending vector field through exact-width child inputs, using both constant and runtime bases. The standalone DRAT checker accepts initiation, consecution, and safety. Both the missing-lane cover and a deliberate lane-order counterexample replay from source. A 4,097-lane read with two bits per lane still exceeds the 8,192-bit bound and is rejected. The review, packed struct, and event-memory regressions pass, along with 191 product model comparisons, 26 four-state CLI cases, and both historical PDR certificates. An initial packed struct run reached the certificate time limit at dynamic-range-keys. The unchanged suite passed on rerun. The Secure Ibex FPV_ON=1 model matches R142.

R144 accepts indexed writes to nested packed struct fields and to packed ranges of struct elements when the requested range is wider than the declared dimension. The source is evaluated at the full requested width, then only overlapping bits or elements are written. The tests check a constant descending field write, a signed runtime ascending field write, and a clocked assignment pattern that includes an enum field. They check partial overlap, no overlap, and hold on a four-state X or Z index. Product and event-mask proofs verify, and all twelve standalone DRAT obligations pass. The bounded four-state checks revalidate. A wrong enum-lane expectation yields a replayed counterexample. An ascending field anchored at the minimum signed 64-bit index also proves and revalidates even when the nominal slice labels would underflow. Clipping still validates the nominal enum type of a discarded assignment-pattern lane. An unpacked slice still requires a count that fits its declared dimension, and the packed profile width limit still applies. The full packed struct suite passes, along with 191 reference model comparisons, all 26 four-state CLI cases, and both historical PDR certificates. Secure Ibex with FPV_ON=1 retains the R143 model hash. [IEEE 1800-2017, section 11.5.1](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=281)

R145 fixes the Q2 follow-up where a concatenated destination contains a fixed packed struct field slice that overlaps the declaration only partially or lies entirely outside it. Each member consumes its full requested width when the source is partitioned. Only overlapping destination bits are written. The fixture proves the continuous, blocking, and nonblocking forms with explicit source-bit expectations and checks that other concatenation members retain their source positions. The R0.10 and event-mask proofs revalidate and all six standalone DRAT obligations pass. The bounded four-state proof revalidates. A wrong source-bit expectation produces a replayed counterexample, and overlap between two writable member slices is rejected. The full packed struct suite and existing procedural concatenation regression pass. All 191 product model comparisons, 26 four-state CLI checks, and both historical PDR certificates pass. The Secure Ibex FPV_ON=1 model matches R144.

R146 fixes continuous concatenation source sizing and function lookup. R145 raised ENGINE_ERROR for a five-bit source feeding an eight-bit concatenated destination and rejected a declared function used as the source. The new lowering applies assignment extension before partitioning the source and uses the same lexical and profile context as an ordinary continuous assignment. Proofs compare sign extension through a clipped packed field, unsigned zero extension, truncation of a wider input, and an automatic function's signed return. A separate generated example verifies that a function resolves in the nearest block and captures its local parameter. Product R0.10, event-mask, and bounded four-state evidence revalidates. Nine standalone DRAT obligations pass. The legacy R0.9.1 unsigned case proves and revalidates. A property assuming zero extension of a signed negative source produces a counterexample that replays. The review and packed struct regressions pass, along with all 191 model comparisons, 26 four-state CLI cases, and both historical PDR certificates. Secure Ibex with FPV_ON=1 retains the R145 model hash.

R147 supports a constant clipped packed struct field as a child output actual, both directly and inside a concatenation. The full selection width still matches the formal width. Only the overlapping bits drive the parent, and a fully absent selection consumes its width without driving any parent bits. The fixture combines a combinational output, a registered output in a nested child, and preserved neighboring fields. The full child signal remains visible by hierarchical name, including for a fully discarded output. R0.10 and event-mask proofs revalidate, all nine standalone DRAT obligations pass, and the bounded four-state proof revalidates. A wrong alignment produces a replayed counterexample. Width mismatches and overlapping drivers remain errors. The full packed struct suite and the existing child-output concatenation regression pass, along with 191 product model comparisons, 26 four-state CLI checks, and both historical PDR certificates. Secure Ibex with FPV_ON=1 retains the R146 model hash. The original Q17 counterexample revalidates.

R148 fixes strict display import of a VCD written by the event-witness exporter. R147 rejected its own event export signature in round-trip mode. The original Q15 counterexample now exports and imports with all sampled checker values. Strict display import still rejects missing sampling events and sets formal_evidence to false. The verifier for native bounded and liveness witness artifacts keeps its original accepted signatures.

R149 rechecks the six documentation and code findings. The version 2 manifest section now documents both startup reset directives and the distinct development-only initial_reset at their canonical syntax. A frame-zero asynchronous-reset cover replays, an explicit two-clock startup proof returns PROVEN and revalidates, and the manifest rejects mixing initial_reset with reset_step. A newly produced bounded-pass bundle matches the documented layout. Its bounded query re-executes on reopen and the bundle contains no DRAT certificate. The R0.10 signed right-shift and nested bound-checker regressions also pass. A separate instance-target bind proof revalidates for g[1].u_leaf and the sibling g[0].u_leaf exposes no checker property.

R150 reports clocking, global clocking, and default clocking declarations under generate as unsupported with a diagnostic at the construct. R149 misclassified the plain and generated declarations as instance syntax errors. A combined R0.10 fixture using typedef, enum, packed struct, procedural for, unique case, and unary reduction proves and its PDR certificate revalidates. All 120 SVA profile rejection decisions match their expected classification across the three product engines. All 191 product model comparisons, 26 four-state CLI cases, and historical proof checks pass.

## SystemVerilog compatibility and real-design qualification

*Original record `systemverilog-compatibility-review.md`. Original title: SystemVerilog compatibility review.*

### Supported constructs and remaining gaps

The R17 Preview release and the current development source have separate compatibility scopes. Check the [development frontend profile](../prototype/source/frontend/README.md) for the source build. The table below describes that build.

| Construct | Supported cases | Remaining gaps |
| --- | --- | --- |
| `typedef` | Packed aliases, nested packed structures with enum fields, multidimensional packed signals and constants, fixed one-dimensional unpacked ports and arrays in module and generate scopes, and source-ordered package imports. The event-mask synthesis profile also handles typed packed function inputs and aggregate returns, task arguments and procedural locals, variable indexing into supported arrays, and runtime packed struct patterns in whole-value assignments and conditional arms. | Broaden assignment-pattern destinations and initialization contexts. |
| Streaming concatenation | Fixed packed assignment sources and function returns in the event-mask synthesis profile. Both directions, explicit integral group sizes, nested streams, and low-side zero padding of wider fixed destinations are supported. | Streaming targets, type-based group sizes, and `with` clauses. |
| `enum` | Named enum types, explicit or inferred encodings, signed base types, aliases, package qualification, typed parameters and overrides, and same-type assignments and hierarchical bindings for whole enum signals and fields. The event-mask synthesis profile supports static casts such as `opcode_e'(instr[6:0])`. | Dynamic `$cast`, enum methods, and broader cast target types need separate semantics and qualification. |
| `task` | Zero-time automatic module tasks with packed input, output and inout arguments, definite assignment and copy-out checks, and early return. The event-mask synthesis profile supports typed aggregate and enum arguments, direct packed module reads, blocking writes from combinational callers, implicit scalar input types, and constant input argument defaults. A clocked caller can use a packed local temporary for subsequent nonblocking assignments. | Direct clocked writes, named arguments, reference arguments, runtime copy-out indices, and direct module accesses in generate-scoped calls remain open. Timing controls remain outside the synthesis profile. |
| Procedural loops | Finite `for` loops with static control and fixed-array `foreach` in the event-mask synthesis profile. Both support conditional `break` and `continue` while preserving blocking and nonblocking assignment order. A reused `for` counter retains its exit value. Both forms share the 4,096-iteration and lower expression-size limits. | Dynamically sized arrays and data-dependent loop bounds remain outside the profile. Large symbolic early exits can reach the expression-size limit. |

The [command-line regressions](../prototype/tests/test_linux_cli.py) include supported examples and rejection cases. Parsing, lowering, proof, and independent replay should be tracked as separate compatibility stages. A parser success provides no evidence that the verification model represents the construct.

### Windows release and development comparison

Five isolated RTL probes were run against the installed Windows R17 Preview package (build `e1d982882e595020`) and a Windows development build (`61f192355adc0da9d`). Each probe used a symbolic four-bit input and a separate expected-value expression. The clocked loop used nonblocking bit assignments and checked the previous sampled input on the next clock event.

| Probe | R17 Preview product profile | Development product profile | Development event-mask synthesis profile |
| --- | --- | --- | --- |
| Packed `typedef` alias | Rejected at the declaration | Proven | Proven |
| Explicit `enum` encodings and same-type selection | Rejected at the declaration | Proven | Proven |
| Zero-time `task automatic` with input and output copy | Rejected as an unsupported module item | Proven | Proven |
| Static `for` in `always_comb` with blocking bit writes | Rejected as a procedural assignment syntax error | Proven | Proven |
| Static `for` in `always_ff` with nonblocking bit writes | Rejected as a procedural assignment syntax error | Proven | Proven |

Both development commands revalidated all ten proofs from source. The standalone checker accepted all 15 event-mask initiation, consecution, and safety obligations. The product runs used `Q3A-P0-R0.9.1` with `prove --engine pdr` and `verify-pdr`. The event-mask runs used `Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT` with `dev-prove-events` and `dev-verify-event-proof`. The R17 Preview Windows binary rejected that event-mask synthesis profile at manifest load. This comparison was run on Windows.

Three further probes identified restrictions in that development build. It rejected a task taking a `struct packed` argument during parsing, as well as a task with a `ref` argument. It rejected a procedural loop whose upper bound is an RTL input when the lowerer tried to resolve the loop control as a constant. In a combinational probe with an assertion tied to a clock and no RTL process on that clock, the event-mask profile also rejects the property clock because it has no declared RTL event domain. The accepted probes used a sampled register to establish that domain.

The subsequent Windows build cleared the packed-task restriction under the event-mask synthesis profile. A regression proves that nested task calls preserve enum identity, a signed packed result extends correctly, a multidimensional packed result preserves element order, and a clocked process captures the copied packet one sample later. An input and an inout may use the same caller variable because all copy-in occurs before task execution. Both properties revalidated from source and passed all six standalone obligations. A witness for the early-return path replayed. The rejection cases cover an incompatible enum on input and output, a selected bit of an enum output, an incomplete early return, and a read of output bits before assignment.

#### Installed-package qualification

The [installed-package test](../prototype/tests/qualify_rtl_package.py) runs all five baseline positive probes and three rejection probes under both profiles. It also checks packed task arguments, fixed-array `foreach`, procedural loop jumps, and dynamic packed reads in the event-mask synthesis profile. It saves the generated sources, source and manifest hashes, installed build identity, command logs, and certificates. Each successful proof must revalidate against the source and pass all three obligations in the installed standalone checker. The rejection probes require source-located diagnostics for an implicit enum assignment, an incompletely assigned task output, and a nonterminating procedural loop.

On Windows x64, the installed development build `ed263c84723fe195` passed all 22 runs and 48 standalone obligations, including a packed-read probe under `compact-v5`. The package also passed the Windows runtime audit and package manifest mutation tests. The installed executable revalidated all four archived Phase 0 bundles with source checks enabled. Its archive SHA-256 is `d4a46b4fb17718a2c6f16d4bf5d8fd31047df98ebd87ef53cc1dca9ffa15e6c1`. The installer selects `q3aformal-windows-x64.zip` when present in the chosen assets directory and accepts the R17 Windows filename when it is the available package.

The [Windows](../../.github/workflows/windows-rtl-package.yml), [Ubuntu](../../.github/workflows/linux-x86-64.yml), and [macOS](../../.github/workflows/macos-cli.yml) qualification workflows run this test against the installed source-build artifacts. The Windows and macOS workflows publish dedicated RTL compatibility evidence. The Ubuntu workflow includes it in the Linux qualification evidence. The existing R17 public-asset audits cover the released builds under their original profile.

To qualify a development installation directly, run the following command from the repository root with Python 3.10 or newer. Choose a new evidence directory for each run.

```sh
python q3aformal/prototype/tests/qualify_rtl_package.py PATH_TO_INSTALLATION rtl-compatibility-evidence
```

### Recommended fix sequence for these findings

1. Qualify and package the existing implementation before expanding the grammar. Add the five smoke probes and representative negative probes to the release-asset test on Windows, Linux, and macOS. Test the installed binary and profile together, record each build and input digest, and check that previously issued proof bundles still revalidate. Preserve versioned manifests and document which commands and profiles each artifact exposes.
2. Collect the first reproducible rejection from each blocked design, using its original source revision, ordered file list, macros, top module, parameters, profile, and property. Record whether it fails in source parsing, type or hierarchy resolution, transition lowering, or proof search. Improve the fallback diagnostics for recognized declarations and loops so that a rejection names the construct and the selected profile.
3. Qualify packed task arguments on pinned RTL that uses the feature. Direct nonblocking writes from tasks require a separate change that preserves the calling process's pending writes and source ordering. Collect a representative task with two writes to the same state bits, a competing caller write, and a read that must still see the pre-edge value.
4. Qualify larger and non-power-of-two packed dimensions on copied real RTL. The opt-in `compact-v5` encoding closes the 128-source priority harness. Add cases where selectors can point outside the declared range and verify the profile's prescribed unconstrained read rules. A data-dependent loop should require a justified finite iteration bound and exact guarded execution for each iteration, or produce a source-located rejection. Silently stopping at a fixed number of iterations can change the model and allow an invalid proof.
5. Extend `typedef` and `enum` by context. First qualify package-qualified types, nested packed records, and nominal enum identity across module ports and subprograms. Extend aggregate function results, assignment-pattern destinations, or dynamic enum conversion only where the pinned reproductions require those semantics. Use [IEEE 1800-2023](https://standards.ieee.org/ieee/1800/7743/) for the language rules and keep reference equations, checked proof obligations, and replayed traces as separate evidence.

### Real-design qualification

#### Break and continue

The Windows regression proved blocking-write order, the final value of a reused counter, nested loops, whole-statement exit from multidimensional `foreach`, interaction with an automatic function return, and retention of assignments already scheduled by a clocked `case` arm. Two properties revalidated from source with six successful standalone obligations. A trace that exercised both jump types replayed. The frontend rejects either jump without an enclosing loop.

The original OpenTitan Platform-Level Interrupt Controller priority loop from `rv_plic_assert_fpv.sv:61–71` was embedded in a four-source, two-target harness. The highest-priority and lowest-ID tie-break result proved against an explicit four-way reference, revalidated from source, and passed three standalone obligations. A same-priority witness for the lower source ID replayed. The harness qualifies the extracted loop in that parameter configuration.

The first symbolic first-hit sweep proved the 4- and 8-bit variants. The 16-, 32-, 64-, and 128-bit variants exhausted the transition expression budget. After the lowerer began sharing unchanged branch values and flattening the accumulated two-state exit predicate, the same six projects all proved. Source revalidation and all 18 standalone obligations passed. The 128-bit case took 142 ms in the Windows qualification run. A separate regression proves both a first-hit flag and its inverse across 128 independent inputs and replays a trace in which only the last bit of the ascending scan is set.

The earlier eight-source, two-target OpenTitan priority harness exhausted the SAT propagation budget with its default encoder and proved with `option event_cnf compact-v4`. The earlier 16-, 32-, 64-, and 128-source variants exhausted the transition expression budget. The current lowerer uses shifts and fixed slices for fully covered zero-based packed selectors in early-exit loops, and reuses the cumulative cost of repeated guard terms. It still caps each expanded expression's physical node count and depth. A separate regression proves both index directions, three-bit elements and nested selections with a statically unrolled case reference. Its cover witness replayed.

With `compact-v4`, the earlier Windows sweep proved the 8-, 16-, 32-, and 64-source priority properties. All four proofs revalidated from source and passed all 12 standalone obligations. The 64-source case took 4.72 seconds. The 128-source case reached PDR and exhausted the SAT decision budget in 5.29 seconds. Four additional queries fixed `src_sel[6:5]` to each possible value and hit the same limit.

The latest Windows sweep used the same RTL and properties with `option event_cnf compact-v5`. It proved all five configurations from 8 to 128 sources. All five revalidated from source and passed the 15 standalone obligations. The 128-source case took 2.45 seconds. A separate cover run with the installed package replayed the equal-priority tie at domain sample 3. At 64 sources, the safety query fell from 6,276 variables and 19,706 clauses under `compact-v4` to 2,990 variables and 8,297 clauses under `compact-v5`. The same build revalidated the archived 64-source `compact-v4` certificate.

#### Fixed-array foreach

The Windows regression proved multidimensional traversal order, skipped dimensions, signed negative bounds, qualified array constants, descending memory ranges, and nonblocking overwrite priority. Three properties revalidated from source, all nine standalone obligations passed, and a memory-update cover trace replayed. Duplicate indices, extra index positions, scalar operands, and assignments to an index were rejected.

Two extracted loop bodies from a pinned CVA6 source snapshot also passed. The loop at `tc_sram.sv:167–169` initialized a four-word synchronous RAM with distinct values in an asynchronous-reset harness. The loop at `cva6_tlb.sv:522–524` counted set bits in a six-bit vector using an automatic function in the harness. Both results were proven against separate expected values, revalidated from source, and passed all six standalone obligations. A post-reset write and a five-hit count also produced replayable traces. These results cover the extracted loops in the stated configurations.

The Windows task regression checks nested calls, partially written module signals, early returns, aliased output copy-out, direct reads in clocked callers, and rejection of a second driver. It proves the combinational and sampled results against separate reference equations and replays a cover and a deliberate assertion failure. A hierarchical test uses the four assignment statements from `sd_reader.sv`'s `set_cmd` task and proves the packed result with a full argument list, omitted trailing defaults, and an explicitly empty positional argument. The unchanged `sd_reader.sv` and `sdcmd_ctrl.sv` initially stopped at line 136 of the command controller on its first nonblocking assignment with a concatenated destination. The current Windows build models those assignments. The controller's reset and command-start properties and the complete reader's reset property proved, revalidated from source, and passed all nine standalone obligations. The controller's command-start trace and the full reader's reset-release trace replayed. Card initialization and the full read protocol remain to be qualified. A separate QSPI core contains tasks with nonblocking assignments to module state.

The procedural concatenation regression checks a simultaneous blocking swap, signed extension, disjoint writes to the same register, grouped nonblocking reset, and priority of a later single-register assignment. Both reference properties proved with six standalone checks and the swap trace replayed. Overlapping destinations and procedural writes to nets were rejected.

The [SD protocol fixture](../prototype/benchmark/fixtures/sd-reader-protocol.sv) checks the unchanged reader and command controller at their default configuration. With all external inputs unconstrained, the Windows build proved that the read-ready state holds without a read request and that read completion occurs only in the stop-wait state. Source revalidation and all six standalone obligations passed.

The same fixture checked the complete initialization and read phase transition tables with two transitions (three global frames), using initialized sampled history. Both returned `BOUNDED_COMPLETE`. The deliberately false initialization assertion that disallows all state changes produced a counterexample that replayed at clock sample 2. Its trace may start in an arbitrary RTL state. These results establish bounded transition checks. They provide no evidence that every protocol state can be reached from reset.

The initial unbounded runs with aggregated transition tables reached the 10,000-query limit for initialization and the effective memory budget for the read phase, with a 2,048 MiB requested ceiling. Split unbounded checks used an 18-second limit and a 2,048 MiB requested ceiling per state. The stop-wait state proved and its three standalone obligations passed. Fourteen cases timed out and one reached the memory budget. A separate cover experiment used the simulation configuration with a faster divider and extended the monitor horizon to 640 in a temporary build. The 550-transition search for the first driven command from reset reached the effective memory limit during bounded encoding with a 3,072 MiB requested ceiling. Full command sequencing from reset and data transfer remain open.

The development bounded event command now reports the stage on resource and timeout stops. A Windows pressure run on the original SD model with 100 transitions and a 64 MiB memory budget reported `bounded_encode` and `memory_budget`.

The long-window encoder now reuses literal values for combinational signals and deterministic successor state and releases per-frame gate caches. With the same SD fixture and a 25-second limit over 128 transitions, the original build exhausted memory during search at 128, 256 and 512 MiB. The compacted build reached the time limit during search at 256 and 512 MiB and still exhausted memory at 128 MiB. In the temporary 550-transition first-command cover with a 3,072 MiB requested ceiling, compaction completed encoding and then exhausted memory during search. The first-command trace remains unresolved. The Windows CLI regression passed cover, counterexample replay and bounded assertions on either side of the compaction threshold. The new build also revalidated the previously saved Ibex EQ proof.

The SAT solver now uses compact watched-literal lists on bounded event windows of 128 transitions or more. Across three Windows repetitions of a 750,000-variable, 1,499,999-clause equality chain, median peak process working set fell from 138.6 MiB to 75.9 MiB, a reduction of approximately 45 percent. Both solvers returned a satisfying model. Each watch mode also passed the 1,800-formula exhaustive differential oracle and 1,233 independent certificate checks. On the real SD 128-transition window, the new watch mode reached the 25-second search timeout at 128 MiB, where the preceding build exhausted its memory budget. Neither run produced the requested counterexample at that limit. In isolated retries of the 550-transition cover, both versions reached their effective memory limits during encoding with a 3,072 MiB requested ceiling. The synthetic working-set reduction does not establish that the complete SD cover fits in that budget.

Paged CNF storage removed arena-wide reallocations. On the same equality-chain benchmark, the largest encoding reservation fell from 16 MiB to 256 KiB. With two-byte watch positions and overflow storage, median peak working set fell from 75.9 MiB to 67.8 MiB across three runs. The differential oracle, wide-clause watch movement and temporary page rollback all passed. On the 550-transition SD cover, the paged build reached SAT search. Its reported private-memory limit was 1,042,948,096 bytes despite the 3,072 MiB requested ceiling. Narrow watch positions let the next build reach the 70-second timeout during search on the same input and requested limits. That search produced no first-drive witness.

The integrated `compact-v4` monitor uses ten state bits for the 550-sample cover range. A SAT comparison checked four shorter ranges, including zero and nonzero lower bounds, under arbitrary sample enable patterns. Hit and pending states agreed with the delay-line implementation. A separate 550-sample test checked trigger renewal, skipped steps and expiry. On the unchanged SD RTL with simulation enabled and a divide setting of one, a deterministic replay candidate released reset after the first sample, enabled one edge per step and kept the card inputs idle. The source verifier accepted the first command-pin drive at clock sample 518 with no open assumption. The Value Change Dump (VCD) waveform was checked against the validated frames. An independent 550-transition SAT run on the same configuration reached the 70-second search timeout without producing a witness.

The Ibex Physical Memory Protection (PMP) probe uses the unchanged `pmp_cfg_mode_e` and `pmp_cfg_t` declarations extracted from `ibex_pkg.sv`. An earlier build rejected the enum field. The development build proved the packed bit layout, revalidated the proof from source, and passed the three standalone proof checks.

A second probe loaded the complete, byte-identical `ibex_pkg.sv` and proved two properties. The first checked the interrupt cause layout, the first and last entries of the linear-feedback shift register (LFSR) permutation, and two cache constants. The second checked the PMP reset address and configuration for every region index. Both proofs were revalidated from source, and the standalone checker accepted all six obligations.

The package used in that probe has Secure Hash Algorithm 256-bit (SHA-256) digest `8c846decba461d7435a0eb1798eb1ea7203dadb381bc3f9b5bb038ea19118fe0`.

The development build accepted the original `ibex_pmp.sv` and its original include under the `SYNTHESIS` definition. Four selected Physical Memory Protection (PMP) properties passed source revalidation and 12 standalone proof checks. The two-region, one-channel configuration exercised unmatched accesses in user and machine modes. The default four-region, two-channel configuration exercised denial on both user channels and priority for the lowest-index matching region. A replayed cover witness reached two matching regions with different read permissions.

An extension-options probe used the original Ibex enum declarations for `RV32M` and `RV32B`. The default settings and the symbolic project overrides were forwarded through a child instance and proved against their expected encodings. Both proofs revalidated from source and passed all six standalone checks.

The original Arithmetic Logic Unit (ALU) now reaches proof with the default `RV32BNone` parameter. This required recognizing that the process at `ibex_alu.sv:282` assigns `shift_amt[4:0]` on both paths while line 279 drives bit 5. The same run exercises the whole-array copy at line 1292 and reaches the SAT encoder with runtime shift counts.

The original `ibex_branch_predict.sv` and its package and includes passed with both static casts to `opcode_e`. Two properties checked the taken decision across symbolic instructions and jump-and-link (JAL) target generation with the program counter fixed at zero. Both proofs revalidated from source and passed all six standalone proof checks. A cover with a negative JAL displacement reached `0x7ff00000` from `0x80000000` and replayed successfully. The Windows development build also passed the portable command-line suite, including tests for signed extension, truncation, package constants, enum port bindings, and an unnamed enum encoding.

The assignment statements copied verbatim from `ibex_controller.sv:649–651` and `ibex_controller.sv:663` proved the interrupt cause against independent field equations with symbolic inputs. The harness used the original `ibex_pkg.sv`. Source revalidation and the three standalone proof checks passed, and a fast interrupt witness with cause 22 replayed. The Windows portable command-line regression also checks named and positional entries, nested and conditional patterns, signed field conversion, enum fields, and invalid field mappings.

The size-cast regression checks a literal width, a package-qualified width, a parenthesized width expression, signed widening and truncation, a carry across the operand's original width, and exact-width hierarchical input binding. The proof revalidated from source and the carry witness replayed.

The harness for the machine Instruction Set Architecture (ISA) identification register uses the original `MISA_VALUE` expression from `ibex_cs_registers.sv:154–168`, its extension conditions, and the unchanged `ibex_pkg.sv`. The RV32I and RV32E configurations were each checked with both extensions disabled and with multiplication and bit manipulation enabled. The four expected values were respectively `0x40100104`, `0x40100014`, `0x40901104`, and `0x40901014`. All four proofs revalidated from source, and the standalone checker accepted the 12 obligations.

The original `inside` expressions from `ibex_cs_registers.sv:557–563` and `ibex_cs_registers.sv:838` were checked with the unchanged package. One property compared the Physical Memory Protection (PMP) register decode with two independently specified address ranges for all 4,096 addresses and both values of the enable input. The other property checked the write qualification for all four operation codes. Source revalidation and all six standalone proof checks passed. Coverage reached the last PMP address, `0x3bf`, and the corresponding trace replayed. The four-state regression also checked right-hand wildcard matching and replayed cases with an unknown result and with a definite match overriding an unknown comparison.

The original disabled PMP assignments in `ibex_cs_registers.sv:1252–1266`, including `pmp_cfg_t'(1'b0)`, were verified with the unchanged package. Both the four-region and 16-region configurations proved zero readback and output values and the correct `PMP_MODE_OFF` enum field. Four proofs revalidated from source, all 12 standalone obligations passed, and the trace for the last region replayed in both configurations.

The four original `'b0` assignments in `ibex_cs_registers.sv:1565–1570` were reused in a harness at their declared widths. The disabled hardware-trigger configuration was proven to return zero on the three 32-bit readbacks and the one-bit trigger output. Source revalidation and all three standalone checks passed, and a cover trace replayed. The portable regression checks all four radices, a 65-bit value, signed and unsigned widening, and exact-width port binding.

The unchanged `ibex_counter.sv`, instantiated at width four without the Xilinx macro, passed the upper-bit and disabled-update property. An independent harness reused its exact `UseDsp` initializer and generate condition and proved that widths 48 and 49 select opposite branches. Both proofs revalidated from source and all six standalone obligations passed. A trace of the original counter going from reset to its first increment replayed. The width-boundary harness covers generate selection. An earlier probe with `FPGA_XILINX` enabled rejected the `(* use_dsp = UseDsp *)` attribute at line 59. The current Windows build accepts that annotation in the unchanged `ibex_counter.sv`. With width four and `FPGA_XILINX=1`, it proved the synchronous reset property, revalidated the source proof, and passed all three standalone checks. A trace from reset through the first increment replayed at clock sample 5.

The multiplier control harness reused the original `mult_fsm_e` declaration and sequential state update from `ibex_multdiv_fast.sv:142–145` and `:245–253`. The next-state selection and reset properties revalidated from source, all six standalone obligations passed, and a trace from reset into `MULH` replayed. The portable regression checks genvar-dependent widths and encodings, a nested alias under a shadowing parameter, a packed struct with an enum field, distinct sibling declarations, and the exclusion of inactive branches.

The original signed 17-by-17-bit product assignment from `ibex_multdiv_fast.sv:158` was checked for its two lowest bits with both operands unconstrained, for its full-width result with the second operand fixed at positive one, and for the full-width corner product of −65,536 by 3. All three proofs revalidated from source and all nine standalone obligations passed. The negative corner witness replayed. The portable regression also verifies signed and mixed-sign arithmetic, truncation, and a 70-bit result with bit 64 set in a constant factor.

The original performance-monitor event selector in `ibex_cs_registers.sv:1311–1327` now lowers under the existing expression and iteration limits. Its two loops were copied unchanged into a harness. The checks compared all 32 selector inputs with an independent one-hot reference for 0, 10, and 29 configured counters. All three proofs revalidated from source, all nine standalone checks passed, and the last-index witnesses replayed.

The default `ibex_core` configuration elaborated from the unchanged RTL sources listed in `ibex_core.core`, the unchanged package, and the selected include files with `SYNTHESIS=1`. A separate exact-port wrapper contained the properties. The Windows development build proved word alignment for instruction and data requests and accepted all six standalone proof obligations after source revalidation. Two traces reached and replayed from reset, one for an instruction request and one for a data write with all four byte enables high. The latter reached its cover at clock sample 5.

The PMP-enabled core initially rejected the `i[11:0]` part-select in its configuration-register address decode at `ibex_cs_registers.sv:1146`. The elaborator and transition-model lowerer now retain the implicit signed 32-bit packed bounds for generate indices. The regression includes negative indices, the sign bit, a constant initializer and an exact-width child port binding. On the unchanged core RTL, instruction-address alignment proved with PMP alone and with PMP plus branch prediction. Data-address alignment proved with PMP, ten hardware performance counters and the slow multiply/divide implementation. Each proof revalidated from source and the independent checker accepted all nine obligations. The PMP-only instruction-request trace replayed from reset. Architectural properties and cross-platform qualification remain open.

The instruction-cache build exercises zero-count replication within a nonempty concatenation at `ibex_icache.sv:919`, a packed slice of integer constant `FB_THRESHOLD` at line 240, and labeled module endings in the original error-correcting code (ECC) primitives. With PMP and the instruction cache enabled, the Windows development build proved instruction-address alignment with ECC disabled and enabled. Both proofs revalidated and the standalone checker accepted all six obligations. The ECC-enabled trace from reset to an instruction request replayed at clock sample 3.

The original single-error correction, double-error detection (SECDED) primitives were checked with arbitrary 32-bit and 22-bit payloads. The `compact-v2` encoding proved that flipping any one of the 39 or 28 codeword bits preserves the decoded payload and reports a single error. It also proved detection for every distinct pair of flipped bits in both codes. The four proofs revalidated from source, all 12 standalone obligations passed, and check-bit and double-bit traces replayed for both codes. The earlier 39-bit round-trip check for a symbolic flip of bit zero reached a resource limit with `compact-v1` and proved with `compact-v2`. Regenerating the cache-alignment proof with `compact-v1` produced all three Conjunctive Normal Form (CNF) obligations byte for byte.

The original `shift_amt` statements at lines 279–290 proved against a separate reference with all inputs unconstrained. Source revalidation and all three standalone proof checks passed, and a cover replayed both driver slices becoming nonzero. The split-driver regression also checks child modules, explicit sensitivity lists, overlapping drivers, missing bits, and incomplete assignment paths. Whole-array copy tests check opposite index directions, compatible constants and nominal enum types. The independent Boolean satisfiability oracle and CLI replay tests cover both logical shift directions, including over-width counts. The Phase 0 product regression still rejects runtime and negative logical shift counts.

With the original ALU source and opcode `ALU_SRA` fixed at the port, the full-width arithmetic right shift matched an independent staged reference for all 32-bit input operands. The source proof revalidated, all three standalone checks passed, and a cover with a negative operand replayed. For fixed opcode `ALU_ADD`, the result multiplexer and low 16 bits passed under `compact-v1`, and an overflow cover replayed. The combined 32-bit equality initially reached a resource limit. With `compact-v2`, both the ALU result and its adder output proved equal to the independent sum for all 32-bit operands. The source proof revalidated and all three standalone checks passed. Qualification of additional bit-manipulation configurations remains open.

The Windows base-operation harness keeps the opcode and both 32-bit operands symbolic, uses the default `RV32BNone` configuration, and disables the multiply/divide datapath. Twelve guarded properties proved for `XOR`, `OR`, `AND`, `SLL`, `SRL`, `SRA`, `GE`, `GEU`, `LT`, `LTU`, `SLT`, and `SLTU`. All 36 standalone obligations passed. The `ADD`, `SUB`, `EQ`, and `NE` properties reached a resource limit with a symbolic opcode, including separate attempts with an explicit opcode assumption. All four results proved with their opcode fixed at the input and both data operands symbolic. An oversized shift-count trace and an unsigned comparison of `0x80000000` with 1 both replayed.

A separate Windows experiment raised the per-query SAT propagation cap from 2 million to 40 million in a temporary build. With the same RTL, harness and compact-v2 encoding, a 50-second timeout and a 3,072 MiB requested memory ceiling per case, ADD and SUB still returned RESOURCE_LIMIT, while EQ and NE timed out. The experiment left the default cap unchanged. Further tuning requires identifying which budget and proof stage stop each case.

The Windows diagnostic build reproduced all four stops with the default cap. Each reported stage pdr_search and reason sat_propagations before certificate generation. The rerun used a 50-second timeout and a 3,072 MiB memory budget per case. The result identifies the first limit encountered under these settings.

With deterministic SAT restarts and phase saving enabled for PDR under `compact-v2`, the Windows development build proved ADD and SUB with the opcode and both operands still symbolic. The same harness qualified 14 of 16 symbolic cases, both fixed-opcode fallbacks, and both cover traces. Source revalidation and all 48 standalone obligations passed. EQ and NE still reach sat_propagations during pdr_search. This change preserves the CNF encoding and the existing resource caps.

A separate Windows prototype derived the opcode equality from the negation of the lowered scalar assertion and used it only in PDR queries that require an assertion failure. The source and symbolic input declaration stayed the same. EQ and NE proved, and all six independently checked obligations passed; their initiation and consecution queries retained the original digests, while the safety queries changed. The prototype is separate from the current development source. Any integration must assign the changed CNF a new encoding identity and qualify counterexamples on the unrestricted source model.

The integrated `compact-v3` encoding applies the proven necessary input equality only in PDR failure and safety queries. On Windows the pinned harness proved all 16 operations with symbolic opcode and operands without a fixed-opcode retry. Source revalidation and all 48 standalone obligations passed, and both cover traces replayed. These results apply to the recorded base ALU configuration. Qualification on Linux and macOS remains open. The runner defaults to `compact-v3` and accepts `--encoding compact-v2` for comparisons.

The [base-operation qualification runner](../prototype/benchmark/qualify_ibex_base_alu.py) pins the two RTL source hashes, regenerates the symbolic and fixed-opcode harnesses, and checks proofs and witnesses with the source tool and standalone checker. It writes a `summary.json` matrix and reports an incomplete run when any symbolic case remains unproven.

The Windows signing-conversion regression proves signed extension, unsigned addition with carry, mixed-sign arithmetic, signed comparisons, unsigned reinterpretation after a shift, and the width boundary before arithmetic inside the conversion. Its four-state cases revalidate a bounded proof and replay an X/Z witness. A separate proof checker accepts the four-state proof certificate.

The SAT regression exhaustively checks runtime arithmetic right shifts of signed and unsigned one-, three-, and four-bit words against an independent bit-position oracle. Its four-bit count covers counts at and above each operand width, including counts with the top bit set. On the Windows development build, a separate harness used the original Ibex 33-bit operand expressions for the carry-preserving addition and runtime arithmetic shift. Both results were proven against independent expressions and revalidated from source. The standalone proof checker accepted all six obligations. A replayed cover captured an unsigned carry and a sign-filled result after a 31-bit shift.

The original Ibex loop at lines 349–351 was copied verbatim into a harness and proven against an independent 32-bit reversal reference. Source revalidation and all three standalone proof checks passed, and a cover replay confirmed the mapping from `32'h00000005` to `32'ha0000000`. The event-mask synthesis regression also covers counter wraparound, compound-update context, zero iterations, retained final values, clocked writes, and rejection of repeated loop values. The four-state regression revalidates a bounded proof of clocked writes using case equality against a separate reference register.

The original ALU statements at lines 342–353 were also tested together. The default Conjunctive Normal Form (CNF) configuration reached a resource limit. A retry with `event_cnf compact-v1`, a 60-second time limit, and a 1,536 MiB memory limit proved the shift-and-reversal result against a staged reference, revalidated the source proof, accepted all three standalone proof checks, and replayed a cover.

The original Ibex bit-mask statements at lines 447–453 were proven against a separate prefix-reduction reference for all 32-bit inputs. The source proof revalidated, the standalone checker accepted its three obligations, and a cover replayed the mask for a set input bit at index 23. The compound-assignment regression also checks static and runtime packed selections, partial initialization of a local, clocked temporaries, signedness inside a nested expression, and four-state X/Z behavior.

The original Ibex population-count statements at lines 507–546 were proven against a separately wired tree of counts. The property checks the counts for all 32 input bits and for the first 24 bits. The source proof revalidated, all three standalone checks passed, and a cover with expected counts of 16 and 12 replayed. The procedural array-pattern regression also covers opposite index directions, element swaps, signed widening, enum type checking, and element writes after a default fill.

The constant exponentiation regression proves the bit mapping across five stages with 1, 2, 4, 8, and 16 generated segments. It also checks precedence, base and exponent widths, signed integer cases, and a wide exponent. A separate original-source harness proves the ALU adder operand selections at lines 84–102 and the off-configuration assignments at lines 1311–1312. Source revalidation and all three standalone checks passed. An overlap and carry witness replayed. A combined end-to-end adder equality query reached its resource limit. The runtime-label regression additionally checks clocked updates and replays a four-state exact match containing X and Z.

The indexed-select regression proves mapping against explicit ranges on ascending and descending vectors. It covers negative bases, multidimensional packed values, generate-local constants, procedural and continuous writes, and child port bindings. The existing four-state indexed-select regression also passed with its proof certificates and high-impedance witness.

The unpacked-port regression proves positional mapping across opposite index directions, connections from a constant array, and signal propagation through an internal unpacked array. It replays an injected assertion failure and verifies that packed vectors, individual elements in whole-array connections, and ranges on the unpacked dimension are rejected.

The Windows generate-local array regression proves input and output wiring across opposite index directions in nested generate scopes. It revalidates a cover with distinct lane values and rejects out-of-scope names, mismatched array shapes, and continuous or procedural assignments of untyped values to enum storage. The original Ibex PMP block also proved unmatched-access behavior for user and machine modes when its request, address, and privilege ports were driven by generate-local arrays.

The Windows development build revalidated five proofs and two cover traces on OpenCores Controller Area Network (CAN) RTL. The CAN cases exercise bidirectional pin resolution, Wishbone acknowledgment, and clock-output bypass. The Hardware Processing Engine (HWPE) control micro-loop cases exercise package types, nested packed structures, procedural loops, hierarchical connectivity, and two values of the `SHADOWED` parameter.

The HWPE example uses two version 2 manifest options in the event-mask synthesis profile:

```text
option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT
option undriven_packed unconstrained
option event_cnf compact-v1
```

The undriven policy explicitly models 362 partially driven bits of `flags_int` as unconstrained on each sample. Warnings identify those bits. The default policy rejects this configuration.

#### HWPE proof scalability

The original Property-Directed Reachability (PDR) model for `p_reset_ready` with `SHADOWED=1` exceeded its resource limits. Profiling showed two separate bottlenecks:

| Search implementation | Variables in first projected transition query | Clauses | State bits in search cubes | Outcome |
| --- | ---: | ---: | ---: | --- |
| Original encoder and signal-level projection | 1,555,213 | 4,913,475 | 1,856 | `RESOURCE_LIMIT` |
| Compact Boolean satisfiability (SAT) encoding | 32,124 | 82,316 | 1,856 | `RESOURCE_LIMIT` |
| Compact encoding and bit-level state projection | 32,124 | 82,316 | 87 | `PROVEN` |

Compact encoding folds Boolean constants and shares repeated gates within each frame. Bit-level projection follows fixed selections, concatenations, width adjustments and conditionals. Other operators conservatively mark all operand bits as required. The transition equations remain full-width.

The proof checker regenerates initiation, consecution, and safety obligations against the complete model and validates their Deletion Resolution Asymmetric Tautology (DRAT) certificates. This catches an invariant that fails after lifting it from the search projection. Counterexample candidates require concrete replay.

On the Windows source build, all four combinations of `p_reset_ready` and `p_reset_valid` with `SHADOWED=0` and `SHADOWED=1` were proven and revalidated from source. The standalone checker accepted the 12 obligations. The proof runs took 0.70 to 10.90 seconds each on that host, including 1.48 seconds for `p_reset_ready` with `SHADOWED=1`. Both `c_missing_low` and `c_missing_high` were reached and replayed with `SHADOWED=0`. These are property-specific results for the recorded two-state development profile.

During qualification of the later assignment-pattern build, `p_reset_valid` with `SHADOWED=0` returned `RESOURCE_LIMIT` while the full regression was running. An isolated retry proved it with the same model digest and proof obligations as the previous build.

### Implementation priorities

Use pinned, unchanged Ibex RTL as the sole real-design qualification target for new SystemVerilog and SystemVerilog Assertions support. Focus on language coverage across the parser, elaborator, and transition lowering. Use small, targeted regressions to check construct semantics and rejection paths. The results from other designs above are historical.

#### Ibex construct qualification

The first Windows `compact-v6` run proved valid packed reads for signed indices into five lanes, with ascending and descending ranges spanning `-1` through `3`. It also proved a nonzero-based vector read. All six standalone obligations passed, and witnesses replayed a valid negative index and both all-zero and all-one values for the same out-of-range index.

| Ibex configuration or module | Test and result |
| --- | --- |
| `ibex_alu`, `RV32BFull` | Used the original `ibex_alu.sv` and `ibex_pkg.sv` from the local Ibex source snapshot, verified byte for byte. A separate harness proved equality and the result of bit set, clear, invert, and extract with symbolic operands. All five proofs revalidated from source and passed 15 standalone obligations. A trace setting bit 31 of an all-zero operand replayed. |
| `ibex_cs_registers`, 29 performance counters | Reused the original event-table assignments and proved the indexed result against an independent one-hot reference for all 32 selectors. Source revalidation and three standalone obligations passed. The trace for selector 31 replayed. |
| `ibex_register_file_latch`, full original RTL | Used a separate binding to the unchanged generic clock gate. Qualified the default 32-word configuration and the 16-word `RV32E=1` configuration with `compact-v6`. The harness fixed dummy-instruction inputs low and used the default unchecked read/write configuration. In each run, proved that reading address zero on port A returns zero, revalidated from source, and passed all three standalone proof checks. Reset-to-write covers replayed a value change and readback of `0x40302010` at word 31 and word 15, respectively. This exercises the gated write flip-flops, transparent word latch and closed-latch retention. |
| `ibex_register_file_latch`, one-hot checks enabled | Qualified the default 32-word configuration with `WrenCheck=1` and `RdataMuxCheck=1`. Used original checker, encoder and multiplexer RTL and separate bindings to the generic buffer, AND and clock-gating cells. Proved that the read/write checkers leave `err_o` low at sampled events with intact RTL and that port A reads zero at address zero. Both proofs were revalidated and passed six standalone obligations in total. The reset-to-word-31 write/readback cover replayed at global step 6 using `compact-v6`. |
| Ibex `prim_onehot_check` | Proved the original 5-input, 3-bit address configuration against a case-based oracle for all 512 combinations of enable, address and one-hot vector. The source proof and all three standalone checks passed. A two-active-bit error trace replayed. SHA-256: `97aefa2e7ebd26e12ea9fc691908a62315e2135bdbb127f3c3d640eeb15096ca`. |
| Derived-clock and decoder regression | A nested latch-and gate clocks a flip-flop whose output feeds a transparent latch. The property using `$past` proves capture after the flip-flop update. Source proof revalidation, standalone checks and replay passed. The regression rejects raw combinational clock gating, gate data from edge-triggered state, and latch guards that change during the edge-triggered update. The Ibex decoder at lines 196–205 also qualifies the expression-sharing change that keeps its per-bit branch merges within the existing loop limit. |
| Ibex `ibex_register_file_latch`, extracted latch array | Used lines 250–256 of the original source verbatim with its 31 writable 32-bit words. Independent observer inputs supplied the per-word gate levels. Proven for all addresses: reads return the fixed zero word or follow incoming write data when the selected writable word is transparent. Source revalidation and all three standalone checks passed under `compact-v6`. A two-frame witness replayed with word 1 holding its previous value while word 31 followed new data. Source SHA-256: `2cdbd32bd6329c87936c494ec6517e6c52a5204d7d4122a4fea00f4ff990d9cf`. |
| Ibex `prim_generic_clock_gating` | Proved that its output is low throughout the low input phase. The independent observation clock samples the gate as data. Source revalidation and all three standalone checks passed under `compact-v6`. The two-frame witness replayed with test enable asserted in the low phase and deasserted while the output was held high in the next phase. Source SHA-256: `c6983ffe4235d9a8a024972ce267e764a8873de3887fea4eeb80d5110bf204c0`. |
| `ibex_core`, `SecureIbex=1` | The original core RTL, generic primitive sources, and cipher package elaborate with a separate `prim_buf` binding and an assertion harness. Configuration: `SYNTHESIS=1`, `PMPEnable=1`, `MHPMCounterNum=10`, `RV32M=RV32MSlow`, `RV32B=RV32BNone`, `DummyInstructions=0`, `RegFileECC=0`, external register-file ports, and `compact-v5`. Proved that every instruction request is word-aligned. The proof revalidated from source and all three standalone obligations passed. A reset-to-fetch cover replayed at global step 10, clock-domain sample 3. This evidence covers the two named harness properties. |
| `ibex_core`, `SecureIbex=1` and `DummyInstructions=1` | Elaborated the original 166 × 168-bit `LFSR_COEFFS` table as separate elements. The same Secure Ibex configuration forwarded `DummyInstructions=1` through the harness and used `compact-v5`. Instruction-request word alignment proved and revalidated from source. All three standalone obligations passed. The reset-to-fetch witness replayed at global step 10, clock-domain sample 3. Certificate model SHA-256: `220146078ee3a3c23eb7ef5a92a7795b90e7389528eda62163296689f07b7503`. |
| Ibex `ibex_dummy_instr`, full block | With the original dummy instruction generator and coefficient table, proved that insertion requires enable and emits an instruction with opcode `0x33` and destination register zero. Source revalidation, all three standalone checks, and post-reset insertion replay passed under `compact-v6`. A separate attempt to reach `dummy_instr_id_o` inside the full core timed out at a 25-step bound and 30-second search limit. |
| Ibex `prim_lfsr`, full source | Proved the 4-bit Galois XOR transition using the unchanged 166-entry coefficient table, 1-bit entropy, and the default reset seed and coefficient selection. The harness uses explicit bit equations for the feedback taps. Source revalidation and all three standalone proof checks passed. The reset-to-feedback witness replayed at state `0xC`. |
| Ibex `prim_cipher_pkg` | Parsed the byte-identical package and proved the forward PRINCE packed lookup and inverse lookup for all 16 indices. The forward table matched a separately encoded reference. Source revalidation, three standalone obligations, and the index-12 cover replay passed under `compact-v6`. The source SHA-256 is `9cd66bdbc64020e3fe1f14a5baee30a93609b7887a9d21df7991929087b0973f`. |
| Ibex `prim_lfsr`, extracted `revcol` | Copied the function at lines 401–403 verbatim into a module-scope harness configured for four four-bit lanes. Proved the reversal against explicit slices for all 65,536 possible inputs, revalidated from source, and passed all three standalone obligations. The `0x1234 → 0x4321` cover replayed. The source file SHA-256 is e51237c8cf3d3fb1d8696d9aa93ee3f7fb0f23f1c79ca28b976a401b5eb0ed50. A second harness placed the same unchanged function inside a generate block and used the compact-v6 encoding. It repeated the proof, all three standalone checks, and the replay. The separate streaming regression checks direction, uneven groups, nesting, padding, and rejected contexts. |
| Ibex `prim_lfsr`, extracted `lrotcol` and `revcol` | Used lines 392–403 verbatim in a separate `compact-v6` generate block with four four-bit lanes. Proved the half-column rotation and composition of a one-lane rotation with reversal for all 65,536 inputs. All three standalone proof obligations passed and the trace with input `0x1234` replayed with outputs `0x3412` and `0x1432`. The focused regression also checks signed, mixed-sign, wide and assertion-operand arithmetic, and rejects runtime operands and a zero divisor. |
| Generate-local function regression | Proved declaration-site helper and constant lookup under nested shadowing, packed typedefs with different widths per generate iteration, and a function called from a generated assignment in a child module. Three standalone checks and one cover replay passed. Negative cases cover recursion, visibility outside the block, duplicate declarations, unscoped declarations, and conflicting value names. |
| `ibex_core` with bit-manipulation variants, debug triggers, writeback, or a separate branch-target ALU | Each probe hit its 4.5-second limit in source-model construction. This short sweep gives no language-support verdict for those configurations. |
All 24 original RTL files in the Secure Ibex manifest matched the pinned snapshot byte for byte. The Secure Ibex run used the harness properties `p_fetch_word_aligned` and `c_fetch_request`. The revalidated source-set SHA-256 was `9fc7292bc2df85f145aeca252dc8383d557439264ee4fd9c665f26b6b8a91f26`. The alignment certificate model SHA-256 was `72d56122908b8e9664cc45511d761a7ac965399d6876ec779ad3d37af645c44b`. The cover used a 10-step limit and a level-derived event schedule.

The original five-input one-hot proofs used `SYNTHESIS=1` and harness properties. The native assertion runs used the original `prim_onehot_check.sv`, `prim_assert.sv`, and `prim_assert_standard_macros.svh`, verified byte for byte against the pinned snapshot. The manifest defines `FPV_ON=1`, uses the event-mask synthesis development profile with `compact-v6`, and leaves all original assertion macros enabled. The separate harness instantiates `OneHotWidth=8`, `AddrWidth=3`, and `EnableAlertTriggerSVA=0`, then runs `StrictCheck=1` and `StrictCheck=0` separately. `ASSERT_INIT_NET` expands to a `#1ps` immediate startup check. Its `!EnableAlertTriggerSVA` operand makes the predicate statically true in these configurations.

Both runs proved `Onehot0Check_A`, the active `EnableCheck_A` branch, and `AddrCheck_A`. All six proofs revalidated against the source and passed 18 standalone obligations. Both runs replayed a cover with reset deasserted, enable high, address zero, selection `0x03`, and the error output asserted. Restoring the default `EnableAlertTriggerSVA=1` in the same unbound standalone harness returns `REJECTED` at `prim_onehot_check.sv:153:3`. `AssertConnected_A` depends on runtime values and requires simulation-time scheduling. Integration alert connectivity remains unverified.

The startup regression checks explicit delay parsing, case equality on constants, a statically decisive Boolean guard, `genvar` binding, and omitted inactive branches. It rejects false predicates, runtime-dependent predicates, continuous nets with a constant steady-state value, variable delays, and separated time-unit suffixes. The generated-property regression separately checks qualified names, `genvar` and local signal binding, sampled history, and omission of inactive branches.

A follow-up run reused the Secure Ibex configuration with `DummyInstructions=1`, changed the manifest macro from `SYNTHESIS=1` to `FPV_ON=1`, and supplied the original `prim_assert_standard_macros.svh`. The event-mask synthesis run accepts the coefficient table queries, the generated `int` declarations, and the leading `##1` with `$stable` in the permutation assumptions. At `prim_lfsr.sv:499:3`, the original `ASSERT_KNOWN(DataKnownO_A, state_o)` expansion reports that `$isunknown` requires the four-state development profile. A separate diagnostic manifest exempted only `ASSERT_KNOWN` and `ASSERT_KNOWN_IF` through a prelude. The diagnostic run passes the LFSR named startup syntax and encounters a separate `$isunknown` call in the original compressed decoder at `ibex_compressed_decoder.sv:289:3`. Both full-core runs stop before transition model construction.

The Windows development build qualified the query semantics with the original 166 × 168-bit `prim_lfsr` coefficient table and both original width-check invocations copied verbatim into a separate harness. The unchanged DUT uses `SYNTHESIS=1`. The harness alone brings in the original standard assertion macro body with `FPV_ON=1`, so both copied checks elaborate as static guards. At `LfsrDw=4`, the `compact-v6` run proved the original DUT's four-bit feedback behavior and checked the table's first and last unpacked index, packed element size, and data at both endpoint indices. Both proofs were revalidated from source and passed all six standalone checks. The reset-to-feedback trace replayed. With the DUT configuration held fixed, changing the harness guard parameter to 2 or 169 activated the corresponding original lower or upper width guard and rejected elaboration. The focused regression additionally covers signed bounds, ascending and descending dimensions, package constants, and queries used directly as hierarchy actuals.

The signed `shift`, unsigned `sj` and `sk`, and the original `SjSkRange_M`, `SjSkDifferent_M`, and `SjSkStable_M` invocations from `prim_lfsr.sv:435–439` were copied verbatim into a separate active generate scope around the unchanged four-bit DUT. The harness uses `NumSboxes=2` and the original standard assertion macros. For valid post-reset observations, it proved that `(sj, sk)` is either `(0, 1)` or `(1, 0)`. The proof revalidated from source and all three standalone checks passed. A reset-bounded cover replayed through sample 3 with two consecutive active samples carrying `shift=-1`, `sj=1`, `sk=0`. The concluding reset closed the outstanding temporal assumption. A separate unbounded stability assertion over the same variables returned `WITNESS_PENDING_ASSUMPTION`. That result establishes neither a proof nor a completed counterexample.

The integer regression checks exact 32-bit hierarchy connections, signed and unsigned comparisons, declared bounds, generate-scope visibility and duplicate names. The sequence regression tests leading zero, fixed and ranged delays, all four sampled-value functions against a clocked reference, and an off-by-one counterexample. It replays the covers and counterexample and checks that shortening the bound by one event cannot complete the delayed cases.

The four-state development profile qualified `$isunknown` against the original Ibex load/store unit byte sign-extension block copied verbatim into a dedicated harness. The source SHA-256 is `cf32b24f749d7a1ad8e2675ed5747fcabade6595d99621cdabf6c7990611130e`. With one bounded step, a separate byte selector and reduction parity established that the 32-bit result contains X or Z exactly when the selected byte does. Q3AFORMAL revalidated the claim from RTL and the standalone checker accepted its proof certificate. A cover replayed a known sign-extended result despite X and Z in unselected bytes. An intentionally incorrect known-value assertion produced a source-replayed counterexample with Z in the selected sign bit. A separate 70-bit regression checks known inputs, X and Z beyond bit 63, effective masking, a hierarchy actual, and explicit rejection in the two-state profile.

The four-bit original `prim_lfsr` ran with `StatePermEn=1` and `StatePerm=8'h72` under `compact-v6`. The separate harness retained the native `gen_perm_check` block verbatim and used the original `ASSERT_I` expansion. The DUT used `SYNTHESIS=1`. The reset property for permuted output `0x2` revalidated from RTL and passed three standalone proof checks. A reset-to-feedback cover replayed with permuted output `0x5`. Changing the configuration to the duplicate permutation `8'h32` produced a source-located rejection from the original `gen_perm_check.PermutationCheck_A`. The focused regression also rejects writes to RTL outputs, nonblocking writes, reads before assignment and references to scratch outside the startup block.

A separate run selected unchanged `prim_lfsr` as the top with `FPV_ON=1`, `LfsrDw=4`, `EntropyDw=1`, `StateOutDw=4`, `StatePermEn=1`, `StatePerm=8'h72` and `MaxLenSVA=0`. A prelude exempted only the known-value macros to run this configuration in the two-state event-mask synthesis profile. The native `CoeffCheck_A` and `NextStateCheck_A` proved under `compact-v6`. Both revalidated from RTL and passed all six standalone proof checks. With the original module still at the top, `DefaultSeed=0` triggered the static guard at `prim_lfsr.sv:302:5`. Setting `StatePerm=8'h32` triggered the active named startup assertion at `prim_lfsr.sv:559:7`. The next-state proof exercised the original function call from a module-scope assertion and the statically selected Galois XOR branch.

The sampled four-state profile ran the entire unchanged `ibex_compressed_decoder` with `FPV_ON=1` and the original assertion macros. The original decoder source SHA-256 is `5c1ce8bb24a118d583ffaf70ca07fde6dcbcfb69d6710d401fa0b5b833a7fba2`. In a one-step bound with unconstrained four-state inputs, the native `IbexInstrValidKnown` assertion produced a source-replayed counterexample with reset deasserted and `valid_i=Z`. The native `IbexInstrLSBsKnown` assertion produced a second source-replayed counterexample with reset deasserted, `valid_i=1`, and `instr_i[1:0]=ZZ`. A separate harness proved that an instruction with low bits `11` passes through unchanged, with both status flags cleared, while reset is deasserted. The standalone checker accepted the bounded proof. A cover replayed matching X and Z bits on the upper input and output. These are snapshot results for primary inputs stable through each modeled sample.

Fixed packed array parameter patterns from the unchanged `prim_cipher_pkg` source were copied verbatim into a dedicated four-state harness. A bounded proof checked all 16 forward and inverse PRINCE shift-row entries against the index permutation `(4 + 5 × index) mod 16` and verified the certificate independently. A separate regression checks ascending layout, default-filled values, fixed packed array formal arguments, and statically indexed procedural destinations.

The four-state indexed-write run first used the original PRINCE package declarations and both shift-row functions copied verbatim through `endfunction : prince_shiftrows_64bit`. The subsequent size-cast build repeated the proof and both replays with the complete unchanged `prim_cipher_pkg` source. The harness calls the original 64-bit function with the forward and inverse tables. Its bounded proof established exact round-trip equality for arbitrary four-state data and checked the mapped lane against `(4 + 5 × index) mod 16` for every known index. The proof revalidated from source and passed the standalone checker. A trace replayed lane 4 at index zero. A second trace replayed an X-valued read for index `0z01` while the forward and inverse calls preserved the supplied X/Z nibbles.

Focused negative probes checked that a procedural write with a runtime base and one with a statically out-of-range slice are both rejected with source locations.

The four-state size-cast regression checks signed and unsigned X/Z extension, truncation, a constant width obtained from an array query, and zero-width rejection. A harness copied the full original 166 × 168-bit LFSR coefficient table and proved `$low`, `$high`, both `$size` dimensions, and the data at both endpoint indices. The separate checker accepted the proof. A later run included the original width-check invocations and the original standard assertion macros with `FPV_ON=1`. `LfsrDw=4` passed the independently checked proof. Values 2 and 169 triggered the original lower and upper elaboration `$fatal` guards, respectively.

The full unchanged `prim_cipher_pkg` also ran `present_get_dec_key64(data, 5'd0)`. Q3AFORMAL revalidated a bounded proof that the zero-round result equals any four-state input and the standalone checker accepted the certificate. A subprogram regression uses a known argument modified within the loop and rejects a runtime argument as loop control.

The four-state packed-element build exercised the original runtime `PRESENT_SBOX4[key_out[63 -: 4]]` lookup in the one- and two-round versions of the 64-bit key schedule. A separate, case-based substitution table matched the original cipher paper. The harness used the RTL's 64-bit rotation and round-counter placement. A one-step symbolic proof for all four-state keys confirmed both results. The standalone checker accepted its certificate. A zero key replayed a first-round output of `0xc000000000008000`. A key with Z at bit 63 replayed an all-X output nibble from the unknown table index while the remaining first-round bits were known. The focused regression covers both range directions, negative indices, nested reads and invalid indices. [Original PRESENT paper](https://www.iacr.org/archive/ches2007/47270450/47270450.pdf)

The four-state generate qualification instantiated the unchanged `prim_onehot_enc` twice with four outputs per instance. It also instantiated a harness twice with the original `matrix_col_t` and `revcol` declarations from `prim_lfsr.sv` copied verbatim into a generate scope configured for four four-bit nibbles. The independent checker accepted the bounded reversal and one-hot proofs. A source replay preserved distinct X/Z-containing nibbles in the two reversal instances while `0Z` on the left encoder produced `00XX` and known address `01` on the right encoder produced `0010`. A focused regression also checks generated combinational writes and two independently named generated assertions.

A separate harness used the original LFSR no-permutation assignments and original `gen_output_sva.OutputCheck_A` with the original macros and `FPV_ON=1`. The four-bit state and three-bit output were checked with an explicit assumption that the three retained bits were known. The proof revalidated and the independent checker accepted it. A trace replayed `lfsr_q=Z101` and `state_o=101` with reset deasserted. A focused negative probe rejected a generated assertion inside a child module during four-state preflight.

The four-state integer and leading-delay run copied the original `int shift;` and `int unsigned sk, sj;` declarations into an isolated generate scope. Two bounded proofs checked 32-bit width, all-X default values, and sampled stability after `##1`. Both revalidated from source and passed the independent checker. The replay showed all three undriven variables at X. The harness uses the SystemVerilog defaults and does not substitute symbolic stimulus for the original undriven declarations. The focused regression also checks a driven signed integer and four-state sign extension.

The original LFSR assignment `assign sbox_out[k*4 +: 4] = prim_cipher_pkg::PRINCE_SBOX4[sbox_in];` was copied verbatim into a four-lane generate harness that uses the full unchanged cipher package. A one-step bound proved the packed output against an independent case-based lookup for arbitrary four-state inputs. The separate checker accepted the proof. Two replays showed `0x08FE → 0xB64D` and `0xZ0F1 → 0xXB4F`. A runtime base and overlapping slice drivers were rejected in separate focused probes. The unchanged Secure Ibex four-state probe passes these integer, sequence, and assignment constructs during parsing. Its next rejection is the asynchronous reset event list at `prim_lfsr.sv:486:29`, before building the full-core model. [Original PRINCE paper](https://eprint.iacr.org/2012/529.pdf)

The sampled four-state reset build qualified the complete unchanged `ibex_csr` with `Width=4`, `ShadowCopy=1`, `ResetValue=0x9`, `FPV_ON=1` and the original assertion headers. The source SHA-256 was `6533fffc57e233b3961ebd94722a14a1a4320771ce4a76e69481bf2deb1d8514`. A separate wrapper instantiated the original module without modifications. At horizon two, source revalidation and the standalone proof checker accepted three bounded claims covering sampled reset, reset between samples, and normal writes with X/Z data. A source-replayed cover recorded a normal write of `0x2` followed by an interval reset to `0x9`. At all three clock observations the reset pin was high. On the final sample the shadow register was `0x6` and the mismatch output was zero.

Running Ibex's original `IbexCSREnValid` assertion directly at horizon one produced a replayed counterexample with `rst_ni=1` and `wr_en_i=Z` under unconstrained write-enable stimulus. The proof and replay commands explicitly enabled `--assume-binary-async-reset`. That restriction models asynchronous control values of 0 and 1 and keeps X and Z on ordinary data. State starts at X and the interval trace records reset occurrence at sample granularity. The result covers the original CSR and its generated shadow bank in the stated configuration.

The four-state startup and constant-power build checked the original Linear Feedback Shift Register (LFSR) permutation and alignment blocks copied verbatim from `prim_lfsr.sv` with the original assertion macros and `FPV_ON=1`. The LFSR source SHA-256 was `e51237c8cf3d3fb1d8696d9aa93ee3f7fb0f23f1c79ca28b976a401b5eb0ed50`. The named startup loop accepted the four-element identity permutation and rejected an enabled table with four identical entries. The same table was accepted with the check disabled. The nonlinear alignment check used the original expression `2**$clog2(LfsrDw) == LfsrDw && LfsrDw >= 16`. It accepted width 32 and rejected width 24 through the original elaboration diagnostic. The standalone checker accepted the bounded harness proof for each accepted configuration. Static configuration decisions are evaluated during elaboration.

With `SecureIbex=1`, `DummyInstructions=1`, `PMPEnable=1`, `MHPMCounterNum=10`, `RV32M=ibex_pkg::RV32MSlow` and `FPV_ON=1`, the full-core probe passed the reset event-list syntax, named startup block and constant exponentiation. Its first remaining four-state parser rejection was the fixed unpacked array port at `ibex_alu.sv:23:40`. This probe stops before constructing the full-core transition model.

The fixed-array build used the original two-element, 32-bit array ports and the original whole-array copy, default-fill, and write-enable assignments from `ibex_alu.sv` in a focused harness. The original source SHA-256 was `06ce1c3ce30807f715478cf9e3bc279cac1c1cc2fb95d289516169fadcf7b7dc`. The independent checker accepted bounded proofs of exact array copying and zero output for the extracted `RV32BNone` assignments. A replay preserved `0xX0123456` and `0xZ89ABCDE` as distinct array elements. The focused regression also checked array layout across module boundaries, positional patterns, X results from invalid or unknown indices, and rejection of a packed-vector actual connected to an unpacked formal.

The subsequent four-state build accepted separate drivers for `shift_amt[5]` and `shift_amt[4:0]` in the full unchanged `ibex_alu`. With `RV32B=ibex_pkg::RV32BNone` and `SYNTHESIS=1`, unconditional combinational proofs established that `imd_val_d_o` and `imd_val_we_o` are zero for every input in the four-state model. Both proofs revalidated from source and passed the standalone checker. The focused regression independently verifies a read of a bit driven by a separate assignment and rejects overlapping drivers and incomplete assignment within a driven slice.

The unchanged `ibex_branch_predict` (SHA-256 `78d4120eac2606e34b9338581eac55e3ba3b48c718799a46a887ac9efab2240e`) exercised named opcode casts and the original `BranchInsTypeOneHot` assertion with `FPV_ON=1`. The one-step proof of the original assertion and a separate wrapper's jump-target assertion both revalidated and passed the standalone checker. A source-replayed cover observed a predicted taken jump to `0x1008` from `0x1000` for instruction `0x0080006f`. Regression checks cover all four values for symbolic small vectors and confirm that X and Z contribute zero to counts of set bits.

The unchanged Secure Ibex probe with native assertions enabled now passes the fixed arrays, named enumeration casts and bit-vector assertion functions. It stops at `ibex_controller.sv:174:15` on the falling-edge simulation diagnostic process. A second manifest adds `SYNTHESIS=1`, which removes that process and selects the original project's dummy assertion macros. In that configuration the first rejection is the packed Physical Memory Protection configuration argument of `is_mml_m_exec_cfg` at `ibex_cs_registers.sv:135:46`. Both runs stop before building a full-core transition model.

The final Windows development build passed the command-line regression suite. The selected Ibex cases yielded 12 independently checked proof certificates and four source-replayed traces. Those cases use complete original RTL where stated and verbatim extracts where a focused harness is identified. The results qualify the listed constructs and configurations.

The follow-up four-state build accepts packed struct inputs to automatic functions. It also accepts module-scope falling-edge processes that only produce read-only display diagnostics. Such diagnostics contribute no transition equations. The frontend rejects state writes, other tasks, and function calls in diagnostic conditions or arguments.

A focused harness combined the original `is_mml_m_exec_cfg` function from `ibex_cs_registers.sv`, the original falling-edge diagnostic from `ibex_controller.sv`, and the complete unchanged `ibex_pkg.sv`. A one-step proof matched all four-state input combinations against an independent permission rule. It revalidated from source and passed the standalone proof checker. A source replay showed a locked configuration with execute and read enabled, write disabled, and `mode=2'bxz`, yielding `1`. Small regressions also reject a falling-edge state write, `$fatal`, and a function call in a diagnostic expression.

The unchanged Secure Ibex build was rerun with the same configuration and `FPV_ON=1`, with the native assertion macros active. The `dev-lower-four-state` command passed both previous parser blockers and returned exit code 2 at `ibex_cs_registers.sv:1086:34`, where a generate scope declares `pmp_cfg_t pmp_cfg[PMPNumRegions]`. The frontend rejects that generated packed-struct array declaration before model construction. The model output was empty.

The Windows development build passed the full command-line regression suite after both changes. The Ibex RTL staged for the full-core run matched the original source files by SHA-256.

The generated packed-struct array build accepts the original `pmp_cfg_t pmp_cfg[PMPNumRegions]` declaration. With two regions, a focused harness used that declaration and the original configuration readback assignment verbatim with the complete unchanged `ibex_pkg.sv`. An independent bit-layout reference checked both readback bytes over arbitrary four-state inputs. The proof revalidated and passed the standalone checker. A replay showed distinct X and Z bits preserved in both entries. The focused regression also checks writes to distinct fields across nested generate blocks, indexed reads, and rejection of an uncast integral value assigned to an enum field.

Rerunning unchanged Secure Ibex with `FPV_ON=1` and the native assertion macros advanced beyond the generated array declaration. The `dev-lower-four-state` command returned exit code 2 at `ibex_cs_registers.sv:1566:35` on the unsized based literal `'b0` in the assignment to `tselect_rdata`. It produced no full-core transition model. The final Windows development build passed the full command-line regression suite.

The next four-state build accepts unsized based literals with known digits via the existing decoder. The four original `'b0` assignments from the disabled trigger-register generate branch of `ibex_cs_registers.sv` were copied verbatim into a focused harness. A bounded proof established that their combined 97-bit output is all zero. It revalidated from source and passed the standalone checker. The focused regression checks the default 32-bit width, a 65-bit literal, signed and unsigned extension, truncation, and replay with an X/Z-valued data input. Unsized based literals with X or Z digits remain outside this profile.

The unchanged Secure Ibex rerun retained `FPV_ON=1` and the original assertion macros. It passed the unsized literal syntax and stopped at `ibex_if_stage.sv:368:12` on the simulation-only `export "DPI-C" function simutil_get_scramble_key` declaration. The Direct Programming Interface for C (DPI-C) declaration occurs inside the no-instruction-cache generate branch and is guarded by `` `ifndef SYNTHESIS ``. The frontend returned exit code 2 before constructing the full-core transition model.

The Windows development build passed the full command-line regression suite with the updated literal checks.

The DPI-C stub build accepted the original `simutil_get_scramble_key` and `simutil_get_scramble_nonce` export and function pairs copied verbatim from `ibex_if_stage.sv`. The source SHA-256 was `ba08780e97d3a042d8d78e803bc4397f2867a9b1292eeed551a637328c40ccea`. A focused harness with both stubs present proved exact combinational propagation of four-state input data. The proof revalidated from source and passed the standalone checker. Regression probes reject a stub write, missing definitions, and use of a stub from the design. The tool recognizes only the restricted simulation stub form and omits it from the formal model.

The unchanged `FPV_ON=1` Secure Ibex run parsed all RTL inputs and advanced into four-state preflight. It returned exit code 2 with `unsupported four-state memory, generate, or property in module: ibex_core`. Source inspection identified two applicable preflight restrictions. The active `g_core_busy_secure` branch contains a generated `prim_buf` instance at `ibex_core.sv:397`. The Ibex core also contains generated native assertions in the writeback configuration branches. The current preflight rejects generated instances and generated assertions in a child module. The command produced no full-core transition model.

The Windows development build passed the full command-line regression suite with the DPI-C stub checks.

The generated-hierarchy build validates the modules reached through the elaborated instance tree. It supports instances in active static generate branches and keeps child generated assertions under their complete instance and generate path. The focused regression checks two generated lanes through a wrapper, preserves clock mapping and sampled history, revalidates passing proofs and X/Z traces, and rejects an unresolved module when its generate branch is active.

A focused Ibex harness used the original Secure Ibex busy-signal generate block, the unchanged `prim_generic_buf`, and the original writeback assertion macro invocation with `FPV_ON=1`. The busy-result proof checked the four-state output against a separate reduction expression and passed the standalone checker. A replay observed `core_busy_o=0101` with busy inputs Z, X, and 1. The native assertion `u_core.gen_wb_stage.NoMemRFWriteWithoutPendingLoad` produced a replayed counterexample with reset deasserted, `rf_we_lsu=1`, and `outstanding_load_wb=Z` under unconstrained harness stimulus.

The unchanged `FPV_ON=1` Secure Ibex run completed parsing and elaboration, then stopped in four-state preflight at `ibex_alu` with `unsupported four-state memory, generate, or property`. The preflight still inspects the generate bodies of an active module type and rejects generated combinational processes in child modules. The ALU has such `always_comb` processes in its bit-manipulation branch at `ibex_alu.sv:412`, including the process at line 446. The command returned exit code 2 and did not produce a full-core transition model.

The Windows development build passed the full command-line regression suite with the generated-hierarchy checks.

The next four-state build accepts generated combinational processes in child modules using the existing recursive lowerer. A focused Ibex harness placed the original `ibex_alu.sv:446` bit-mask process verbatim inside a child generate scope. An independent bit-by-bit reduction reference matched the 32-bit mask for arbitrary four-state input, and the bounded proof passed the standalone checker. The cover replay placed Z at input bit 5 with all other bits zero and observed mask bits 4 through 0 set to 1 and all more significant bits X. The hierarchy regression also checks disjoint generated writes and rejects a process that leaves some driven bits unassigned on a control path.

The unchanged Secure Ibex run with `FPV_ON=1` passed parsing, elaboration and four-state preflight. Transition lowering returned exit code 2 at `ibex_core.sv:977:33` with `unresolved expression name 'id_stage_i'`. The failing continuous assignment computes `outstanding_load_id` by reading `id_stage_i.instr_executing`, `id_stage_i.lsu_req_dec`, and `id_stage_i.lsu_we` in assertion support logic. The command produced no full-core transition model.

The Windows development build passed the full command-line regression suite with the child generate-process checks.

The hierarchical-read build qualified both original `outstanding_load_id` and `outstanding_store_id` assignments from `ibex_core.sv:977–980` in a harness that supplies the three child-internal signals. Both results matched an independent reduction reference for arbitrary four-state inputs. The bounded proof revalidated from source and passed the standalone checker. A replay with instruction execution and request high and `lsu_we=Z` produced X on both outputs. The regression also tests multi-level instance paths, packed-field reads in a generated assignment, unknown names, and a combinational cycle through a child.

The unchanged Secure Ibex run with `FPV_ON=1` advanced past those reads and returned exit code 2 at `ibex_core.sv:1885:3` with `unresolved expression name 'gen_regfile_ecc'`. That line invokes `DV_FCOV_SIGNAL_GEN_IF` for a signal in the optional register-file error-correction branch. In a focused diagnostic, a handwritten generate-if correctly selected the fallback assignment. The same branches in a macro failed on the reference from the inactive branch. The generated-assignment lookup uses the shared macro invocation location to select source syntax. The full-core transition model was not produced.

The Windows development build passed the full command-line regression suite with the hierarchical-read checks.

The macro-branch build carries the selected generated statement's parser token index through elaboration. Generated continuous assignments and processes remain distinct even when they share a macro invocation source location. The focused regression checks both branches of a single macro with several assignments and a process.

A separate Ibex harness used both original `DV_FCOV_SIGNAL_GEN_IF` invocations from `ibex_core.sv:1885–1886` and the unchanged `dv_fcov_macros.svh`. The bounded proof established exact propagation of two four-state inputs when `RegFileECC=1` and constant zeros when `RegFileECC=0`. It revalidated from source and the standalone checker accepted its certificate. The cover replay showed `XZ` on the enabled output and `00` on the disabled output.

The unchanged Secure Ibex run with `FPV_ON=1` advanced past the coverage macro at line 1885 and stopped at `ibex_core.sv:1918:7` with `unresolved expression name 'cs_registers_i'`. The failing `warl_check_pmpcfg` coverage expression reads port `wr_data_i` through `cs_registers_i.g_pmp_registers.g_pmp_csrs[i_region].u_pmp_cfg_csr`. The current hierarchical continuous-read support does not cover that indexed generate path to a child port. The command returned exit code 2 and produced no full-core transition model.

The Windows development build passed the full command-line regression suite with the macro-branch checks.

The indexed port build resolves static generate indices from the referencing scope and reads child port values through the elaborated bindings. A focused Ibex harness used the original `warl_check_pmpcfg` coverage macro invocation from `ibex_core.sv:1918` with two instances of the unchanged `ibex_csr`. A bounded proof matched both outputs against an independent expression for arbitrary four-state data. The separate checker accepted the proof. A replay produced `observed=1X`, distinguishing a known mismatch on the second region from an unknown comparison on the first. The regression also covers output-port reads, packed bit selects after a port name, repeated reads across hierarchy, and rejection of runtime or out-of-range generate indices.

The unchanged Secure Ibex run with `FPV_ON=1` advanced past the coverage expression at line 1918. Lowering returned exit code 2 at `prim_lfsr.sv:585:5` on the native `ExtDefaultSeedInputCheck_A` assertion, where a `disable iff` guard covers a non-overlapped implication with `$past`. The current four-state `disable iff` support is limited to a single sample. The command produced no full-core transition model.

The Windows development build passed the full command-line regression suite with the indexed port checks.

The two-sample `disable iff` build handles a one-sample antecedent and consequent connected by `|=>` when the guard matches a modeled binary asynchronous reset. The SAT query and independent source replay cancel attempts when reset is active at either sample or asserts in the intervening interval. Sampled history advances through cancellation. Focused regressions independently check both endpoint guards, an interval reset, no cover hit on a cancelled attempt, a live attempt using `$past`, and a replayed failure with neither endpoint nor interval disabled.

A harness copied the original `ExtDefaultSeedInputCheck_A` and LFSR register process verbatim, using a 4-bit seed and a focused feedback path. With `FPV_ON=1`, original macros, and known seed data, its proof revalidated and passed the standalone checker. A cover replay loaded seed `0x9`. With unconstrained seed data the original assertion produced a replayed counterexample with `seed_i=ZZZZ` and reset deasserted at both samples, with no interval reset. This is a result for the focused harness.

The unchanged Secure Ibex run with `FPV_ON=1` advanced past `prim_lfsr.sv:585` and stopped at `prim_lfsr.sv:627:5` on `MaximalLengthCheck0_A`. Its guard is derived from `!rst_ni || perturbed_q`, which reads an internal register. Lowering returned `four-state disable iff requires primary inputs` with exit code 2 and produced no full-core transition model.

The Windows development build passed the full command-line regression suite with the two-sample disable checks.

The same-sample state-guard build lets a four-state `disable iff` condition read directly modeled registers. The guard evaluates after the nonblocking assignments at the clock edge and before any subsequent interval reset. The property still reads the pre-update sampled values. The regression proves suppression when the guard register is set at the edge, replays a cover that sees the old value after the guard register is cleared at the edge, and replays an uncancelled failure. Multi-sample guards remain restricted to the modeled primary asynchronous reset.

A focused harness used the original `gen_max_len_sva` block from `prim_lfsr.sv` with `FPV_ON=1` and the original macros. At a two-step bound and with `lfsr_q` constrained to `DefaultSeedLocal`, the original `MaximalLengthCheck0_A` revalidated from source and passed the standalone checker. Removing the constraint yielded a replayed counterexample with `cnt_q=0`, `perturbed_q=0`, reset deasserted, and `lfsr_q=ZZZZ`.

The unchanged Secure Ibex run with `FPV_ON=1` passed the generated checks at lines 627–630 and stopped on the module-level `NextStateCheck_A` at `prim_lfsr.sv:546:3`. Its antecedent starts with `##1` before a `|=>` implication. The four-state disable profile currently requires one-sample terms with no leading delay. Lowering returned exit code 2 and produced no full-core transition model.

The Windows development build passed the full command-line regression suite with the state-guard checks.

The leading-delay build keeps a `disable iff` attempt active from its initial sample, through the leading `##1`, and through the `|=>` consequent. The SAT query and source replay cancel the attempt when the modeled binary reset is active at any of the three samples or asserts in either intervening interval. The regression checks each interval, the middle sample, a cancelled cover, and replay of a live result with sampled history.

A focused four-bit Galois XOR harness used the original `NextStateCheck_A`, `compute_next_state`, next-state selection and register snippets from `prim_lfsr.sv`, along with the original assertion macros and `FPV_ON=1`. At a two-step bound the assertion revalidated and passed the standalone checker. The harness starts with a known seed load and constrains its data and enables to known values. A cover replay confirmed state `0x9` at the delayed antecedent and `0x8` at the consequent with entropy zero and no reset cancellation.

The unchanged Secure Ibex run with `FPV_ON=1` passed the original `NextStateCheck_A` lowering. It stopped at `ibex_id_stage.sv:406:7` in `gen_intermediate_val_reg`, where the asynchronous reset assigns only `imd_val_q[i]`. Lowering requires a constant reset value for the entire flattened target at this point, although the source resets the selected element to zero. The command returned exit code 2 and produced no full-core transition model.

The Windows development build passed the full command-line regression suite with the leading-delay checks.

The generated array reset build checks the constant reset value on each driven slice after removing sibling holds. A focused harness copied the original ID-stage `gen_intermediate_val_reg` and its readout assignment. The standalone checker accepted the reset proof. The replay wrote distinct values, including X/Z data, to the two 32-bit elements and then reset both elements between two sampled clock edges. The regression also checks independent writes and holds and rejects runtime-dependent reset data. The unchanged Secure Ibex model then exposed a runtime packed bit write to `mhpmcounter_we[mhpmcounter_idx]` at `ibex_cs_registers.sv:692`.

The four-state bit-write build updates a single selected bit when the index is known and in range. An X/Z or out-of-range index leaves the prior value intact. A focused harness used the original index assignment and counter write statement from `ibex_cs_registers.sv`. It proved equivalence to a one-hot decoder and replayed a mixed X/Z index with no bit set. Both source revalidation and the standalone proof check passed. The regression also covers signed indices, ascending and descending vectors, and definite assignment for combinational writes.

The unchanged Secure Ibex build with `FPV_ON=1` first produced a full single-clock transition model. It contains 1,073 signals, 940 combinational equations, 108 next-state equations, 98 native assertions, two harness assertions, and two harness covers. The first execution query stopped at the clock-as-data check. The only uses of the sampling clock as data were the two unconsumed `unused_clk` assignments in the original decoder and writeback bypass paths.

The clock-tap build checks clock dependencies of outputs, state updates, and properties through their combinational driver graphs. The original unused taps remain in the model. The command-line regression accepts unused clock aliases and still rejects clock-as-data when an alias drives an observable output. The full Windows command-line regression suite passed.

With the unchanged RTL, `FPV_ON=1`, `SecureIbex=1`, `DummyInstructions=1`, `PMPEnable=1`, `MHPMCounterNum=10`, and `RV32M=ibex_pkg::RV32MSlow`, `c_fetch_request` was covered at sample 2 and the exported trace replayed. Reset is low at sample 0 and the instruction request is high at sample 2. The original `IbexInstrValidKnown` assertion in the compressed decoder produced a separate source-replayed counterexample at sample 0. In that run, reset was deasserted from the first sample, register state started at X, and the decoder input `valid_i` was X. The binary asynchronous-reset option was enabled for both cases.

With `FPV_ON=1`, the original `prim_onehot_mux` assertion `SelIsOnehot_A` was proved with a four-lane, eight-bit multiplexer driven by the original `prim_onehot_enc`. The harness supplies unconstrained address, enable, reset and lane data. Source revalidation and all three standalone proof checks passed under `compact-v6`. A cover replay exhibited an enabled selection while reset was deasserted. A separate run with unconstrained selection reproduced a native assertion failure and replayed it with reset deasserted and all four selection bits high. The RTL used separate binding to the original generic AND primitive.

The focused `disable iff` regression proves an asynchronous abort between samples, proves that an aborted cover stays unreachable, and covers the same interrupted sequence without the guard. It also checks that the disable expression sees the current clock level and rejects guards that depend on RTL state. An earlier focused regression proved correct nested conditional expansion and validated that a selected static fatal branch rejects elaboration.

Before reducing the SAT encoding, the three-step full-core data-write cover returned `RESOURCE_LIMIT` at requested ceilings of 1,024, 2,048, and 4,096 MiB. The bounded encoder now starts from the selected claim and assumptions, follows state dependencies back through each sample, and generates clauses only for needed equations. Witness replay still evaluates every equation. With a 2,048 MiB ceiling the three-step query produced a checked certificate of no match within that bound. A five-step run reached the data-write request and replayed it. The latter trace allows unknown bus and address bits, so it establishes reachability for the unconstrained harness.

The directed store harness adds a sampled startup reset, prevents later interval reset assertions through the tested transaction, grants a request immediately, and sends a response one sample after each grant. It returns the `SW x2, 0(x1)` instruction word `0x0020A023` and models the external register read ports as known values. On the same Secure Ibex configuration and a six-step bound, source replay showed an instruction request accepted at sample 2, its response at sample 3, and the data write accepted at sample 4. The write uses byte enables `0xF`, address `0x80000100`, and data `0x01234567`. The witness SHA-256 is `77168257b81a2538b89c635387021c70ebc5fd212cbe8daabfbde0e09489f9a5`. The waveform SHA-256 is `a5d5f252cfb2a982ed58b70e6bfce4a86ceb99b5f933450f22370f778de62318`. [Store protocol fixture](../prototype/benchmark/fixtures/ibex-store-protocol.svh)

The startup-reset assumptions alone still permit a replayed `IbexInstrValidKnown` failure at sample 1. The instruction response-valid, error, and fetch-enable inputs are Z in this trace. The compressed decoder input `valid_i`, driven by `fetch_valid & ~fetch_err`, is X. This counterexample applies to the environment with reset constrained and the data and control inputs unconstrained. With the store protocol assumptions, the same assertion passed at a two-step bound, revalidated from RTL, and passed the standalone proof checker. The four- and six-step queries reached `RESOURCE_LIMIT`.

The Windows build passed the command-line regression suite, including a sequential assertion with an assumption and a separate replayed cover. Replacing an unrelated output multiplier with an exclusive OR gate produces an identical SAT query for the selected assertion.

The next encoder folds exact constant equalities implied by unconditional single-sample assumptions, including packed concatenations. Original assumptions remain in the query and are checked by source replay. The regression independently rechecks a proof with mixed X/Z values, replays a case in which a disabled assumption leaves an input free, and rejects conflicting assumptions. This change enabled a standalone-checked four-step certificate for `IbexInstrValidKnown` under the directed store assumptions. The six-step run exposed the proof checker's existing CNF clause ceiling. Compact exclusive OR and multiplexer clauses reduce the SAT representation without changing four-state semantics. The component test checked all 4,096 input triples, 256 arithmetic operand pairs, and 1,024 shift pairs.

The sampled four-state proof checker now accepts larger formulas under the same host memory accounting used by the prover. Internal revalidation and the standalone checker share a 2 million variable, 4 million CNF clause, and 12 million CNF literal ceiling for these queries. A test with 1,000,001 clauses passed for sampled four-state and reached the original limit when checked as a two-state artifact. The six-step `IbexInstrValidKnown` query with the directed store assumptions then passed. Its 462,603 variables, 1,381,863 clauses, and four proof records revalidated from the original RTL and passed the standalone checker. The query SHA-256 is `c33e464875d2204edef961de28a78fee1f453cf36aa65943ef465807ded5e878`.

The directed load case returns `LW x3, 0(x1)` and models a known data word. The accepted word load from `0x80000100` is visible at sample 4. At sample 5, the data response and writeback carry `0x89ABCDEF` to `x3`. Source replay confirmed both samples. The separate jump case executes `JAL x0, +16` from `0x80000080`, selects the jump path and obtains an instruction grant at `0x80000090` at sample 4. The jump witness SHA-256 is `892d408dd0c2074ffc6b8cd6c19bee64785380c8b32f0c4489e424d7152c13e3`. [Protocol fixture](../prototype/benchmark/fixtures/ibex-store-protocol.svh)

Five additional Secure Ibex configurations produced full models with `FPV_ON=1`. Each changes one parameter from the base run. The harness passes each option to the core instance. This matrix records elaboration and transition lowering only.

| Configuration change | Signals | Combinational equations | Next-state equations | Native assertions |
| --- | ---: | ---: | ---: | ---: |
| `RV32M=ibex_pkg::RV32MFast` | 1,086 | 952 | 109 | 102 |
| `WritebackStage=1` | 1,077 | 935 | 117 | 101 |
| `RV32B=ibex_pkg::RV32BBalanced` | 1,086 | 952 | 109 | 98 |
| `BranchPredictor=1` | 1,104 | 959 | 116 | 104 |
| `ICache=1` | 1,222 | 1,023 | 174 | 99 |

The three-step base-configuration sweep checked all 102 properties emitted by the lowered model. The initial build produced 95 checked outcomes. Seven cases were rerun on the scaled-checker build with a requested 3,072 MiB ceiling and a 90-second timeout after an initial proof or revalidation reached its resource limit. Both builds emitted the same transition model. The final audit matched every name and kind to the model inventory and confirmed 102 distinct, independently checked results. The audit SHA-256 is `d213d5c8aa568bc48ed6e6850823108648730037b548ccae00d4409a9ce4645d`.

| Property group | Independently verified or replayed result |
| --- | --- |
| 98 native assertions | 71 bounded passes and 27 replayed counterexamples |
| Two harness assertions | Two bounded passes |
| Two harness covers | Fetch request covered. Data write proved unreachable within three steps and covered at a deeper bound. |

The baseline permits four-state external inputs and does not require a startup reset sequence or valid memory responses. The 27 native counterexamples reproduce at samples 0, 1, and 3, with counts of 16, two, and nine respectively. The scaled-checker build also passed the full Windows command-line regression and independently replayed the directed store, load, and jump cases.

The symbolic bus harness holds reset active at sample 0, then releases it for the remaining samples. Each memory port permits arbitrary wait states and at most one outstanding transaction. Data, instruction words, and register-file inputs vary symbolically over known values. The register-file model permits different read values on successive samples, and interrupts and debug requests are held inactive. The five-step data response cover matched at sample 5 and passed source replay. [Symbolic bus fixture](../prototype/benchmark/fixtures/ibex-symbolic-bus.svh)

The encoder now fixes the metadata rail for inputs proven known by an unconditional single-sample assumption. It retains a symbolic data rail and independently checks the assumptions during replay. In the symbolic bus `IbexInstrValidKnown` query, the generated Conjunctive Normal Form (CNF) file decreased from 46,191,766 bytes to 43,475,001 bytes. Switching sampled SAT clauses to paged storage and releasing them before verification preserved the optimized query SHA-256 `1abb2178a881a0135a0620ec79fea47ec7b77b40dddfd2f431b5b96d0a2ca2b5`. The five-step proof passed source revalidation and the standalone checker.

Two additional directed cases passed source replay after startup reset. `C.ADDI x3, 1` wrote `0x80000101` to `x3` at sample 4 of the six-step run. The trace marks the instruction as compressed. With `RV32M=ibex_pkg::RV32MFast`, `MUL x3, x1, x2` wrote the low 32 bits `0xA3456700` at sample 6 of the seven-step run. The multiplication harness holds the data memory response and grant inputs inactive.

The companion assertions `p_compressed_addi_result` and `p_multiply_result` checked the writeback values with bounds of six and seven steps. Both certificates revalidated from source and passed the standalone checker. Each companion cover reaches the corresponding assertion antecedent.

Input restriction inference uses the full sequence horizon. A focused regression combines a same-sample known or fixed-value predicate with a later alternative beyond the bound. The earlier encoder lost the witness after treating the retained branch as unconditional. The corrected encoder preserves the witness as `WITNESS_PENDING_ASSUMPTION` and verifies it from source.

All 27 native properties with baseline counterexamples passed at a five-step bound under the symbolic bus assumptions. The audit matched each name to the original failing set and checked the regenerated query, proof digest, and standalone checker verdict. The two protocol covers replayed at samples 3 and 5. A separate cover reproduced a fetch request held before grant at sample 2, a grant at sample 3, a response stall at sample 4, and a response at sample 5. The audit SHA-256 is `30ac2320740fa5ab2637144b8310f629a937d0d13cd3ac94f87852ab0643eb5a`. The conclusions apply to the five-step environment with one outstanding transaction per port. The build with the horizon fix passed the full Windows command-line regression suite.

The Secure Ibex prefetch buffer defines two outstanding request slots. A separate harness mode allows both instruction slots while retaining one pending data request. Its transaction-count assertion revalidated from RTL and passed the standalone checker through sample 6. The full-queue and drain covers replayed independently. The drain trace starts at sample 4 with two outstanding requests and reaches zero at sample 6 after two responses.

The directed ordering responder supplies `ADDI x3, x0, 1` and `ADDI x4, x0, 2` in response order, with zero-register reads and no instruction-bus errors. The eight-step assertion requires the `x4` write at program counter `0x80000084` to follow the `x3` write and carry `2`. It revalidated from RTL and passed the standalone checker. The cover replay begins with two pending requests at sample 4 and ends on the second writeback at sample 8. The first formulation used an external instruction-data assumption and reached the checker variable ceiling. The checked run models the directed responder as RTL inside the harness.

In a separate six-step run with symbolic instruction data, a reference counter tracked already-granted fetches whose responses remained pending at a redirect. The assertion that those later responses are discarded before entering the fetch FIFO revalidated from RTL and passed the standalone checker. A cover replay showed a jump redirect with a pending fetch at sample 4 and the suppressed stale response at sample 5. The initial run used a continuous alias for the internal redirect signal.

The four-state lowerer now resolves child signals and connected ports in ordinary and generated procedural expressions. A regression checks an `always_ff` condition and assignment, an `always_comb` read, and a generated process driving a fixed output bit. It replays captured X/Z data and rejects a procedural write to a child signal. The original redirect harness now passes with a direct `dut.pc_set` read in `always_ff`. The two-fetch native-suite model is byte-identical across the two builds, with model SHA-256 `37c974731644007b24607cdd0a5a921d23d9532b4cfdf5b3b1b2a5e910e20a4a`.

All 30 selected native assertions passed at a five-step bound with two outstanding instruction requests and one outstanding data request permitted. This set includes the 27 original counterexamples, two fetch FIFO capacity checks, and instruction address alignment. One certificate for `IbexMultDivStateValid` reached the physical memory reserve on the first run. Its retry revalidated and passed the standalone checker on the procedural-read build. The combined audit checked the property inventory, model identities, and each certificate digest. Its SHA-256 is `80cc9790843e346c23ed55cc3d89ca344c901877fb8a29687075a7dc8918a031`. The full Windows command-line regression suite passed.

The original Secure Ibex core with `ICache=1` and `FPV_ON=1` was checked during startup. The scramble-key request and the first two tag invalidations replayed through sample 5, and the directed compressed instruction wrote `0x80000101` to `x3` at sample 4 while cache activity was blocked and cache lookup was disabled. An initial assertion required the data RAM request to stay inactive during tag invalidation. Its counterexample had both tag and data RAM request bits set with the tag valid bit cleared and the lookup acceptance signal low. The revised assertion checks the tag-valid bit and the qualified lookup signal. It passed source revalidation and the standalone checker at six steps. [Core cache fixture](../prototype/benchmark/fixtures/ibex-cache-boot.svh)

The sampled four-state index limit increased from 128 to 512 while the per-sequence span remains 128 offsets. The standalone original cache, with its default 4 KiB geometry, passed a 260-step tag-order proof and replayed the complete power-up scan. The trace wrote indices 0 through 255 on samples 4 through 259, in order, with both ways selected. The cache busy output cleared at sample 260. The proof revalidated from RTL and passed the standalone checker. The trace witness SHA-256 is `ff909c19c1c4fea8b0785bafeb4e4ab6cf0491544a354ffa04aa8593e6251587`. [Standalone cache fixture](../prototype/benchmark/fixtures/ibex-cache-invalidation.sv)

The separate refill-and-hit workload elaborates the original cache with a RAM model for one selected index. The 276-step SAT query reached the host private-memory ceiling before emitting evidence. The full Windows command-line regression suite for the extended sample bound passed, including a cover beyond sample 128 and rejection of a sample index beyond 512.

Concrete four-state replay checked a supplied reset trace against the model and assumptions and reached the refill-and-hit cover at sample 267. The original 4 KiB cache completed all 256 tag clears, obtained external grants for `0x80000100` and `0x80000104` at samples 261 and 262, and filled the line at sample 264. After a repeat lookup, the cache delivered `0x00100193` and `0x00200213` at samples 266 and 267 with grant and response inputs both low. The waveform SHA-256 is `2a57b73677dacf94294fa7f579f8e47b64f6cd87d3ec1929afe84231b8446c20`. The replay rejects a trace that violates the startup-reset assumption. This evidence applies to the supplied trace and the standalone cache with modeled RAM at one index.

The full Windows command-line regression suite passed on the replay build. The new tests cover a matched stimulus, a valid trace without a match, an overlong stimulus, an assumption violation, and a temporal assumption with an open boundary.

The full original Secure Ibex core with `ICache=1` and `FPV_ON=1` now has a separate software-enable cache trace. After 256 tag clears, the program executes `CSRRWI x0, CPUCTRLSTS, 1` at sample 261. The cache enable becomes active at sample 262. The external instruction bus grants the two target words at samples 264 and 265, and the harness records the target line fill before the return branch. The repeat lookup hits at sample 273. At sample 274, the core executes the cached instruction at `0x80000100` and writes `1` to `x3` with no external grant or response in that sample. The harness models RAM at one index and withholds further external grants to the target line after its first two grants. Replacing the cache-enable instruction with a no-operation instruction leaves the cache disabled and the cover unmet across the same 320-step stimulus. The paired waveform audit SHA-256 is `06059dc34e95b6390a75a74765a57c905e5fcb9fc740933e577740fd791ff3c9`. [Software-enable fixture](../prototype/benchmark/fixtures/ibex-cache-software-enable.svh)

The final Windows development build lowered the original baseline Secure Ibex with `FPV_ON=1` to 1,073 signals, 98 native assertions, two harness assertions, and two harness covers. The native inventory includes `dut.if_stage_i.gen_dummy_instr.dummy_instr_i.lfsr_i.NextStateCheck_A`. On the focused four-bit harness, the two-step `NextStateCheck_A` proof revalidated and the standalone checker accepted all 37 records. The regenerated query SHA-256 is `3ea6b6f7da7c1f9e22609f72528ed7a0d925c64f6f278c9bdbf2f07a2b7b7cca`.

With `--check-assertions`, replay reports each original assertion's completed obligations and conservative end-of-trace pending count. The cache-enable trace completed 16,484 obligations across 74 of its 99 native assertions. Nine native assertions had at least one pending attempt, including the delayed `NextStateCheck_A`. The cache-enable trace, its no-operation control, and the directed store, load, jump, compressed add, and fast multiply traces recorded zero completed assertion violations. These verdicts apply to the supplied traces and the lowered assertion model.

The branch predictor's optional generate path declares an unused internal signal without a driver. Four-state model construction removes unreferenced, undriven internal storage after hierarchy assembly and still rejects reads of undriven signals. With the first jump immediately after the enable instruction, both predictor configurations fetch the target before cache enable and the cache-hit cover misses. Moving the jump two instructions later in the harness program produces the following replay results. Each row uses the same stimulus and records zero completed assertion violations.

| Cache configuration | Cover sample |
| --- | ---: |
| Baseline | 278 |
| Branch prediction | 276 |
| Writeback stage | 279 |
| Branch prediction and writeback stage | 277 |
| No-operation control | No match |

The full Windows command-line regression suite passed, including the leading-delay cancellation tests and trace-replay checks for recorded assertion failures, pending attempts, and unused storage.

The original Secure Ibex core with `FPV_ON=1` replayed four trap-entry cases over 18 steps. The program responder supplies known instruction words and grants each fetch immediately. The illegal instruction handler read back both the cause and exception program counter through architectural register writes. The enabled software interrupt case completed the check that the global interrupt enable was set on entry. The masked control wrote the per-source interrupt enable and left the global enable clear.

| Case | Source replay result | Native assertions with completed obligations |
| --- | --- | ---: |
| Illegal compressed encoding at `0x80000080` | Handler fetch at `0x80000000`. The handler writes cause `0x00000002` at sample 7 and exception program counter `0x80000080` at sample 8. | 73 of 98 |
| Enabled machine software interrupt | Handler fetch at `0x8000000C` at sample 10 and cause `0x80000003` written at sample 12. | 71 of 98 |
| Pending software interrupt with global enable clear | Pending and masked at sample 5. | 70 of 98 |
| Masked software interrupt, handler cover | No match through sample 18. | 70 of 98 |

No completed assertion violations were recorded. Nine native assertions had open attempts in each trace. The audit rechecked the waveform and stimulus hashes and has SHA-256 `781f294dd8e067eb7281b59e4ee98ace08c6ae24689319d644cbc67652634608`. The eight- and ten-step software-interrupt entry queries reached the standalone checker clause and variable ceilings, respectively. [Trap program fixture](../prototype/benchmark/fixtures/ibex-trap-program.svh)

The masked configuration's `p_software_irq_requires_global_enable` passed through sample 6. Source revalidation and the standalone checker accepted the certificate with query SHA-256 `6c564cf548c348bf6a464dd00a032ac503f6c95ff7163046dba96aae85e6f5c3`. This bound covers the pending condition at sample 5 in the masked trace. The enabled trace exercises the assertion antecedent and reaches the handler beyond that proof bound.

The same full-core fixture exercises Debug Mode entry and return with the original `FPV_ON=1` assertions. An external halt request held over samples 5 through 9 redirected the fetch to `0x1A110800` at sample 7. The debug program read halt cause 3 at sample 9 and the saved program counter `0x80000088` at sample 10. `DRET` selected that fetch address at sample 12. The resumed instruction wrote `51` to `x6` at sample 14. The result reproduced both with and without trigger registers instantiated. Neither a low request throughout the trace nor a request at sample 5 alone reached this cover. Executing `DRET` outside Debug Mode raised the illegal-instruction trap and the handler read the original instruction address from `mepc`.

With an execution trigger programmed by the first handler, the post-return jump to `0x00000010` caused a second Debug Mode entry while `debug_req_i` was low. The handler read trigger cause 2 and saved address `0x00000010` by sample 27. The target instruction did not write back through sample 32. With the same stimulus and the trigger execute bit clear, the processor wrote `85` to `x7` at sample 23 and the second-entry cover missed. These comparisons use the original core and vary the harness program that writes the trigger registers. [Trap program fixture](../prototype/benchmark/fixtures/ibex-trap-program.svh)

Replay with assertion checking alone completed both debug return obligations and reported `TRACE_ASSERTIONS_PENDING` for nine other assertions with open attempts. Across all fourteen runs on the final Windows build, the replay audits verified the waveform and stimulus digests and recorded zero completed assertion violations. The debug audit SHA-256 is `a32d8dd139277780a06ca60ae4ee64bbf555ecfd5790a49050b057926894e78e`. The trigger audit SHA-256 is `06f6417293874a3cceba01f9e52ca9a74957212d02c58d539ce3ddd2f68b9a99`.

The original Secure Ibex core with `FPV_ON=1` ran load and store access-fault programs with and without the optional writeback stage. Both programs accessed `0x00000100` at sample 4. The bus returned an error at sample 5 and the core fetched the handler at `0x80000000` at sample 6. The handler read `mcause=5` for the load and `mcause=7` for the store. It read `mepc=0x80000080` and `mtval=0x00000100` in both cases. The last read completed at sample 10 in the baseline configuration and sample 11 with writeback enabled.

The faulted load did not write its destination register `x3`, and both fault cases suppressed the following instruction's write to `x7`. With the same stimulus and a successful bus response, the load wrote `0x89ABCDEF` to `x3` at sample 5 and the instruction following the store wrote `42` to `x7` at sample 6. The successful-response controls did not fetch the handler through sample 24. [Trap program fixture](../prototype/benchmark/fixtures/ibex-trap-program.svh)

The final Windows build replayed 12 cases with zero completed assertion violations. The replay audit verified the stimulus and waveform hashes and has SHA-256 `6264175e486e455b4823a3ae455b79c860ae1d18b5be7637ef89431dd3087936`. With `WritebackStage=1`, separate seven-step proofs checked suppression of the faulted load's writeback and of the instruction following the faulted store. Both revalidated from the original source and passed the standalone checker. The proof audit SHA-256 is `cf2f4c470c2bfd8c8a81638e044d0ca28fe7c308a6496ee6c3792271f7886059`. The handler's architectural register reads were verified by replay at later samples.

The original Secure Ibex core with `FPV_ON=1` received an instruction access error with the response to the fetch at `0x80000080`. The handler fetched from `0x80000000` and read `mcause=1`, `mepc=0x80000080`, and `mtval=0x80000080`. The faulted instruction did not write `x3`. Replaying with the same stimulus at sample 9 reached the handler cover. With `WritebackStage=1`, it reached the same cover at sample 10. In the successful-response control, `ADDI x3, x0, 42` wrote `42` at sample 4, while the access-fault handler cover remained unmet through sample 24.

All four instruction-access traces recorded zero completed assertion violations. The faulted cases each completed 22 checks of `p_instruction_access_fault_no_writeback`. The instruction-access audit SHA-256 is `6ff6bd2fa20a422e9d2507da28b9fd3df6ef9ebf31d28de618a40bd2a9c781c5`. The full Windows command-line regression passed on the build used for these traces.

The original Secure Ibex with `FPV_ON=1` now has paired taken and not-taken branch traces. `BEQ x0, x0, +16` skipped the fall-through write and wrote `42` to `x3` at sample 7, or sample 8 with `WritebackStage=1`. `BNE x0, x0, +16` wrote `17` to `x3` at sample 5, or sample 6 with writeback enabled. The opposite-path covers remained unmet in all four configurations. Each of the eight replay checks recorded zero completed assertion violations. The branch replay audit SHA-256 is `a9100a8cd08d9b5158adfae6027015ea121cdf0fe90d4a4b8b5fd341ccedc15a`.

The four-state SVA lowerer accepts the original `NextStateCheck_A` shape in `prim_lfsr.sv:546`: a single leading `##1` in the antecedent of `|=>`. The original `ASSERT` macro supplies `disable iff ((rst_ni) !== '0)` through its default reset argument. This property does not use `perturbed_q`; that stateful guard belongs to the separate maximal-length assertions at `prim_lfsr.sv:627–630`. The leading-delay profile models reset cancellation throughout the active attempt, including the primary asynchronous reset interval. Stateful `disable iff` guards are also supported for this single leading-delay form and are evaluated after each modeled clock update. Focused regressions check both reset-only and stateful guards, canceled attempts, an equivalent unguarded counterexample, and canceled covers.

The original Secure Ibex manifest with `FPV_ON=1` now lowers to a complete top-level model: 1,073 signals, 100 assertions, and two covers. The inventory includes `dut.if_stage_i.gen_dummy_instr.dummy_instr_i.lfsr_i.NextStateCheck_A`. The staged `prim_lfsr.sv` SHA-256 is `e51237c8cf3d3fb1d8696d9aa93ee3f7fb0f23f1c79ca28b976a401b5eb0ed50`. The model identity (`model_sha256` in the CLI result) is `db781902f2460a8fce13e9104ee896e8af879c81f0ddeb0e7de02a354f44a8e0`.

At a three-step bound, the full-core `NextStateCheck_A` query returned `BOUNDED_PASS`. Source revalidation returned `REVALIDATED`, and the independent DRAT checker accepted the single proof record. The proof-model SHA-256 is `b686d33671e9c1c89ba435c8bceac5b2ae6d906fe9ec66ae4d4fe63745723fa7`, the query SHA-256 is `9b1799394f1264faa02b320f525d88c25d120ac75bf920eb85456d0d88c54010`, and the DRAT file SHA-256 is `41af7163fc5c62bc98e212b323f66b3c72d95f03e50baee60a349ad355e66af7`. The full Windows CLI regression also passed on the final build. This is a bounded check of the selected assertion, not an unbounded proof of the entire core.

A fresh Windows development build repeated the qualification using the unchanged `four.q3a` manifest with `FPV_ON=1`. The complete model again contains 1,073 signals, 100 assertions, and two covers; the manifest SHA-256 is `420c275789cbfa35f2457bff4c2f8c13bf820cf4c12ec410a86d3ea826fb4ba3`, the staged `prim_lfsr.sv` SHA-256 is `e51237c8cf3d3fb1d8696d9aa93ee3f7fb0f23f1c79ca28b976a401b5eb0ed50`, and the serialized model file is `q3aformal/build/full-cli-regression-final/secure-ibex-fpv-on-leading-delay-model.json` (SHA-256 `f46c4009dbcef415e5ccff7e144e73a5539dd9a271a483b8a4308c11dc43b9d9`). The model identity remains `db781902f2460a8fce13e9104ee896e8af879c81f0ddeb0e7de02a354f44a8e0`. The targeted leading-delay and stateful-disable regressions passed on that fresh build. The full-core `NextStateCheck_A` again returned `BOUNDED_PASS` at three steps with `rst_ni` modeled as the binary asynchronous reset; source revalidation returned `REVALIDATED`, and the independent DRAT checker accepted the certificate. Fresh proof-model SHA-256: `3e7ad95b0f2f2128597038769ebd094990950d9586043a3e0f5c17141d417ad8`; query SHA-256: `9b1799394f1264faa02b320f525d88c25d120ac75bf920eb85456d0d88c54010`; DRAT SHA-256: `da41f7e8a9a7762dbe2ce8d4995fb2bc96ebd46944e9508f8db2f819df02555d`.

The final Windows qualification then checked every native property emitted by the original `FPV_ON=1` model at a three-step bound: all 100 assertions and both covers. All 102 records passed their applicable evidence checks. Results were 73 `BOUNDED_PASS` assertions with source revalidation and independent DRAT acceptance, 27 `COUNTEREXAMPLE` assertions with source-replayed and witness-revalidated traces, one `COVERED` cover, and one `NOT_FOUND_WITHIN_BOUND` cover. Every counterexample trace kept `rst_ni` deasserted (`1`) for all four sampled values, so these traces demonstrate behavior without a reset pulse; they are not yet evidence of post-reset design bugs. The one unreached cover is inconclusive at this bound. `NextStateCheck_A` is among the 73 independently checked bounded passes; that bounded result does not establish that the antecedent activated (non-vacuity). The complete JSONL audit is `q3aformal/build/full-cli-regression-final/secure-ibex-fpv-on-all-properties-bound3.jsonl` (SHA-256 `fd7bc3e676853f278c3741b5ddde75bcf6c1e5413c964704e101b840539c7d92c`). The audit pins the project, RTL input, executable, and checker hashes and records the 30-second / 2,048-MiB limits. This establishes that Q3AFORMAL can lower the whole core and execute/replay/check every emitted property in this bounded profile; it does not establish unbounded correctness or reset-constrained whole-core correctness.

To remove the unconstrained-reset ambiguity, the unchanged core was then run under `core_symbolic_bus_wrapper.sv`. This wrapper asserts a startup reset, keeps static control inputs at known values, requires known instruction/data/RF values, and constrains instruction/data grants and responses to the modeled one-outstanding bus protocol while keeping instruction contents symbolic. The lowered model identity is `2d787996ce7d8c715340cba938ec3d79abb0a9b2668855bac68f787e9535f51a`. At five steps the qualification covered all 100 original assertions and all four covers: 98 assertions passed in the initial batch, two reached the 30-second per-property limit, and all four covers were reached and independently replayed. The two timeouts were retried individually. `dut.id_stage_i.IbexBranchDecisionValid` passed at five steps with source revalidation and 398 standalone DRAT records. `dut.IbexCsrWdataIntKnown` passed with a 300-second/4,096-MiB limit; source revalidation returned `REVALIDATED` and the standalone checker accepted 1,433 DRAT records. Thus all 100 assertions have a checked bounded pass and all four covers have checked witnesses under this stated environment and depth. The initial all-property audit is `q3aformal/build/full-cli-regression-final/secure-ibex-symbolic-bus-bound5.jsonl` (SHA-256 `5ed03c652a312c333fe79be95e26328432500d289a91384b6264f635e41ee73e`); targeted retries are recorded in `secure-ibex-symbolic-bus-bound5-timeout-retry.jsonl` and the CSR query/certificate are retained under `ibex-csr-wdata-int-bound5-evidence-run/`. This remains bounded verification under explicit assumptions, not an unbounded proof or unrestricted-environment result.

The first parameter-matrix attempt used `core_dummy_wrapper.sv`, whose `ibex_core` instance does not pass `ICache` or `BranchPredictor`; those two rows are excluded as invalid variant evidence. The corrected qualification uses [`ibex-symbolic-bus-matrix-wrapper.sv`](../prototype/benchmark/fixtures/ibex-symbolic-bus-matrix-wrapper.sv) (SHA-256 `5d093f6f1d9e3449e638a66d80614980021b6a434cb839311d3b301b300c03c6`), which explicitly forwards both parameters, and includes `ibex_icache.sv` in the ICache project. The six-entry lowering audit is `q3aformal/build/full-cli-regression-final/secure-ibex-symbolic-parameter-matrix-lowering.json` (SHA-256 `894a150e7d21e46777abcc94b508a7d652f7959c29cb68eeb59c0ca285817cf4`). It records model identities, total property counts, and matched signal counts for baseline RV32M slow, RV32M fast, writeback stage, branch predictor, ICache, and balanced RV32B.

At five steps under the startup-reset/symbolic-bus assumptions, all feature-specific assertion subsets passed source revalidation and independent DRAT checking: five RV32M fast assertions, five writeback-stage assertions, seven branch-predictor assertions, and three ICache assertions. Their JSONL audits are `secure-ibex-fast-multiply-native-assertions-bound5.jsonl` (SHA-256 `eb96699f0446d0b8c8251393589b9d74eeef5df377f3a122a36c8e80d28b5b27`), `secure-ibex-writeback-native-assertions-bound5.jsonl` (`ecdd559cfa481c4ceaea473b7f42fa426c781447f0a58b890437c5c6a3408928`), `secure-ibex-branch-predictor-new-assertions-bound5.jsonl` (`30d14fee23e36c3af1e19cd7edb933eaa5acb3849e541fdfea1808b9a5bc90b5`), and `secure-ibex-icache-new-assertions-bound5.jsonl` (`fb7f4ab61dc3d371e6ed6ef048df771e0e1f0a9fa5af9674673aab079ce21c1e`). The balanced-RV32B variant has lowering evidence only. These are targeted proofs for variant-specific assertions, not a full all-property proof of each parameter variant. The targeted runs do not include separate antecedent-activation covers, so a bounded pass alone does not show that every property was exercised non-vacuously.

The corrected branch-predictor configuration was then qualified across every property emitted by the complete `FPV_ON=1` core model, using the corrected parameter-forwarding wrapper and the same startup-reset/symbolic-bus assumptions. The model contains 106 assertions and four covers. At five steps with a 120-second/4,096-MiB per-property limit, the batch returned 105 `BOUNDED_PASS` assertions, one timeout (`dut.IbexCsrWdataIntKnown`), and four `COVERED` witnesses. All 105 assertion passes were source-revalidated and accepted by the standalone DRAT checker; all four cover witnesses were source-replayed and witness-revalidated. The timed-out assertion was retried alone with a 300-second/4,096-MiB limit and passed in 152.078 seconds; source revalidation succeeded and the standalone checker accepted 1,657 DRAT records. Therefore all 106 assertions and four covers have checked bounded outcomes for this configuration at depth five. The batch audit is `q3aformal/build/full-cli-regression-final/secure-ibex-branch-predictor-full-bound5.jsonl` (SHA-256 `f0093aee3b089e9867879f752a623fbc3edf89e957af9c4830149c0ce53a733`); the isolated retry is `secure-ibex-branch-predictor-csr-timeout-retry-bound5.jsonl` (SHA-256 `c8872499fa82b96f0b092add1c7bf53bc8d8264c3c1682416b8c60f2cde8422`). In particular, the original `NextStateCheck_A` at `dut.if_stage_i.gen_dummy_instr.dummy_instr_i.lfsr_i.NextStateCheck_A` passed at five steps, was source-revalidated, and had its DRAT certificate accepted. These results establish complete bounded property processing for this configured model; they are not unbounded proofs and do not establish behavior outside the wrapper assumptions or non-vacuity of every assertion antecedent.

#### Full ICache configuration sweep

The first full `ICache=1` sweep found one replayed counterexample in `dut.IbexCsrWdataIntKnown`; the other 100 assertions passed and all four covers were reached. The witness showed `ic_scr_key_valid_i = Z`, which propagated an unknown into CSR write data after reset. The shared matrix wrapper had omitted this external handshake from `KnownInputs_M`. This was a harness input-modeling gap. A versioned fixture, [`ibex-symbolic-bus-matrix-wrapper-known-cache-inputs.sv`](../prototype/benchmark/fixtures/ibex-symbolic-bus-matrix-wrapper-known-cache-inputs.sv), now requires the handshake input to be known while allowing either binary value. Its SHA-256 is `91fbf1f1350a162481ba6a43483268a34883d100bdd10245d8635ad8d543b2c4`.

The corrected project was re-lowered with the ICache hierarchy active: 1,227 signals, 101 assertions, six assumptions, and four covers. The five-step full sweep used a 300-second/4,096-MiB per-property limit. All 101 assertions returned `BOUNDED_PASS`, passed source revalidation, and were accepted by the standalone DRAT checker; all four covers were source-replayed and witness-revalidated. `dut.IbexCsrWdataIntKnown` passed in 187.218 seconds with 2,877 accepted DRAT records, and `NextStateCheck_A` passed with source revalidation and an accepted DRAT certificate. The full audit is `q3aformal/build/full-cli-regression-final/secure-ibex-icache-known-cache-inputs-full-bound5.jsonl` (SHA-256 `00292a40661aa031b35f1eef2981a08df34f87a99efda4a60d4d9cc60be81a4a`). The isolated CSR retry is `secure-ibex-icache-csr-known-keyvalid-retry-bound5.jsonl` (SHA-256 `f505e4bf47623bc2117cdeaf9e427507b720af84c1ab7afd968b8b61c741bd81`). These are bounded results at depth five under the wrapper's reset, known-input, and symbolic-bus assumptions, not unbounded proofs.

The full `RV32MFast` configuration was checked next using the same versioned known-input wrapper. The lowered model contains 1,091 signals, 104 assertions, six assumptions, and four covers. At depth five with a 300-second/4,096-MiB per-property limit, all 104 assertions returned `BOUNDED_PASS`, passed source revalidation, and were accepted by the standalone DRAT checker; all four cover witnesses were source-replayed and witness-revalidated. `NextStateCheck_A` also passed, was source-revalidated, and had its certificate accepted. The audit is `q3aformal/build/full-cli-regression-final/secure-ibex-rv32m-fast-full-known-inputs-bound5.jsonl` (SHA-256 `0a09b9b6f1b8a4332860ef13ce2d5ef6b8dc4f58d840418b0be346058a4a3194`). This is bounded evidence under the same wrapper assumptions.

#### Priorities

| Priority | Change | Evidence required |
| --- | --- | --- |
| 1 | Build an Ibex construct matrix from the pinned source and identify the first unsupported construct for each selected configuration. Prioritize changes that unblock several modules or configurations. | Record the source revision, manifest, profile, construct, failing stage, and source location. For an unblocked Ibex case, recheck the proof independently or replay a representative trace. |
| 2 | Expand type and aggregate support where Ibex exposes gaps, including package and generate scopes, function signatures, and hierarchical bindings. | Check packed width, signed conversion, nominal enum identity, member order, and rejection of incompatible types with targeted inputs. |
| 3 | Extend procedural and assertion constructs that block a selected Ibex configuration or property. | Use targeted checks for control flow, assignment order, reset behavior, and temporal sampling as applicable. Verify results on the original Ibex RTL with a separate harness. |
| 4 | Record proof resource limits that affect Ibex qualification. | Retain the symbolic input domain and distinguish a proof-search limit from a language-support gap. |

Compatibility reporting should distinguish source rejection, failure to build the transition model, exhausted proof resources, a replayed counterexample, and an independently checked proof. A fixed opcode proof is useful for isolating a datapath, with its result limited to that input configuration.

#### Writeback-stage counterexample triage

The five-step `FPV_ON=1` writeback-stage sweep contains 107 properties: 98 assertions passed with source revalidation and standalone DRAT checking, five assertions produced source-replayed counterexamples, and all four covers were checked. Four counterexamples (`IbexBranchDecisionValid`, `IbexCsrWdataIntKnown`, `IbexDataAddrUnknown`, and `IbexDataOffsetKnown`) share an unknown `MINSTRET` read at sample 4. The CSR address is `0xB02`, the dynamic index is 2, and the raw/incremented counter values are known. The selected `mhpmcounter[2]` value becomes unknown because the writeback-stage speculative retire input is unknown. The fifth counterexample, `IbexInstrAddrUnknown`, is downstream of the same unknown CSR value: the symbolic instruction stream uses the unknown writeback value as a jump-register base, causing a request with an unknown address at sample 5.

The source-grounded cause is the writeback harness configuration: `core_symbolic_bus_wrapper.sv` declares `ResetAll` but does not pass it to `ibex_core`, so the core keeps its default `ResetAll=0`. In this mode, `wb_count_q` is not reset and remains X until written. A diagnostic copy of the wrapper forwarded `.ResetAll(ResetAll)` and elaborated with `ResetAll=1`; replaying all five original counterexample input traces against that model produced zero completed assertion failures, including completed obligations for each target assertion. This is diagnostic replay evidence, not a proof that all writeback-stage assertions pass. A new five-step SAT proof of `IbexBranchDecisionValid` on that diagnostic configuration timed out at 300 seconds after generating a 60,886,168-byte query, so it is not counted as a pass. The repository's two parameter-matrix wrapper fixtures now forward `ResetAll`; their current hashes and configuration guidance are recorded in the benchmark README. The previously generated writeback project still uses its old wrapper snapshot and must be regenerated from the corrected fixture before a new full sweep.

The original sweep remains at `q3aformal/build/full-cli-regression-final/secure-ibex-writeback-full-known-inputs-bound5.jsonl`. Fresh counterexample and verification artifacts are under `q3aformal/build/full-cli-regression-final/writeback-cex-replay-fresh2/` and `writeback-instr-addr-unknown-fresh/`; the temporary `ResetAll=1` model, replay traces, and timeout evidence are under `resetall-diagnostic-model.json` and `resetall-diagnostic2/`. A fresh model built from the corrected repository matrix fixture with `ResetAll=1` lowered to 1,082 signals and 113 properties, with an asynchronous-reset next-state equation for `wb_count_q`. Replaying all five original counterexample input traces against that exact fixture/configuration produced zero completed assertion failures; the target assertions had 1–4 completed obligations apiece. A direct five-step proof of `IbexInstrAddrUnknown` on this model timed out at 120 seconds after producing a 61,786,888-byte query. Replay validates only those five traces; the timeout is not a bounded pass. This finding does not indicate a dynamic unpacked-array indexing defect in the frontend: source replay reproduced the unknown from the RTL-selected speculative counter value. At the time of this triage, the corrected fixture still needed a complete sweep; the later run on the corrected ResetAll=0 project is recorded in the current full-core qualification section below.


### Latest Secure Ibex rerun: leading-delay `disable iff` (2026-11-29)

The current Windows development binary reran the unchanged Secure Ibex design with the original assertions enabled. The manifest defines `FPV_ON=1`, uses `Q3A-FOUR-STATE-DEVELOPMENT`, and selects `SecureIbex=1`, `DummyInstructions=1`, `PMPEnable=1`, `MHPMCounterNum=10`, `RV32M=ibex_pkg::RV32MSlow`, and the core's default `ResetAll=0`. The test wrapper forwards that parameter; the Ibex RTL snapshot and assertion bodies remain unchanged.

`dev-lower-four-state` completed with exit code 0 and generated a full model: 1,082 signals, 113 properties (103 assertions, six assumptions, and four covers). The inventory includes the original `dut.if_stage_i.gen_dummy_instr.dummy_instr_i.lfsr_i.NextStateCheck_A` at `prim_lfsr.sv:546:3`, whose antecedent begins with `##1` before `|=>`. This supersedes the earlier report that model construction stopped at `ibex_id_stage.sv:406`.

The original full-core `NextStateCheck_A` passed a two-step bounded proof. `dev-verify-four-state` returned `REVALIDATED`, and the independent DRAT checker returned `Q3A_PROOF_CHECK ACCEPTED`. The proof establishes only the stated two-step bound; it is not an unbounded proof of all Secure Ibex assertions.

The focused regressions were also rerun using the current development binary. They passed for both the stateful post-clock guard `!rst_n || perturbed_q` with a leading `##1` and `|=>`, and the asynchronous-reset guard across both delay intervals and the delayed sample. Each proof was source-revalidated and independently checked; the tests also replayed the cancelled cover and live counterexample paths.

Evidence is saved under `q3aformal/build/full-cli-regression-final/ibex-nextstate-reset0-rerun-20261129/` and `q3aformal/build/full-cli-regression-final/leading-delay-recheck-20261129/`. Full-core model construction is confirmed. The subsequent five-step qualification of all 103 assertions and four covers is recorded below.


### Windows installation rerun with explicit-clock Four-State support (2026-12-11)

The Windows package installed into a separate qualification directory reran all 107 assertion and cover properties for Secure Ibex with FPV_ON=1, ResetAll=0, and the same writeback-stage manifest. At five steps with a 120-second deadline and a 1024 MiB limit per property, the run reproduced 98 BOUNDED_PASS, five COUNTEREXAMPLE and four COVERED results. All 107 matched the baseline and passed source revalidation. The standalone DRAT checker accepted the 98 bounded proof artifacts. All 34 source and manifest files retained their original SHA-256 digests. The raw model SHA-256 was ed16451e56cc3c765c597c8f2a814bcaabcfefb2aaba86c9188b08d682b0976b.

The five counterexamples reproduce the existing MINSTRET unknown-value finding for this configuration. See [RTL bug report](Q3AFORMAL_RTL_BUG_REPORT.md). The machine-readable result summary SHA-256 is 3898ba668a4483b2e5bbde71c390619591a9067330c991cf36726bb4a24e3b0a.

### Current full-core Secure Ibex qualification (2026-11-29)

A fresh five-step qualification used the current `writeback-resetall-reset0.q3a` manifest, the corrected parameter-forwarding wrapper, the unchanged Secure Ibex RTL snapshot, and all original assertions with `FPV_ON=1`. The effective `ResetAll=0` is the core's default. Each property was proved or replayed, revalidated from RTL, and independently checked with the standalone DRAT checker where applicable. The first batch hit the adaptive host-memory reserve on eight properties. Those eight were retried after available physical memory recovered; all eight then completed under the same 300-second, 4-GiB-per-job limits.

The combined inventory contains all 107 assertion and cover properties from the full model: 98 assertions returned `BOUNDED_PASS`, five assertions produced source-replayed counterexamples, and all four covers were reached. Every one of the 107 records is marked independently checked. The initial memory stops are not counted as proof results; the retries supplied the final checked result for each affected property.

The five counterexamples are `IbexBranchDecisionValid`, `IbexCsrWdataIntKnown`, `IbexDataAddrUnknown`, `IbexDataOffsetKnown`, and `IbexInstrAddrUnknown`. In the replayed traces, the core is reset at startup, but `wb_count_q` is X at sample 4 in this default `ResetAll=0` configuration. The symbolic instruction stream reads CSR address `0xB02` (`MINSTRET`), producing an X-valued CSR result at sample 5. The X then reaches the CSR write-data, branch-decision, LSU address/offset, or instruction-address assertion cones. These are source-replayed design/environment counterexamples, not unsupported SVA constructs or parser failures. Forcing `ResetAll=1` would change the core configuration and is not used to hide these default-configuration results.

This closes the five-step assertion/cover qualification for this specific Secure Ibex configuration. `BOUNDED_PASS` is limited to five sampled steps and does not establish unbounded correctness. Artifacts:

- Consolidated, all-checked 107-property report: `q3aformal/build/full-cli-regression-final/ibex-current-reset0-full-bound5-qualified-20261129.jsonl`
- Initial full batch: `q3aformal/build/full-cli-regression-final/ibex-current-reset0-full-bound5-20261129.jsonl`
- Retry of the eight resource-limited records: `q3aformal/build/full-cli-regression-final/ibex-current-reset0-resource-retry-bound5-20261129.jsonl`
- Preserved source-replayed counterexample evidence: `q3aformal/build/full-cli-regression-final/ibex-current-reset0-cex-evidence-20261129/`
- Full transition model: `q3aformal/build/full-cli-regression-final/ibex-nextstate-reset0-rerun-20261129/model.json`

## Resource optimization plan and targeted results

*Original record `RESOURCE_OPTIMIZATION_PLAN_2026-11-30.md`. Original title: Q3AFORMAL Resource Optimization Plan.*

**Status:** staged implementation; further work remains open
**Review input:** `q3aformal_issue_report.zip` supplied on 2026-11-30
**Scope:** memory footprint, resource-limit behavior, and the reliability of proof and replay artifacts.

### Executive assessment

The highest-value resource issue is repeated full-model encoding. Property Directed Reachability (PDR) already constructs a property dependency cone for search, but its earlier certificate path recreated proof obligations against the complete model. Bounded Model Checking (BMC) stored a name-keyed map of signal values for every frame, which repeated string keys, tree nodes, vector headers, allocator metadata and retained values needed only for trace decoding. These costs scale with design size and trace depth. Resource-limit visibility also needs improvement: the run record showed the effective private-memory ceiling and physical reserve but did not explain the host-derived ceiling or the explicit user limit.

The review's `pending=1074831494` diagnostic must not be treated as evidence of a single 1 GiB allocation. In the current SAT solver, the memory callback can receive a preflight estimate composed of variable-indexed search arrays and per-clause watch storage; other call sites pass proposed arena capacity. This identifies a projected budget charge, not an allocator trace. The next profiling pass should correlate this estimate with process peak memory and allocator/OS profiling on the same host before choosing which structure to redesign.

The recommended order is to reduce avoidable encoding and storage first, preserve the current adaptive memory guard, and then add benchmark-driven policy tuning. Increasing a limit alone is not a resource optimization: it can make a run less predictable on a busy host and does not reduce solver work.

### Review findings and implementation plan

| Priority | Finding | Planned change | Safety constraint | Status |
| --- | --- | --- | --- | --- |
| P0 | PDR certificate generation can duplicate work over unrelated model state. | Generate schema-3 invariant obligations from the same dependency-closed property cone used by search; preserve original state-bit positions and the full prepared-model identity. Keep schema-1/2 verification compatible. | The standalone verifier must rebuild and validate the cone, then check every DRAT obligation. Never trust a certificate-provided cone. | Implemented in `prototype/source/sat/pdr.cpp`; runtime qualification remains open. |
| P0 | The reported event-mask command only exposes the cap in stderr; its JSON omits that the requested memory ceiling was reduced. | Report configured, host-derived, effective, baseline, and startup-available memory plus the formulas in product `run_configuration` and development event `resource_limits`; include these fields on `RESOURCE_LIMIT` results. | Keep the adaptive host cap and physical reserve. Do not treat a user ceiling as permission to consume unavailable host memory. | Implemented in `prototype/source/source_manager/platform_support.*` and `source_manager/main.cpp`; earlier build evidence predates the current resource changes, so current linking and runtime qualification remain open. |
| P1 | BMC stores each frame's literals in the bit-blaster signal map and duplicates them in a second frame map/storage structure. | Make the bit-blaster signal map the single owner of each frame's signal literals and expose a non-owning `FrameSignals` view for properties and trace decoding. Keep the existing stable signal index for direct name-to-index validation. Add property-cone slicing separately after trace decoding and bundle identity can represent a projected query safely. | Preserve exact literals, initialization, assumptions, property sampling, trace ordering, full source/model hashes, and replay values. Keep full-model fallback for unsupported or uncertified slicing cases. | Single-owner signal cache and non-owning frame view implemented; compile/runtime and memory qualification are open. Property-cone slicing planned. |
| P1 | Large BMC CNFs allocate a `std::vector` header for every watched literal even when that overhead dominates memory. | Select compact watch heads and indices automatically when the estimated header saving reaches 1 MiB or the base formula has at least 65,536 clauses. | Keep the ordinary path for smaller formulas; the choice changes storage only and must preserve clause order, watch invariants, solver outcomes, and proof logging. | Implemented in `prototype/source/sat/sat_solver.cpp`; an earlier build exists, but current linking, runtime and memory qualification remain open. |
| P1 | Frame-unrolled BMC CNF can grow beyond regular vector capacity estimates before SAT search, even at shallow depth. | Enable paged compact SAT clause storage from five or more transitions, based on the depth-5/7 resource failures. Keep bounded frame aliasing at eight or more transitions, separately, so the lower clause-storage threshold changes clause container representation without changing signal/frame encoding. Topologically order combinational equations whenever frame aliasing is selected. | Preserve exact BMC semantics and replay. Keep induction proof generation, proof verification, and explicit transition-CNF export on canonical variable/clause ordering. Reject combinational cycles before aliasing. | Clause storage and frame aliasing now use separate thresholds in `prototype/source/source_manager/main.cpp`; the new threshold policy is not yet rebuilt or runtime-qualified. |
| P1 | BMC retains solver assignment and encoder frame/cache storage during replay and evidence publication. | Release the assignment and frame/bit-blaster storage once the result no longer needs them; retain only the decoded trace needed by replay and export. Continue profiling for lazy trace materialization and earlier per-frame cache release. | Decode every requested signal and verify it is assigned before releasing source storage; preserve solver CNF until optional bundle DIMACS publication. | Implemented and syntax-checked in `prototype/source/source_manager/main.cpp` and `prototype/source/sat/transition_encoder.*`; full build/runtime qualification remains open. |
| P1 | `Solver::add_clause` copied every input clause into a normalization buffer, including vectors explicitly passed with `std::move`. | Add `const&` and `&&` overloads so lvalue preflight happens before its copy and rvalue callers transfer the existing buffer into normalization. | Keep memory preflight before any allocation, and preserve sorting, duplicate removal, tautology handling, empty-clause behavior, and stored clause order. | Implemented; C++17 syntax checks pass for `sat_solver.cpp`, `transition_encoder.cpp`, and `pdr.cpp`; full-build, solver-regression, and workload qualification remain open. |
| P1 | Run records expose enforced private-memory limits but not the process resident-memory high-water mark needed for same-host resource comparisons. | Add an OS-native peak resident-memory metric and a validity flag to product and development run metadata. | Label the metric as resident memory (not the private-commit enforcement counter); preserve cross-platform units as bytes and report unavailable measurements explicitly. | Implemented in `platform_support.cpp` and both `main.cpp` run-record paths. A full Windows development build and event-command JSON run now verify the symbol and measured field; native Linux/macOS build and runtime checks remain open. |
| P1 | The per-frame bit-blaster signal map duplicated by the trace frame map was not fully represented in the memory preflight estimate. | Estimate each frame's signal literal vectors, names, ordered-map nodes and container metadata with checked arithmetic, then invoke the solver memory guard before frame construction. | Do not double-count a second frame-value copy; keep the estimate conservative and do not allocate first and check afterward. | Preflight now covers the single owning signal map and frame metadata; compile/runtime threshold behavior remains open. |
| P1 | Transition validation builds a second signal-name hash map and three more string-keyed sets for initial values and drivers, duplicating hash nodes and signal-name keys; property checks also linearly rescan all signals for each reference. | Reuse the encoder's `string_view` signal index for validation and property checks, and store initial/comb/next-state flags in one byte per signal. Preflight the index estimate and flag vector before allocation. | Keep string views backed by the immutable T-IR module for the encoder lifetime; preserve duplicate/reference/driver diagnostics and reject malformed signals before using the index. | Implemented; `transition_encoder.cpp` passes a C++17 syntax-only compile. Runtime checks and memory/time profiling remain open. |
| P1 | Compact-frame encoding rebuilds string-owning target lists for every signal in every frame. | Mark combinational and next-state targets once in a byte vector indexed by the signal roster. | Preserve aliasing conditions exactly; run dependency ordering before aliasing in any profile. | Target classification uses the indexed vector; frame signal values have one owner. C++17 syntax checks pass; SAT/replay qualification remains open. |
| P1 | The supplied event-mask project has no `event_cnf` option, so `TirBitBlaster` runs with `compact=false`; AND/XOR/MUX simplification and bounded gate-reuse caches are disabled for its frame-unrolled BMC. | Benchmark an event-profile bounded gate-reuse mode with an explicit cache budget and preflight. Compare generated variables/clauses, cache bytes, peak resident memory, runtime, and replay against the current uncached encoding on the exact nine-frame reproducer. | Do not enable by default until measured total peak memory improves; ensure cache-cap fallback preserves semantics and avoid retaining gate caches beyond their final consumer. | Source-supported optimization candidate; not implemented pending baseline/build qualification. |
| P1 | Combinational topological sorting used for canonical encoding or compact frame aliasing allocated a string-keyed driver map, one tree set per equation, and a vector-of-vectors reverse graph. | Index drivers by signal ID; deduplicate during collection with one byte of per-equation marks, and construct reverse edges in a compact CSR-style offsets+edge vector. Preflight fixed graph arrays, bounded dependency scratch, and edge storage with checked arithmetic. | A second expression walk trades some CPU for lower peak graph memory. Sorted dependency IDs and ascending equation traversal preserve the old deterministic ready-queue behavior; preserve cycle detection. Skip graph allocations when there are no combinational equations. | Implemented; current syntax checks pass. Ordering, cycle diagnostics, SAT equivalence, and measured impact remain open. |
| P1 | Compact SAT search stores each variable's reason-clause ID in `size_t`, despite compact watch mode limiting clause IDs to below `2^31`. | Store reason IDs as 32-bit values when compact watch lists are active; preserve the wide `size_t` representation for the noncompact solver path. Charge the selected representation in the SAT memory preflight. | Reserve `UINT32_MAX` as the no-reason sentinel and reject any compact reason index beyond the existing watch-list ceiling. Preserve conflict analysis and learned-clause behavior. | Implemented in `prototype/source/sat/sat_solver.cpp`; rebuild and solver/proof regressions remain required. |
| P2 | Parallel batch admission reserved `(active_workers + 1) * worker_limit` against current free memory at every launch. Current free memory already reflects active workers' allocations, so the formula could charge their used memory and full caps again and reject work too early. | Reserve one full cap for the prospective worker; let each active worker's adaptive `MemoryBudget` guard constrain future growth. | Preserve each child's hard/private memory cap, host reserve checks, cancellation, and checkpoint semantics; reject a MiB-to-byte reservation that would overflow. | Implemented in `main.cpp`; the development-profile C++17 syntax check passes. Stress evidence for mixed-size jobs and host-pressure behavior remains open. |
| P1 | The SAT assignment (one byte per variable) remains allocated while a decoded witness is replayed and published; UNSAT/UNKNOWN results also retain the unused assignment vector. | Release the assignment immediately for non-SAT results, or immediately after a SAT assignment has been decoded into the replay trace. | Decode every frame and complete unassigned-bit checks before release; replay continues against the copied decoded trace. | Implemented in `prototype/source/source_manager/main.cpp`; compile/runtime qualification remains open. |
| P1 | The base CNF and retained learned clauses remain allocated after the final BMC query, even when the caller will not publish a CNF bundle. | Capture query statistics, then release solver clause storage as soon as the final query and any requested DIMACS export are complete. | Never release before `write_dimacs`; preserve saved variable/clause statistics and witness data. | Implemented in product BMC and event-mask witness paths; syntax-checked in `main.cpp`, `sat_solver.cpp`, and `transition_encoder.cpp`; full build/runtime qualification remains open. |
| P1 | Compact clause storage has one 64-bit location entry per clause, even though page offsets fit in 16 bits. | Store each page index as 32 bits and each in-page offset as 16 bits, while preserving clause order and contiguous page storage. | Enforce the 64 KiB logical page boundary independently of allocator-provided vector capacity; oversized clauses occupy their own page and therefore start at offset zero. Preserve temporary-clause rollback and DIMACS traversal. | Implemented in `prototype/source/sat/sat_solver.*`; logical page-boundary correction has not yet been compiled or runtime-qualified. |
| P1 | Batch proof jobs can multiply solver and model memory. | The scheduler already re-reads available physical memory before each worker launch and enforces a per-worker memory quota. Improve it by using recent per-job peak measurements and a coordinator allowance to choose concurrency, while retaining a conservative fallback for unseen jobs. | A rejected or queued job must remain distinguishable from an inconclusive proof; do not change proof semantics or worker isolation. | Dynamic availability admission exists. Peak-informed worker sizing and coordinator-inclusive reservation remain planned. |
| P2 | Large proof artifacts can add disk pressure even when RAM is bounded. | Inventory temporary CNF, DRAT, replay, and waveform lifetimes. Add bounded scratch usage and cleanup only for uncommitted temporary files; preserve published evidence and user traces. | Never delete completed bundles, certificates, or debug traces. Keep atomic publication and recovery semantics. | Planned. |
| P2 | Host memory measurements may differ under containers and constrained Linux environments. | On Linux, cap host `MemAvailable` by remaining finite cgroup v2 memory limits from the current cgroup through its mounted ancestors; expose the measurement source in run records. Fall back to host measurement if cgroup metadata or limits are unavailable. | A measured zero remaining quota must remain distinct from an unavailable measurement. | Implemented in `prototype/source/source_manager/platform_support.cpp` and recorded in product/event JSON; Linux compilation/runtime qualification pending. |

### Completed changes in this working update

1. PDR schema-3 certificate obligations now use the validated property cone and retain original bit positions. The verifier reconstructs the cone; legacy schema-1/2 certificates continue through the legacy full-model path.
2. Memory-budget telemetry now separates the effective private limit from the configured ceiling, host-derived ceiling, process baseline, startup available memory, and physical reserve. Product run configurations and development event JSON report these values and the cap formulas, including resource-limited results.
3. BMC frame storage no longer duplicates a signal-name string and tree node for each signal in each frame. It uses a stable signal index and one value vector per declared signal; trace decoding enumerates the same signal values without changing SAT literal assignment.
4. The SAT solver selects compact watch storage automatically for large CNFs, based on estimated per-variable header savings and clause count, even when a short bounded run did not request the long-window compact mode.
5. BMC uses paged compact clause storage from eight transitions onward. Bounded queries at that threshold also enable existing frame aliasing for canonical compact encodings, avoiding separate Tseitin variables and equality clauses for combinational values and deterministic successor state. Proof paths and explicit CNF export remain unchanged.
6. The User Guide now describes the memory run-configuration fields and explains that explicit limits are further constrained by the adaptive host policy.
7. Linux available-memory estimation now considers finite cgroup v2 quotas at the current cgroup and its ancestors, and JSON records whether the estimate came from host memory, cgroup memory, or both. The Ubuntu x86-64 product test now verifies host-only estimation, a finite service quota and a stricter ancestor quota. See [portable command-line regression and enum array patterns](#portable-command-line-regression-and-enum-array-patterns).
8. The source-manager memory documentation now clarifies that `pending` is a preflight/additional-memory estimate, not necessarily one allocation, and lists the platform-specific process-memory counters. This corrects an overinterpretation in the supplied issue report and defines what the profiling evidence must show.
9. Transition and property validation now reuse the encoder's stable name index instead of rebuilding a signal-to-pointer map or rescanning all signals per property reference. Initial-value and driver uniqueness use a compact per-signal byte of flags instead of three string-owning hash sets. The translation unit passes C++17 syntax-only compilation; runtime behavior and measured impact remain open.
10. The 8-transition bounded threshold now enables frame aliasing as well as the compact clause arena for non-canonical profiles, including the supplied event-mask repro. When aliasing is selected, combinational equations are topologically ordered first; induction proofs and explicit CNF export remain on the canonical path. For the supplied 9-frame issue reproducer (8 transitions), this targets both SAT storage overhead and extra variables/equality clauses from frame materialization. The updated encoder passes a C++17 syntax-only check; the >2 GiB reproducer was not run because host RAM is constrained and has not been benchmarked.
11. Product BMC now releases the SAT assignment for non-SAT outcomes and drops it immediately after a SAT witness is fully decoded. Event-mask bounded checking drops the assignment after all witness frames are decoded. This bounds the overlap between the large assignment vector and trace/replay/bundle data; the maximum saving is proportional to the solver variable count (one byte per variable), and must be confirmed by profiling.
12. Product BMC and event-mask witness handling now explicitly release the encoder's frame values, bit-blaster caches, and signal-index map after full trace decoding (or immediately for non-witness BMC outcomes). The SAT clause arena remains available until bundle CNF publication and statistics are complete.
13. The solver now exposes explicit clause-storage release. Product BMC snapshots variable/clause counts, then frees the base CNF and retained learned clauses immediately when no bundle needs DIMACS, or after the bundle writes that query. Event-mask witness checking frees the solver CNF after trace decode. This reduces the overlap of SAT data with replay and publication buffers.
14. Compact SAT clause locations now use separate 32-bit page IDs and 16-bit offsets, reducing location metadata payload from eight to six bytes per clause. Oversized clauses begin on their own page; temporary-clause rollback restores both location streams and page tails. The page-admission test uses the logical 64 KiB limit rather than `vector::capacity()`, because allocator over-allocation must not permit an unrepresentable 16-bit clause start offset. The latest `sat_solver.cpp` syntax check passes; runtime/benchmark qualification remains open.
15. `Solver::add_clause` now has `const&` and `&&` overloads. The lvalue path executes the memory preflight before copying; the rvalue path executes the same preflight before transferring the existing buffer into normalization. This preserves resource-guard ordering while removing an extra clause-sized copy for temporary or consumed vectors. C++17 syntax-only compilation passes for `sat_solver.cpp`, `transition_encoder.cpp`, and `pdr.cpp`, covering the implementation and major clause-producing call sites. Full build, solver result equivalence, and measured resource impact still require qualification.
16. Product and development run metadata now add `process_peak_resident_memory_bytes` plus `process_peak_resident_memory_measured`. The metric is the entire process high-water resident set, including source loading; Windows uses `PeakWorkingSetSize`, while Linux and macOS use `ru_maxrss` converted from their platform-specific native units. It is distinct from the process-private counter used for enforcement. A full Windows development build and `dev-check-events` run confirmed that the exported function links and the JSON marks its measurement as available; non-Windows compilation and runtime output checks remain open.
17. Before reserving BMC transition frames, the encoder uses checked arithmetic to estimate the per-frame signal-map payload and metadata, then invokes the SAT solver's memory preflight callback. The estimate now covers the single owning signal map described in item 20. Resource-limit behavior and estimate accuracy need runtime qualification.
18. Compact-frame selection marks combinational and next-state targets in a byte vector indexed by the signal roster, replacing string-owning target sets. Frame signal access now resolves through the bit-blaster's ordered map, which is also the authoritative literal owner. Target classification, ordering, and SAT/replay equivalence remain to be compiled and qualified.
19. Canonical combinational dependency sorting now indexes drivers by signal ID, deduplicates each dependency immediately using one byte of per-equation marks, and stores reverse edges in compact offsets+edge arrays rather than one vector per equation. Scratch storage is bounded by equation count rather than repeated signal references. The expression tree is walked twice to avoid retaining intermediate dependency sets; fixed graph arrays, bounded scratch, and exact edge storage are preflighted separately. Empty combinational graphs skip graph allocations. Syntax, runtime equivalence, cycle diagnostics, and measured impact remain open for this CSR revision.
20. A deeper ownership review found that every frame already held its signal literals inside `TirBitBlaster::signal_variables_`; copying those values into `FrameSignals` created a second complete set of literal vectors. The frame abstraction now refers to that ordered map instead of owning values, and `encode_signal` returns a reference so initial signal setup does not create a temporary copy. First use of a signal reserves its declared width once (after preflight), avoiding geometric vector growth and spare capacity. This supersedes the intermediate flat-frame implementation. Frame storage now consists only of small non-owning view objects; preflight estimates the single owning per-frame signal map, its literal payload, names, conservative node/allocation overhead and frame metadata with checked arithmetic. Runtime correctness, compile, memory and replay qualification remain open.
21. The issue-5 event-mask manifest selects the development profile without an `event_cnf` setting. `main.cpp` passes `compact = !module.cnf_encoding.empty()` to each bit-blaster, so this exact workload disables gate simplification/reuse in `make_and`, `make_xor_gate` and `make_mux`, while each uncached occurrence can add SAT variables and clauses. This is a high-value but nontrivial tradeoff: bounded caches may themselves consume memory, and clearing them too early can duplicate property gates. Next compare a cache-enabled event BMC build with the current encoding on the issue-5 nine-frame reproducer, capturing counts, cache footprint, peak resident memory, runtime and independently replayed results before changing the default.

### Resource policy to carry into the next implementation pass

Treat resource availability as a changing budget, not a machine-RAM constant. At each scheduling point, derive usable memory from the minimum of host availability and all applicable container limits, subtract the configured safety reserve and coordinator estimate, then admit workers only within the remainder. Use completed jobs' measured peaks as estimates for repeated job classes; for a new class, use the declared per-job cap and start conservatively. If measured peaks exceed estimates, lower future concurrency immediately. Do not terminate an already-running proof solely because the estimate changed; its own memory guard remains authoritative.

Parallel batch admission now reserves one full worker cap for a prospective child; current host/cgroup availability already reflects the memory committed by active children. Active workers retain their own `MemoryBudget` checks to stop further growth when the dynamic physical reserve is reached. The next evaluation should compare sequential execution, the prior formula, and this policy on mixed small/large jobs, recording throughput, worker peak memory, and any `RESOURCE_LIMIT` outcomes under both idle and constrained host memory. If this permits too many workers to approach their individual caps simultaneously, add per-worker current-memory accounting and reserve only each active worker's remaining headroom.

For an individual proof, reduce peak memory before increasing caps: avoid duplicate per-frame state, discard encoding caches only after their last consumer, use compact SAT storage when it saves memory, and keep trace materialization to the witness needed for replay. Any lazy trace or cone slicing change must preserve the full model identity and independently replay the resulting witness. For disk pressure, track temporary CNF/proof scratch separately from published bundles and clean only uncommitted scratch after an atomic completion marker is durable.

### Required qualification before release

The current source changes remain unqualified for release. An initial Windows development link exposed that `process_peak_resident_memory_bytes` was declared public but defined only in the anonymous namespace. The implementation now has an exported wrapper, and the complete Windows development build succeeded with build ID `11887299f25815a28d140d9d6e9284a8b5cec5efcbc59f67d0c5ad8752010ac4` (GCC 16.2.0; development memory and event-mask profiles). The binary's `--version` output matched that ID. It completed the supplied command `dev-check-events channel.q3a --property a_pwm --output-dir run-compact --frames 9 --timeout-ms 120000 --memory-mib 8192`, returning `RESOURCE_LIMIT` at `bounded_encode`. At startup the host exposed 1,008,078,848 bytes; the adaptive host private limit was 506,001,408 bytes. The tool reported private usage 506,134,528 bytes, pending 12 bytes, peak resident memory 503,484,416 bytes, and `process_peak_resident_memory_measured=true`. This confirms the adaptive cap and telemetry under current host pressure, but it does not exercise a completed 9-frame solve or demonstrate compact-alias memory savings. Earlier full-build attempts were stopped after available memory fell from 1.69 GiB to 0.26 GiB. Ten sequential C++17 syntax-only checks with all development-profile macros also passed for `sat_solver.cpp`, `tir_bit_blaster.cpp`, `transition_encoder.cpp`, `event_window.cpp`, `pdr.cpp`, `memory_proof.cpp`, `equivalence.cpp`, `platform_support.cpp`, `main.cpp`, and `state_transition_test.cpp`; these checks do not validate SAT equivalence, proof checking, or replay. `git diff --check` passes after normalizing trailing line-ending whitespace on flagged changed lines. Native Linux/macOS builds, repository regressions, successful replay, and same-host before/after memory and runtime comparisons remain open. No quantitative performance improvement is claimed, and the installed Q3AFORMAL package was not overwritten.

#### Event-mask depth sweep on the Windows host

The following runs used the same build (`11887299f25815a28d140d9d6e9284a8b5cec5efcbc59f67d0c5ad8752010ac4`), same issue-5 manifest/source hashes, property `a_pwm`, `--memory-mib 8192`, and 60-second timeout. `--frames N` is the command option; frames 8 and 9 select compact frame aliasing at the configured eight-transition threshold. `Peak RSS` is the tool-reported resident high-water mark.

| `--frames` | Result / stage | Available RAM at start | Effective private limit | Peak RSS | Elapsed / note |
| ---: | --- | ---: | ---: | ---: | --- |
| 1 | `BOUNDED_COMPLETE` | 1,646,452,736 B | 825,167,872 B | 247,910,400 B | 26.4 s |
| 3 | `TIMEOUT` / `bounded_search` | 1,628,917,760 B | 816,392,192 B | 565,309,440 B | 60 s limit |
| 5 | `RESOURCE_LIMIT` / `bounded_encode` | 1,419,030,528 B | 711,452,672 B | 456,568,832 B | pending reservation 268,435,456 B |
| 7 | `RESOURCE_LIMIT` / `bounded_encode` | 1,062,346,752 B | 533,118,976 B | 321,576,960 B | pending reservation 268,435,456 B |
| 8 | `RESOURCE_LIMIT` / `bounded_encode` | 921,255,936 B | 462,569,472 B | 460,365,824 B | alias path active; reached current cap |
| 9 | `RESOURCE_LIMIT` / `bounded_encode` | 1,008,078,848 B | 506,001,408 B | 503,484,416 B | alias path active; pending 12 B |

Available RAM and therefore the adaptive private limit changed between invocations. These runs identify stages and measured peaks, but they are not a controlled depth-scaling or aliasing comparison. In particular, the 8/9-transition runs did not complete encoding, so no SAT-equivalence, replay, or memory-saving conclusion can be drawn from them. Rerun paired aliased/unaliased builds on the same host when startup free RAM and effective caps can be held comparable.

Current continuation note: the frame cache has one literal owner per frame, exact-width reservation avoids vector growth slack, and preflight includes its signal map and metadata. New evidence from a later depth-5 run on the same development build reached `bounded_search` and returned `RESOURCE_LIMIT` with `pending=401405624` bytes, an effective private limit of 883378176 bytes, and peak RSS 536932352 bytes; available RAM at start was 1762865152 bytes. This differs from the earlier depth-5 table entry, which stopped at `bounded_encode` with a 268435456-byte pending reservation under a lower host cap. Neither pending value is an allocator trace. The source shows compact paged clauses were selected only at depth 8, while depth 5/7 used geometric vector growth. The policy now selects compact clause storage at depth 5 while retaining frame aliasing at depth 8; this is a targeted hypothesis to reduce clause-arena growth and peak-copy overhead, not a proven improvement. Compact SAT search now stores reason-clause IDs in 32 bits when the existing compact watch-list limit guarantees they fit, reducing the per-variable preflight estimate by four bytes; the noncompact path retains `size_t`. This source change is syntax-checked but not rebuilt or regression-qualified, so no measured memory saving is claimed. The 401 MB SAT-search preflight remains a separate capacity concern and may still stop the same query. Rebuild and rerun paired depth-5/7 measurements before claiming resource improvement. Available RAM was 1.47 GiB immediately before a development build attempt; GCC then failed to write temporary assembly because the Codex temporary volume reported `No space left on device`. That candidate build did not complete. The previous baseline executable was kept in a separate directory. The terminal later returned; inspection found no candidate executable, only the generated build-info header, which was removed. A later check found 8.82 GiB free on C:, but available RAM was only 0.65 GiB at 95% load; the candidate executable remained absent, so no rebuild was attempted. G: denied access. Runtime qualification, compact-alias effect, SAT result, and replay remain unverified. `git diff --check` and the untracked report's trailing-whitespace check passed before the failed build attempt.

Before release, run the repository regression suite and relevant PDR certificate compatibility checks on the final build. For the BMC storage refactor, add equivalence checks comparing old and new encodings on the frozen corpus, then verify witness replay, waveform export, assumptions, history guards, cover goals, and full-model identity. For batch admission, run `test_product_batch.ps1`, `test_parallel_batch.ps1`, and `test_batch_checkpoint.ps1`, then compare the old and new admission formulas on the same mixed small/large job plan under idle and constrained memory. Record throughput, peak worker memory, timeout/resource-limit outcomes, and host availability. Record peak process memory and wall time on the same host and workload before making any improvement claim.

Continuation recheck on 2026-11-30: Windows `GlobalMemoryStatusEx` reported 1.27 GiB available of 15.23 GiB (91% in use); C: had 8.78 GiB free, the candidate executable was absent, and the baseline executable remained present. This is below the 2 GiB headroom chosen for a full build, so no build or benchmark was started. CIM and the Windows `\Memory\Available MBytes` performance counter were unavailable in this managed session; the direct Win32 memory API provided the current host reading.

Subsequent continuation: available RAM briefly rose to 2.50 GiB and a separate candidate development build was started. During compilation, available RAM fell to 0.53 GiB; after about 50 seconds no compiler process or compiler output was observable, and the candidate directory contained only the generated build-info header. The build was interrupted to avoid continued pressure; no candidate executable was produced and the baseline remained untouched. C++17 `-fsyntax-only` compilation of the changed `sat_solver.cpp` passed. The source-level SAT CDCL regression `prototype/tests/test_sat_cdcl.ps1` also passed against the current `sat_solver.cpp`: it ran 1,800 formulas / 5,400 queries in both ordinary and compact storage paths, checked 1,233 DRAT proofs in each path, and passed the 30-variable UNSAT / 36-variable SAT pigeonhole cases. `git diff --check` passed. Host RAM varied during these checks: 1.45 GiB was available after the regression, falling to 0.86 GiB at the latest reading, below the full-build headroom threshold. This qualifies the SAT solver storage changes at unit level only; the full executable, broader resource changes, depth-5/7 BMC runs, replay, and same-host memory comparison remain unverified.

### Decision gates

- **Gate R1 — PDR cone:** confirm new schema-3 certificates are independently checked and schemas 1/2 remain readable.
- **Gate R2 — memory policy:** confirm configured/effective reporting matches the actual enforcement under host pressure and explicit limits.
- **Gate R3 — BMC compact frames:** approve only after the indexed representation produces identical SAT outcomes and replay artifacts on the regression corpus.
- **Gate R4 — resource claims:** publish only measured peak-memory and runtime comparisons with build ID, source hashes, host profile, workload, and command-line limits.
- **Gate R5 — parallel admission:** show that the new scheduler starts useful work earlier without violating per-worker memory limits, host reserve, cancellation, checkpoint, or result-order behavior.
- **Gate R6 — frame-cache preflight:** under a deliberately low memory ceiling, verify an oversized per-frame signal-map estimate returns the documented resource-limit status before frame construction; with sufficient memory, confirm SAT results and replay remain unchanged.
- **Gate R7 — shared transition index:** compile and run existing transition/property validation regressions, compare diagnostics and result statuses against the baseline corpus, then profile peak memory and property-validation time on models with increasing signal/reference counts.
- **Gate R8 — compact target flags and event-profile aliasing:** compare bounded SAT outcomes, variable/clause counts, replay traces, and peak memory with frame aliasing enabled and disabled for canonical encodings and the event-mask synthesis profile, including the 8-transition threshold and reset/state boundaries.
- **Gate R9 — dependency ordering:** compare equation order, cycle rejection, and generated SAT outcomes with the baseline across repeated dependencies, self-references, independent equations, and noncanonical event-mask equations; profile peak temporary memory and encoding time.

### References

- [`prototype/source/sat/pdr.cpp`](../prototype/source/sat/pdr.cpp)
- [`prototype/source/sat/transition_encoder.cpp`](../prototype/source/sat/transition_encoder.cpp)
- [`prototype/source/source_manager/platform_support.cpp`](../prototype/source/source_manager/platform_support.cpp)
- [`USER_GUIDE.md`](../USER_GUIDE.md)

### Latest targeted qualification — 2026-12-01

This addendum supersedes earlier statements in this plan that said the current PDR cone and memory-limit changes had not been linked or runtime-checked. A fresh Windows development build with memory, event-mask, sampled-values, liveness, and four-state profiles was built from the current source.

- PDR history guards are now retained only when reachable from the selected property or assumptions. Independent cone validation rejects omitted relevant guards and retained unrelated guards.
- PDR certificate checking accepts CNFs above the standalone checker's conservative variable/clause ceilings only at the PDR call site, where `MemoryBudget` checks the projected checker allocations before allocation. The full channel `a_force` case returned `PROVEN`; all three DRAT obligations returned `PROOF_REVALIDATED`. Peak process resident memory was approximately 457 MiB with `--memory-mib 2048`.
- The reduced 2-bit `ch_w2` case also returned `PROVEN` and `PROOF_REVALIDATED`.
- Seven targeted regression scripts passed: hierarchical inline reference, bound checker, explicit-range array part-select, wildcard port, manifest initial-state value, source-root allowlist/include, and reordered development-event options.
- Historical status at the time of this addendum: reset-rooted cover PDR timed out. This is superseded by the 2026-12-01 exact-manifest `c_fix2` proof recorded below; the eight-transition `c_rst1` bounded run still records an earlier 1.17 GiB peak and is not a resource improvement claim.
- The high-memory benchmark and full benchmark suite remain intentionally skipped. No general BMC memory improvement is claimed.

See [ISSUE_REPORT_FIX_STATUS_2026-11-30.md](#finding-status-and-r151-closeout) for the full finding-by-finding status and remaining work.

#### Reset-rooted cover search continuation — 2026-12-01

The development `dev-prove-events` path now performs a bounded cover seed query through at most four transitions before PDR. A replay-validated witness returns `COVERED`; a bounded miss is not treated as unreachable and falls through to PDR. If the seed query is denied by the adaptive memory budget or allocation failure, its temporary state is released and PDR is still attempted. Failures after a witness has been found, including trace publication failures, are not swallowed.

On the supplied timer-channel reproducer, `c_rst1` with `--max-depth 4 --timeout-ms 30000 --memory-mib 2048` returned `COVERED` at global step 4, with `witness_revalidated=true`; reopening the evidence with `dev-verify-events` returned `REVALIDATED`. Peak resident memory for the proof command was 703,533,056 bytes. A low-memory run (`--memory-mib 512`, `--max-depth 1`) passed through the seed resource stop to PDR and returned `TIMEOUT` at `pdr_search`, rather than claiming `UNREACHABLE`. The earlier depth-2 `c_fix2` timeout is superseded by the final original-manifest depth-4 proof and DRAT revalidation in `prototype/tests/recheck-q3a04/fix2-auto-compact-v1-final/`.

This reduces the common reachable reset-cover path's search effort. It does not fix PDR's inability to prove the supplied unreachable cover. The benchmark suite remains intentionally unrun.

#### Issue-5 exact-query follow-up — 2026-12-01


#### Long-window event BMC default policy — 2026-12-01

The source manager now selects `compact-v6` automatically for event-mask bounded queries with at least five transitions when the project manifest leaves `event_cnf` unspecified. A manifest selection remains authoritative. The result JSON includes the selected encoding because the choice is written into the transition model before CNF generation. This policy targets repeated gate construction, alongside compact SAT clause storage and the existing frame-aliasing threshold.

The policy passed a C++17 syntax check and was linked into separate all-development candidate R1, build ID `cf6f2f1fbf7b50d4b2c76cd80aea4e39a936b9713977a3d3570b1f3bbeb57639`. It was verified on an original-manifest five-transition `a_force` query: the run returned `BOUNDED_COMPLETE` and recorded `cnf_encoding=compact-v6`. This checks automatic option selection, not the nine-frame resource finding.

A continuation recheck later on 2026-12-01 measured only 0.13 GiB available physical RAM (99% memory load). The host had less than the tool's 512 MiB physical-memory reserve, so neither a full build nor a long BMC reproduction was started. This is an environment limit, not a Q3AFORMAL run result.

#### Exact nine-transition retry — 2026-12-01

With a later startup reading of 1,866,993,664 bytes available, build `4134f7a33d000e79d6c3ac4f01e1e627cc4cf486cf4c5215751d09c800be1f4b` ran the exact `a_pwm` property for nine frames using the explicit `compact-v6` manifest, 120-second timeout, and 1 GiB configured private-memory cap. It returned `RESOURCE_LIMIT` at `bounded_search` because Windows availability fell to 466,239,488 bytes, 508,928 bytes below the dynamic reserve of 466,748,416 bytes. Effective private limit was 935,438,336 bytes; peak resident memory was 125,698,048 bytes. This demonstrates the adaptive physical-memory stop and does not indicate a 1 GiB process allocation. The SAT query did not conclude and no trace was produced. Exact output is preserved in `prototype/tests/recheck-q3a05/`.

This attempt used the intended `compact-v6` encoding explicitly. It did not complete the SAT query and therefore did not qualify the encoding for the high-memory workload. Q3A-05 remains open. The benchmark suite remains skipped.

#### SAT restart follow-up — 2026-12-01

To address the `a_pwm` query's 120-second SAT-search timeout, event-window classification now accepts SAT solver limits, including deterministic restarts. The source manager enables restarts for event-mask bounded queries of at least five transitions; shorter queries preserve the existing solver configuration. The change is confined to the event-window solving path. `test_sat_cdcl.ps1` passed (5,400 queries per storage path and 1,233 DRAT proof checks per path), and candidate R2 (`8f915544ab238337c586e37b71715d7ffb1f62ec442e6083d0a2e7abe83fd73b`) passed the seven targeted review regressions and the broad review regression script.

The exact nine-transition `a_pwm` run with automatic `compact-v6`, restarts, a 120-second timeout and an 8 GiB configured limit returned `RESOURCE_LIMIT` at `bounded_search` because host availability reached 535,646,208 bytes, just below its 536,870,912-byte reserve. The run began with 2,517,536,768 bytes available; effective private limit was 1,260,709,888 bytes, while peak RSS was 178,905,088 bytes. No SAT result or trace was produced. This confirms the safety guard but does not establish that restarts reduce the query's resource needs. Evidence is in `prototype/tests/recheck-q3a05/a-pwm-auto-compact-v6-f9-restarts.json`.

Candidate R1, without restarts, also failed to conclude the same nine-transition query within 120 seconds; peak RSS was 133,828,608 bytes. Thus the current improvement attempts have not closed the performance or high-BMC-memory finding. Retain the policy only as an explicitly qualified long-window default pending a conclusive exact-case result; make no memory-saving claim. The full benchmark suite remains skipped.

The same continuation closed Q3A-04: the exact no-reset `channel.q3a` manifest produced `UNREACHABLE` for `c_fix2` with automatically selected `compact-v1`; independent DRAT revalidation passed initiation, consecution, and safety obligations. Evidence is in `prototype/tests/recheck-q3a04/fix2-auto-compact-v1-final/`.

## Source and package footprint measurements

*Original record `Q3AFORMAL_COMPACTION_BASELINE_2026-12-01.md`. Original title: Q3AFORMAL compaction baseline.*

Baseline source is commit `445cd6639aa5f24845bf138821e1d12c63349a45` with the local review fixes through the R15 development build. The package baseline uses the Windows R17 installation with source build ID `a0637da928eb9021da245e9102e860af14f998cacf06afb4d7950e284c5cf7a0`. The installed baseline and source baseline are separate measurements.

| Metric | Baseline | Maximum at 30% reduction | Measured strip-only result |
| --- | ---: | ---: | ---: |
| Nonblank C/C++ lines | 46,552 | 32,586 | No source changes |
| Installed Windows payload, bytes | 12,026,901 | 8,418,830 | 7,326,324 (39.08% less) |
| Comparable Windows ZIP, bytes | 3,629,557 | 2,540,689 | 3,042,879 (16.16% less) |

The source count contains 107 Git tracked C/C++ implementation and header files under `q3aformal/prototype/source` and `q3aformal/prototype/checker`, including comments and excluding blank lines. The physical line count is 49,262. Build outputs, test fixtures, scripts, documents and external dependencies are excluded. Future comparisons should use the same rule and count any new implementation files.

The ZIP comparison repackages the same R17 installed files in the same order with DEFLATE level 9. The strip-only variant removes debug and link symbols from both Windows executables and updates their manifest hashes. Both binaries report their versions after stripping. This experiment does not measure a new release or qualify the complete package.

The main source concentrations are lowering (11,454 lines), source management (9,512), evidence bundles (6,486), frontend (5,197) and SAT (4,970). Reaching the line target requires eliminating about 14,000 net lines. Start with shared parser and lowering routines, then consolidate evidence encoding and validation around shared schemas and typed data. Preserve the proof checks, command compatibility, GUI, and opt-in profiles. Count deletions only after equivalent behavior is verified.

The opt-in Windows `-Compact` build combines size optimization, symbol stripping, and unused-section elimination. Compare its package with the same payload roster and run focused CLI, proof replay, and GUI preparation checks before promoting it. Use the original Q12/Q13 designs and bounds for search measurements. Smaller packages do not establish more efficient SAT search.

The first consolidation shares the binary-operator precedence table across the parser, elaborator, and lowerer. R16 has 46,528 nonblank lines, a net reduction of 24 after the Q13 fallback change. The compact checker is 1,319,936 bytes and independently accepted the R14 induction base and step certificates.

The R16 compact source checker is 3,878,400 bytes. With the compact checker and unchanged package roster, its DEFLATE ZIP is 2,136,781 bytes (41.13% less than baseline), and the uncompressed payload is 5,313,197 bytes (55.82% less). The Windows package inventory and hash verifier accepted the ZIP. The Python installer installed it to a scratch prefix. The installed CLI proved the packaged `p_safe` example and independently revalidated its certificate, then returned `DEBUG_SESSION_VERIFIED` on the event witness. This qualifies the measured Windows candidate for those checks. Unix package size and full release regression are still unverified.

An LZMA ZIP of the same stripped Windows payload measured 2,307,206 bytes, 36.43% below the comparable DEFLATE baseline. Python's `install.py` verified the archive checksum, extracted it to a new workspace prefix, and executed the installed CLI's version command. .NET's ZIP reader rejected an LZMA entry. This format meets the archive target for the experimental Python path. The current .NET packaging and extraction path still requires a separate compatibility decision.

The R19 compact Windows candidate preserves the 18-file roster. Its DEFLATE ZIP is 2,142,671 bytes (40.97% below baseline), and its uncompressed payload is 5,327,534 bytes (55.70% below baseline). Inventory and hashes passed package verification. The Python installer installed this candidate to a scratch prefix, and the installed build proved the packaged `p_safe` example and revalidated its PDR certificate. It also reopened an R11 witness created with automatic compact-v6 and returned `DEBUG_SESSION_VERIFIED` for native debugger session preparation.

The R20 source consolidation shares packed signal metadata and child port association across both hierarchy lowerers. It removes 65 nonblank lines from the lowerer. The current tree measures 46,663 nonblank lines across the same 107 files, including three `.inc` implementation files. The net count is 111 lines above baseline after the new functionality, with 14,077 lines remaining to reach the target.

The R20 build produced identical transition-model output, exit status, and diagnostics on 32 hierarchy manifests (23 accepted and nine rejected). Seven focused regression scripts also passed. Its Windows ZIP is 2,142,291 bytes (40.98% below baseline), with an uncompressed payload of 5,326,510 bytes (55.71% below baseline). Inventory and hashes passed, and the scratch installation proved and revalidated the product PDR example.

R21 shares child output slice reservations and child signal registration. This removes 59 more nonblank lines from the lowerer, for a total of 124 across R20 and R21. Current source is 46,604 lines across the same 107 files. It is 52 lines above baseline, with 14,018 lines remaining to reach the target. All 32 hierarchy cases match R19 exactly, and the same seven focused regression scripts pass.

The R21 Windows ZIP measures 2,141,740 bytes (40.99% below baseline). Its unpacked payload measures 5,324,974 bytes (55.72% below baseline). The 18-file inventory, package checksums, scratch installation, product PDR example, three standalone DRAT checks, multi-clock certificate replay, and headless debugger session check passed. These results cover the Windows candidate.

R22 consolidates child port resolution, width validation, and output registration across both hierarchy lowerers. It removes 137 nonblank lines. Current source is 46,467 lines across the same 107 files, 85 below baseline, with 13,881 lines remaining to reach the target. All 191 product manifest runs match R21 on exit code, model output, and diagnostics, including 140 accepted and 51 rejected runs. All 19 selected hierarchy CLI cases and seven focused verification scripts pass. One hierarchy test now checks the asynchronous reset and clock on each private state signal that drives its child output alias.

The R22 Windows ZIP measures 2,142,719 bytes (40.96% below baseline). Its installed payload measures 5,326,510 bytes (55.71% below baseline). The package is 979 ZIP bytes larger than R21. The same 18-file inventory and package hashes passed verification. The scratch installation proved and revalidated the product PDR example and reopened the R19 multi-clock startup certificate.

R23 increases the supported packed width to 8,192 bits and retains previous unpacked-array storage limits. It has 46,469 nonblank source lines across the same 107 files, 83 below baseline and 13,883 above the target. With the over-limit negative fixture moved to the new cap, all 191 product manifests match the prior model, exit code, and diagnostics. Existing wide proofs and witnesses revalidate.

On Windows the R23 ZIP is 2,142,736 bytes (40.96% below baseline), and the installed payload is 5,326,510 bytes (55.71% below baseline). The 18-file inventory, checksums, scratch installation, packaged PDR proof, and legacy event proof and witness replay passed.

R24 adds a common falling-edge sample to the four-state profile. It has 46,511 nonblank C/C++ lines and is 13,925 lines above the source target. The Windows ZIP is 2,143,813 bytes (40.93% below baseline), and the unpacked payload is 5,328,046 bytes (55.70% below baseline). The 18-file package inventory and hashes verified. The scratch installation proved and revalidated the product PDR example. All 191 product manifests match the earlier inventory. The 26 selected four-state CLI cases pass on Windows.

The sampled positive-edge T-IR for the R23 indexed-slice project is byte-identical on R24. Four-state witness files bind their identity to the source build ID, so R24 rejects direct reuse of the R23 witness by design. R24 generated and verified a fresh witness, and independently replayed the R23 input rows to the same cover sample using the stimulus interface.

R25 shares conditional and case traversal between clocked and combinational process lowering, and shares validation of bounded assertion and cover witnesses. It removes 52 source lines. The current count is 46,459 nonblank C/C++ lines across 107 files, 93 below baseline and 13,873 above the goal. All 191 product manifest outputs match. Three independent case semantics oracles, 21 focused CLI cases, 26 four-state CLI cases, and the standalone replay test pass. The standalone test uses explicit packed-word operations to retain each signal width when injecting a one-bit error. It validates 384 independent verdicts and rejects mutations at each sampled frame.

The R25 Windows ZIP is 2,141,686 bytes (40.99% below baseline), and the installed payload is 5,323,438 bytes (55.74% below baseline). The package inventory, hashes, scratch installation, product PDR proof and standalone DRAT verification passed.

R26 shares manifest startup directive parsing and source-unit parsing between live projects and archived bundles. It also reuses saved-model identity and induction-property checks across verification paths. R27 shares proof command diagnostics. R28 ensures lexer diagnostics remain valid UTF-8 when a non-ASCII character occurs where no valid token can start. Together these revisions remove 65 nonblank C/C++ lines. The current count is 46,394, with 13,808 remaining to reach the source target.

R28 matches all 191 product manifest results. The command comparison covers 19 cases across BMC, induction, and product proof, including malformed inputs, resource limits, and cancellation. Dynamic memory telemetry values are excluded from the equality comparison. Four older source-backed bundles and the R19 multi-clock startup certificate revalidate. The bundle suite covers long Windows paths, altered artifact identities, and six rehashed metadata mutations. Valid Vietnamese comments and display text still load, and rejected input emits valid UTF-8 and structured JSON.

The R28 Windows ZIP is 2,141,190 bytes (41.01% below baseline). The installed payload is 5,320,878 bytes (55.76% below baseline). Inventory, hashes, scratch installation, the packaged PDR proof and standalone DRAT validation passed.

R29 shares JSON escaping across the transition model, bundle, waveform metadata and debug page, and shares independent checking of generated and reopened PDR obligations. R30 adds exact reconstruction of the T-IR 0.4 model identity for eligible historical PDR certificates. It regenerates all three CNFs from current source and checks each archived DRAT proof. Two original historical certificates pass and the checks reject a changed model digest and changed query bytes. The configuration suite rejects eight provenance substitutions.

The current tree contains 46,369 nonblank C/C++ lines across 108 files, including the new shared header. This is 25 fewer than R28 and 13,783 above the target. All 191 product manifest results match. The VCD round-trip, debug page, bundle and historical startup checks pass on Windows. The R30 ZIP is 2,141,909 bytes (40.99% below baseline), and the installed payload is 5,323,950 bytes (55.73% below baseline). Package inventory, checksums, scratch installation and the packaged PDR proof passed.

R32 adds the bounded compact-v8 XOR encoding, selects it automatically from eight event transitions, and shares replay publication between bounded event checks and PDR cover seeding. The original XOR case completes the eight-transition search in 1,998 ms on Windows. R30 reached the 15-second cap on the same case. The compact-v8 experiment at twelve transitions still reaches the cap. The peak was 38,567,936 bytes for the completed R32 run, compared with 36,855,808 bytes for the interrupted R30 run. The change improves search time on this fixture. It does not demonstrate a reduction in peak RAM. The original narrow-window results, the mutant counterexample, legacy witnesses, both PDR cover fallback cases, 191 product manifest outputs, and historical PDR evidence revalidate.

The current tree has 46,366 nonblank source lines across 108 files, 13,780 above the source target. The R32 Windows ZIP is 2,142,108 bytes (40.98% below baseline), and the installed payload is 5,323,438 bytes (55.74% below baseline). Package checks, scratch installation and the packaged PDR proof passed.

R35 shares property lookup, consequent-window traversal and history-guard encoding between bounded assertions and covers. Assertions still require the full consequent horizon before deciding a violation. Covers still accept a completed short match within a partial horizon. The change removes 50 nonblank C++ lines from R32. The 108 implementation and checker files contain 46,316 nonblank lines, 0.51% below the baseline and 13,730 lines above the target.

All 191 product manifest outputs match. The 16-pattern independent implication oracle passes across bounded checking, induction, and property-directed reachability. Delayed `$past`, long and converging repetition, old event witnesses, both PDR cover fallbacks, and two historical PDR certificates pass. The historical certificate checks reject altered model digests and query bytes. The 18-file Windows package passes inventory and hash verification, a scratch installation, the packaged PDR example, and standalone DRAT checking for all three PDR obligations. The R35 Windows ZIP is 2,141,911 bytes (40.99% below baseline) and its unpacked payload is 5,323,438 bytes (55.74% below baseline).

On the same explicit eight-transition XOR case, R35 finishes in 3,066 ms with 38,547,456 peak resident bytes and reports `BOUNDED_INCOMPLETE`. At twelve transitions with a 15,000 ms limit, R35 times out in bounded search after 15,051 ms with 44,879,872 peak resident bytes. An experimental bounded cofactor cache with a larger expansion budget reached the same limit with 46,927,872 bytes. An experimental per-frame query reached the same limit with 48,619,520 bytes. Both experiments were reverted. The R35 one-bit mutation produces a counterexample at step 2 and revalidates.

## Original specification review

*Original record `Q3AFORMAL_SPECIFICATION_REVIEW.md`. Original title: Q3AFormal Specification Review.*

**Reviewed document:** Q3AFORMAL_SPECIFICATION.md
**Reviewed revision:** 0.8
**Review date:** 2026-11-15
**Review scope:** Technical consistency, formal-method soundness boundaries, product scope, implementation feasibility, and testability.
**Change control:** This is a separate review report. The reviewed specification was not modified.

> This revision re-verifies the findings originally raised against revision 0.7 and records their disposition in revision 0.8. The original findings (R-01 through R-10) are preserved below with a per-finding resolution annotation.

### 1. Executive Assessment

Revision 0.8 resolves the principal blockers identified in revision 0.7. It defines concrete RTL/SVA semantic rules (§15), enumerates five proof-evidence obligations with an explicit trusted-versus-checked boundary (§10.3), fixes the M8 witness-validation contract (§6.2, §9), and specifies a default reset and initial-state policy (§7.2). It additionally adds assumption temporal semantics (§5.3), VCD interchange behavior (§12.3), Phase 0 exit gates (§16.1), a CANCELLED status and cache-key policy (§5, §11.3), public interface definitions (§13), checker validation (§10.4), and property-binding rules (§6.4).

The document is now a **sound basis for Phase 0 planning**. The items that remain open are, correctly, owner decisions rather than specification gaps: the reset/initialization policy (§7.2), the operating-system and baseline-hardware profile, the proof-artifact format (to be selected after the Phase 0 prototype), and the C++17 implementation language. These are gated by the Phase 0 exit criteria (§16.1) and are expected to remain provisional until a feasibility prototype produces evidence.

The specification still is not a claim of measured performance or of conformance: no benchmark or conformance evidence is asserted to have been run, and acceptance thresholds are deferred to the Phase 0 go/no-go gate. This is appropriate for a pre-implementation specification.

### 2. Finding Disposition in Revision 0.8

| Finding | Severity (0.7) | Disposition in 0.8 | Resolved at |
|---|---|---|---|
| R-01 Freeze the RTL/SVA semantic profile | Critical | Resolved — concrete semantics now written for sizing/signedness, unsized literals, casts, shifts, indexing, generate, sampling, first-sample, disable, and sampled-value functions. Final matrix freeze remains a Phase 0 gate. | §15.1–15.3 |
| R-02 Complete the source-to-proof trust chain | Critical | Resolved — five evidence obligations with trusted/checked boundary and explicit TCB. | §10.3 |
| R-03 Resolve the M8 witness-validation contract | High | Resolved — M11 emits a candidate witness; M8 validates it before display. | §6.2, §9 |
| R-04 Specify reset and initial-state semantics | Critical | Resolved — default synchronous-reset, initial-constraint model with uninitialized = unconstrained. Pending owner approval. | §7.2 |
| R-05 Define assumptions as part of every proof obligation | High | Resolved — per-frame placement and per-engine application. | §5.3 |
| R-06 Clarify VCD import and four-state handling | High | Resolved — two import use cases; X/Z reject or display-only, never silent coercion. | §12.3 |
| R-07 Set the Phase 0 feasibility gate | High | Resolved — six explicit exit criteria and go/no-go owner review. | §16.1 |
| R-08 Make reproducibility and cancellation status complete | Medium | Resolved — CANCELLED status and full cache-key policy. | §5, §11.3, FR-035/036 |
| R-09 Add operational definitions for the public interface | Medium | Resolved — manifest schema, CLI grammar, bundle layout, versioning. | §13 |
| R-10 Distinguish product constraints from implementation alternatives | Medium | Resolved — dependency boundary frozen; C++17 provisional pending Phase 0. | §8 |
| Gap 1 Who validates the proof checker | Medium | Resolved — checker validation corpus (valid/invalid/malformed). | §10.4 |
| Gap 2 Assertion/property attachment and binding | Medium | Resolved — inline/bound/top-level with name-resolution precedence. | §6.4 |
| Gap 3 RESOURCE_LIMIT already present | — | Acknowledged; remaining taxonomy gap closed by R-08. | — |

### 3. Strengths to Preserve

1. **Clear result taxonomy.** BOUNDED_PASS is not conflated with PROVEN, and UNREACHABLE requires complete reachability evidence (§5). CANCELLED is now distinct from UNKNOWN, TIMEOUT, and ENGINE_ERROR.
2. **Explicit model boundary.** Results are stated to apply to the elaborated transition-system model and assumptions; source-to-model correctness is recognized as a separate obligation (§5, §10.3).
3. **Realistic resource language.** Parallelism is optional, speedup is measured rather than guaranteed, and resource exhaustion must produce a non-conclusive result (§11).
4. **Scoped debug execution.** M8 replays and reconstructs formal witnesses instead of attempting a general testbench simulator (§9).
5. **Reviewable no-third-party policy.** Runtime dependencies, build tools, source provenance, and reference-only projects are distinguished and frozen (§8).
6. **Useful trace and GUI direction.** Lazy trace access, viewport rendering, property-to-waveform-to-source navigation, and session persistence are specified (§12–13).
7. **Implementation realism.** C++17, proof-artifact format, baseline hardware, and several semantic decisions are marked provisional or open rather than presented as measured outcomes (§18).

### 4. Findings (original text with 0.8 disposition)

#### R-01 — Freeze the RTL and SVA semantic profile before implementation

**Severity:** Critical
**Pointers (0.7):** §§4.3, 7, 14, 15; Q3AF-FR-004 and Q3AF-FR-005

The specification identifies IEEE 1800-2023 as its language baseline, but the MVP profile remains a list of candidate constructs. It does not yet define exact semantics for expression sizing and signedness, unsized literals, casts, shift behavior, array indexing, generate resolution, concurrent assertion sampling, first-sample behavior, disable conditions, or the selected sampled-value functions.

**Why it matters:** A parser can accept a construct while the elaborator or lowering assigns it different semantics. A proof can then be internally valid for the wrong model.

**Resolution in 0.8:** §15.1–15.3 now specifies these semantics in detail and requires a conformance matrix in which a construct is "supported" only when parse, elaborate, lower, and semantic-test columns are all complete. The exact conformance matrix remains a Phase 0 deliverable (§16.1), which is the correct place for it.

#### R-02 — Complete the source-to-proof trust chain

**Severity:** Critical
**Pointers (0.7):** §§5, 6.2, 10.1, 10.3; M9–M11

The specification correctly says that a checker operating on T-IR does not certify source-to-model translation. However, it does not define how the implementation will validate the transformations from RTL/SVA through T-IR and then from T-IR to the SAT formula.

**Why it matters:** The product's central promise is a sound proof result. Every transformation and proof obligation must be attached to the correct checker or trusted component.

**Resolution in 0.8:** §10.3 defines five evidence obligations (witness replay, SAT model, CNF unsatisfiability, k-induction base/step, PDR invariant) with a table recording, for each, what is checked versus trusted, and enumerates the trusted computing base.

#### R-03 — Resolve the M8 witness-validation contract

**Severity:** High
**Pointers (0.7):** §6.2, M8 row; §§6.1 and 9.2

M8's input contract requires "validated witness frames," while M8 is also responsible for replaying and checking every witness frame before the trace is presented as a validated counterexample.

**Why it matters:** The interface contract is circular or incomplete.

**Resolution in 0.8:** M11 now emits an *unvalidated candidate witness*; M8 (with the trace checker) validates every frame against T-IR and the recorded assumptions before the witness may be displayed or reported as FAIL. The circular input is removed.

#### R-04 — Specify reset and initial-state semantics

**Severity:** Critical
**Pointers (0.7):** §§5, 7, 14.1; owner decisions 1–2 in §17

The model defines S₀ as the permitted initial states "after applying" reset and initialization policy, without fixing the policy.

**Why it matters:** Changing S₀ changes the reachable-state set and can change PROVEN, FAIL, and COVERED outcomes.

**Resolution in 0.8:** §7.2 defines a concrete default: single synchronous reset as an initial-state constraint, active-high by default, registers without reset modeled as unconstrained (both 0 and 1) rather than a convenient constant, and a required acceptance corpus including reset-held, reset-released, missing-reset, and contradictory-assumption cases. This remains a proposed default pending owner approval (§18.2).

#### R-05 — Define assumptions as part of every proof obligation

**Severity:** High
**Pointers (0.7):** §§5, 10.2, 10.3, 11.1

Assumptions are recorded and reported, but their exact temporal placement in BMC, k-induction, PDR, and invariant checking is not specified.

**Why it matters:** Omitting, shifting, or inconsistently applying assumptions can produce unsound results.

**Resolution in 0.8:** §5.3 defines assumption scope (each transition frame, optional initial constraint), per-engine application (BMC conjoins at each frame; k-induction in base and step; PDR folds the assumption into the frame relation), contradictory-assumption handling, and the requirement that the checker validate evidence under the same assumption semantics.

#### R-06 — Clarify VCD import and four-state data handling

**Severity:** High
**Pointers (0.7):** §§7, 12.1; Q3AF-FR-018 and Q3AF-FR-028

The MVP model is two-valued, while the required VCD interchange format can carry values beyond 0 and 1.

**Why it matters:** Import may be mistaken for formal evidence, or a four-state waveform may be silently coerced into the two-valued model.

**Resolution in 0.8:** §12.3 defines two import use cases (Q3A round-trip and external viewing), an X/Z policy (never silent coercion; external traces marked non-formal), duplicate-identifier/alias handling, and timestamp/timescale round-trip requirements. FST remains optional.

#### R-07 — Set the Phase 0 feasibility gate and benchmark protocol

**Severity:** High
**Pointers (0.7):** §§3.2, 15–17

The roadmap asks Phase 0 to prototype the full stack but has no explicit exit criteria.

**Why it matters:** The project could progress into a very large implementation without an objective decision point.

**Resolution in 0.8:** §16.1 defines six explicit exit criteria: frozen benchmark set, one assertion demonstrated end-to-end, proof checker passing the valid/invalid corpus, measured peak memory/runtime on a named hardware profile, C++17 feasibility validated, and a recorded go/no-go owner decision.

#### R-08 — Make reproducibility and cancellation status complete

**Severity:** Medium
**Pointers (0.7):** §§5, 6.3, 11.2; Q3AF-FR-008, Q3AF-FR-011, Q3AF-FR-014

The Proof Manager supports cancellation, but the result taxonomy has no CANCELLED status, and cache keys are incomplete.

**Why it matters:** A cancelled run may be confused with UNKNOWN or ENGINE_ERROR, and cached artifacts may not be tied to the exact semantics that produced them.

**Resolution in 0.8:** §5 adds a CANCELLED status; §11.3 defines cache keys covering the semantic-profile version, IR schema versions, proof query, generated CNF, and imported trace; FR-035 and FR-036 codify these.

#### R-09 — Add operational definitions for the public interface

**Severity:** Medium
**Pointers (0.7):** §§6, 12–13

The specification does not specify the manifest schema, command grammar, output bundle layout, or compatibility policy.

**Why it matters:** Different implementations could produce incompatible projects, reports, or debug bundles.

**Resolution in 0.8:** §13 specifies the project manifest schema, CLI grammar and exit codes, result-bundle layout, and a versioning/migration policy covering schemas, sessions, and traces.

#### R-10 — Distinguish product constraints from implementation alternatives

**Severity:** Medium
**Pointers (0.7):** §§8–9, 17

The no-third-party rule leaves compiler/build tools and OS GUI APIs as owner decisions; native-code and event-driven execution are deferred; C++17 is provisional.

**Why it matters:** Implementation alternatives may accidentally introduce runtime frameworks that violate the dependency rule.

**Resolution in 0.8:** §8 freezes the dependency boundary (no third-party GUI framework; generic compiler/linker and OS APIs permitted; C++17 provisional until Phase 0). §9.1 keeps the MVP on the interpreted replay path, with bytecode and native/event-driven execution gated behind measurement and review.

### 5. Remaining Owner Decisions (not specification gaps)

These are correctly deferred to owner approval and are gated by the Phase 0 exit criteria (§16.1):

1. Approve the precise RTL and SVA conformance profiles (§15).
2. Approve the two-valued initialization and reset policy (§7.2).
3. Select the first operating system and baseline hardware profile.
4. Approve the native trace schema and decide whether FST is required.
5. Approve the proof artifact and checker format after the Phase 0 prototype.
6. Confirm the frozen third-party dependency boundary (§8).
7. Approve measurable runtime, memory, design-size, and trace-navigation targets from benchmark results.
8. Confirm whether C++17 remains the implementation language after the feasibility review.

### 6. Review Conclusion

Revision 0.8 resolves all findings raised against revision 0.7 and is suitable as a **basis for Phase 0 planning**. The remaining open items are owner decisions and Phase 0 deliverables, not specification gaps. The highest-priority next step is to execute Phase 0 and produce the conformance and feasibility evidence that the specification's acceptance criteria require. No benchmark results or implementation evidence are claimed by this review or by the reviewed specification.

### 7. External Technical References

- [IEEE 1800-2023 standard scope](https://standards.ieee.org/ieee/1800/7743/)
- [Bradley, SAT-Based Model Checking Without Unrolling](https://theory.stanford.edu/~arbrad/papers/IC3.pdf)
- [DRAT format and DRAT-trim checker](https://arxiv.org/abs/1610.06229)
- [k-Induction base and step overview](https://kind.cs.uiowa.edu/kind2_user_doc/1_techniques/2_kinduction.html)
