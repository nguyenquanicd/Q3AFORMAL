# Q3AFORMAL Tool-Issue Report

**Status:** The `$bits(packed_signal)` frontend gap is resolved. The development event-mask profile runs PDR on the live RTL with asynchronous reset. The ordinary P0 product profile still rejects this event control.

## Q3A-EXAMPLE-RTL-001 — `$bits(packed_signal)` sized cast

- **Status:** Resolved in the installed build.
- **Date / platform:** 2026-11-29, Windows x86-64.
- **Updated tool build:** `642cbd95bdfdded0de2baba9619540152da7a134158c590dee2cf3ebffd80c5e`.
- **Affected RTL:** `design/rtl/m_vlsit_axi2tlul_arb.sv:139–140`, where `$bits(w_rd_src)` and `$bits(w_wr_src)` size packed casts.
- **Root cause:** The parser accepted `$bits` on a type but did not resolve a direct packed-signal identifier as a width query, and its sized-cast scanner did not recognize `$bits(signal)'(value)` in the Phase 0 profile.
- **Fix:** Resolve a direct identifier against the active module's packed signal and port declarations, parameterize the width query, and recognize this restricted `$bits(...)` sized-cast prefix. The implementation rejects unknown identifiers, unpacked signals, compound expressions, selects, and hierarchical operands rather than guessing their type. The event-mask development profile additionally resolves packed function/task arguments and locals.
- **Regression evidence:** `results/runs/run-q3a-bits-regression-20261129-120000/` proves and revalidates the direct signal query at widths 3 and 5; its supplemental development-profile function-local test also revalidates. The installed-build smoke evidence is in `results/runs/run-rtl-formal-bits-support-20261129-120300/installed-bits-smoke/`.
- **Installed-build identity:** The updated binary reports the build above. Its SHA-256 is recorded in `results/runs/run-rtl-formal-bits-support-20261129-120300/install-record.json`; the previous executable is retained in that same run directory for rollback.
- **Resolution check on the unchanged design:** The real AXI2TLUL `properties` and PDR commands now pass the two `$bits` casts and stop later at `m_vlsit_axi2tlul_arb.sv:203:33` on the asynchronous event control described in Q3A-EXAMPLE-RTL-002.

## Q3A-EXAMPLE-RTL-002 — Asynchronous reset event control is unsupported in the P0 profile

- **Status:** Open for the ordinary P0 product profile. The event-mask synthesis development profile accepts comma and `or` for the supported asynchronous-reset forms and has live DUT proof and cover evidence. See [the verification report](FORMAL_VERIFICATION_REPORT.md).
- **Tool build:** Updated R17 Preview build `642cbd95bdfdded0de2baba9619540152da7a134158c590dee2cf3ebffd80c5e`.
- **Stage and location:** Frontend parsing, `design/rtl/m_vlsit_axi2tlul_arb.sv:203:33`: `always_ff @(posedge i_clk_main, negedge i_rst_n_main)`.
- **Reproduction:** From `example/`, `q3aformal-sourcecheck.exe properties .\axi2tlul.q3a` returns exit 2. The PDR command for `as_axi_r_stable` returns exit 2 / `UNSUPPORTED` with the same event-list diagnostic. Logs and commands are preserved in `results/runs/run-rtl-formal-bits-support-20261129-120300/`.
- **Impact:** The ordinary P0 entry point stops before proof. The development entry points `dev-prove-events` and `dev-check-events` have produced live DUT evidence.
- **Classification:** The source uses asynchronous active-low reset. Q3AFORMAL's selected P0 profile currently admits only a single positive-edge event control. This is an unsupported RTL construct, not evidence of a bridge defect.
- **Recommended fix:** Extend the released frontend and transition model to represent `posedge clock or negedge reset` with asynchronous assertion, reset-dominant state updates, and the approved synchronous-release contract. Add independent reset-event and mid-cycle-reset regressions, then rerun PDR and certificate verification without rewriting or preprocessing the DUT RTL.

## Input-version history — G0 snapshot and selected live source

This is a verification-input history item, not a Q3AFORMAL tool issue.

- The G0 run evidence and its exact RTL/specification snapshot are preserved under `../archive/g0-approved-20261129/`.
- After the user selected the live worktree, all 10 live RTL files and the refreshed specification were copied into `../design/`. SHA-256 verification reports 10/10 RTL matches and an exact specification hash match.
- The live inputs add `PARA_ARB_LIMIT` / bounded-priority behavior and specify zero RDATA for read error responses. The active live plan is Revision 0.4. The live proof and cover evidence is tracked in the verification report.
- The original G0 runs remain scoped to the archived G0 snapshot. Do not cite them as live-source results.
- Synchronization evidence is in `../reports/LIVE_INPUT_SYNC_RECORD.json`; plan impact is in `../reports/LIVE_SOURCE_REVIEW.md`.
## Resolution log

| Date | Action | Result |
|---|---|---|
| 2026-11-29 | Initial SVA-only property discovery | 35 property records recognized against a syntax-only interface fixture; no DUT verification. |
| 2026-11-29 | Initial real-RTL source discovery and PDR | Blocked at `$bits(signal)` sized casts in the arbiter; PDR did not start. |
| 2026-11-29 | Added `$bits(packed_signal)` resolution and sized-cast parsing; built and installed updated R17 executable | PDR regression at widths 3 and 5 returned `PROVEN`; both certificates returned `Q3A_PDR_CERTIFICATE VERIFIED`. Previous executable retained for rollback. |
| 2026-11-29 | Re-ran AXI2TLUL source discovery and PDR on the installed build | `$bits` blocker passed; source/model construction now stops at asynchronous reset event control, Q3A-EXAMPLE-RTL-002. |
| 2026-11-29 | RTL input synchronization | No RTL source files were modified. The selected live RTL and specification are copied into the active example and hash-match 10/10 RTL files plus the spec. G0 inputs and runs remain archived. |

## Packed net declaration inside a for-generate block

The event-mask build rejected a generate-local packed wire declaration in the write geometry monitor with an instance-name parse diagnostic. A continuously assigned packed logic declaration at the same scope elaborated and replayed. DUT RTL needed no changes. The original rejection log is preserved under `results/runs/axi2tlul-live-eventmask-20261129/write-geometry/`. A frontend regression should cover packed net declarations at generate scope. The issue reproduced on the attribute monitor at its generate-local packed wire. The [rejected source and diagnostic](../results/runs/axi2tlul-live-eventmask-20261129/attribute-mask/) and [replayed packed-logic variant](../results/runs/axi2tlul-live-eventmask-20261129/attribute-mask-closure/) are retained.

## PDR dropped explicit initial reset constraints when projecting the model

The [two-register reproducer](../results/runs/axi2tlul-live-eventmask-20261129/arbiter/initial-cone-repro/) compares identical async-reset flops after an explicit initial reset. The previous build returned `INCONCLUSIVE` in PDR and `BOUNDED_COMPLETE` in the 13-frame search. The PDR search cone copied signals, equations and history guards but omitted the explicit initial values. The search could therefore consider frame-zero states with reset deasserted, although the manifest required it asserted. The fix copies each frame-zero constraint whose signal remains in the cone. The rebuilt executable passed the baseline and asynchronous-reset regressions. The cone-only fix left the reproducer inconclusive because a state reached in a bad-state query could intersect the frame-zero state set while requiring a different reset input. The follow-up adds a proof-only bit initialized to zero and set on the first transition. Whenever this bit is zero, the proof model requires each constrained initial Boolean input to equal its frame-zero value. Subsequent inputs remain unrestricted. Bounded checking and witness replay still use the original transition model.

The reproducer and all five arbiter configurations now return `PROVEN`. Source regeneration and the independent DRAT checker accepted all obligations. A regression demonstrates that a real frame-zero violation still produces a replayed witness. A certificate emitted before the change also reopened through the legacy model identity and full obligation checks. The validated build ID is `e699987a77519611777132a4b462b3073f987c3b6b112e3b4934c7d3f6d52b3e`. The full CLI regression passed on Windows with an ASCII temporary directory prefix supplied by the test launcher.

## Hierarchical reads in event-mask synthesis monitors

The previous event-mask build rejected the wrapper's read of `dut.u_rd_rob.reg_ctx_valid` as an unresolved name. The new build resolves read paths against the elaborated descendants and existing packed state. A focused regression checks a two-level reference to a fixed array element through a continuous alias and an inline property. Its proof and cover both revalidated. The full bridge then elaborated without changes to its RTL. A hierarchical read used directly as a submodule input connection still receives an unresolved-name diagnostic. The slot-order monitor connects a locally assigned alias for the same value. Both the [initial diagnostic](../results/runs/axi2tlul-live-eventmask-20261129/rob-same-id-order/) and the [working monitor proof](../results/runs/axi2tlul-live-eventmask-20261129/rob-same-id-order-final/) are retained. The full CLI regression also passed on Windows using the ASCII temporary directory override. [Reproducer and integration evidence](../results/runs/axi2tlul-live-eventmask-20261129/integrated-eligibility/).

## Guided induction for source-defined invariants

Automatic Property-Directed Reachability (PDR) reached the search limit on the joint ROB capacity invariant. The Event Mask development CLI can now check a named one-bit source predicate as an inductive invariant. Each certificate binds the source predicate and regenerates its initialization, preservation, and safety queries. The first implementation exposed an induction gap at startup when reset-history state was allowed to differ from its required initial value. The corrected startup branch binds the initialized inputs, state bits, and history validity. A satisfiable proof obligation returns `INCONCLUSIVE` and publishes no new certificate. Existing automatic PDR certificates still use the original format.

The [live final run](../results/runs/axi2tlul-live-eventmask-20261129/rob-source-invariant-final/) and [pending run](../results/runs/axi2tlul-live-eventmask-20261129/rob-pending-invariant/) retain 15 proofs and independent acceptance of all 45 obligations.

## Dynamic unpacked array element writes in four-state lowering

The DUT-only four-state elaboration stopped at `m_vlsit_axi2tlul_rd_rob.sv:469` on a dynamic write to the link array. The frontend now lowers a whole-element write into updates guarded by four-state case equality with each declared index. Unknown and out-of-range indices preserve every element. The focused regression checks nonblocking writes, signed selectors, ascending and descending dimensions, preservation of X/Z values, and an unknown-index replay. Standard packed bit writes and generated constant array writes also passed. The full production AXI2TLUL RTL now lowers in the four-state profile. [Before and after production lowering](../results/runs/axi2tlul-live-eventmask-20261129/reset-four-state-probe/).

The Windows development build passed the full CLI regression suite using a local ASCII test root. The live per-channel four-state reset checks certify through sample 4. The combined query reached its timeout at sample indices 5 and 8, so the wider proof bound remains open. [Bridge proof evidence](../results/runs/axi2tlul-live-eventmask-20261129/reset-four-state-split/).

## Large four-state performance certificates

A pre-existing standalone Windows checker executable rejected two valid request-stream certificates at its CNF clause bound. Rebuilding the standalone checker from the current source applied the existing four-state artifact limits. The rebuilt executable independently accepted both archived certificate pairs. The current combined response timing and full-payload query still exceeds the four-state clause limit. A separate assertion checks the cycle-by-cycle VALID schedule without expanding unrelated payload logic. [Certificate runs and archived limit diagnostics](../results/runs/axi2tlul-live-eventmask-20261129/performance-stream-four-state/).

## Request geometry reference model and longest bursts

A concatenation on the left of a continuous assignment in the verification-only monitor was rejected. Individual field slices compile and prove with the same RTL. The [original diagnostic](../results/runs/axi2tlul-live-eventmask-20261129/request-geometry/) and [verified slice rewrite](../results/runs/axi2tlul-live-eventmask-20261129/request-geometry-final/) are retained.

The full-length symbolic INCR covers and the directed-environment FIXED-17 bridge queries reached their wall-time limits. With explicit stimulus, the native four-state replay evaluated the entire source-derived execution and emitted audited VCDs. The engine-level unbounded proofs are retained separately. [Source replay artifacts](../results/runs/axi2tlul-live-eventmask-20261129/burst-directed-source-replay/).

## Unguided event-mask PDR on the DREADY temporal properties

On Windows build `b81909deccf241188c45cbb5a2c78ddfea19aec0d212e305cd37bb1ec2a5b4c0`, four DREADY temporal properties timed out in `pdr_search` at 42–43 seconds on the full bridge, including the variant with AXI hold assumptions disabled. The corresponding properties on the original response decoder all returned `PROVEN` with independently checked proofs. A guided full-bridge handshake proof also completed. The original second-cycle assertion has a separate replayed checker counterexample and was corrected.

Treat this as a proof-search performance limitation. Profile cone construction and generated temporal monitor dependencies on the preserved full-bridge and decoder cases before changing the engine. Keep the reset schedule, temporal monitor state, and any relevant assumptions when reducing the search cone.

[Preserved models, logs, and certificates](../results/runs/axi2tlul-live-eventmask-20261129/d-ready-contract/)

## DRAT output limit for the combined write-credit invariant

The full-bridge proof containing both AXI IDs in a single invariant returned `RESOURCE_LIMIT` during consecution. The limiting resource was the 8 MiB DRAT proof body, distinct from the command's memory and wall-time limits. Partitioning the same invariant by the two possible IDs yielded four checked certificates and preserved coverage of all IDs in CFG-FORMAL. For larger ID configurations, evaluate a single symbolic tracked-ID proof or a composition of smaller local invariants before raising the proof size cap.

[Combined and partitioned proof results](../results/runs/axi2tlul-live-eventmask-20261129/write-response-accounting/)
