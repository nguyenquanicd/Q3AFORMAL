# Q3AFORMAL Tool-Issue Report

**Status:** The `$bits(packed_signal)` frontend gap is resolved and the updated R17 executable is installed. The AXI2TLUL project still cannot enter PDR because the released single-positive-edge profile rejects the RTL's asynchronous reset event control. This is a tool-compatibility issue, not a DUT finding. The RTL snapshot remains unchanged.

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

- **Status:** Open; blocks RTL model construction and all DUT proofs.
- **Tool build:** Updated R17 Preview build `642cbd95bdfdded0de2baba9619540152da7a134158c590dee2cf3ebffd80c5e`.
- **Stage and location:** Frontend parsing, `design/rtl/m_vlsit_axi2tlul_arb.sv:203:33`: `always_ff @(posedge i_clk_main, negedge i_rst_n_main)`.
- **Reproduction:** From `example/`, `q3aformal-sourcecheck.exe properties .\axi2tlul.q3a` returns exit 2. The PDR command for `as_axi_r_stable` returns exit 2 / `UNSUPPORTED` with the same event-list diagnostic. Logs and commands are preserved in `results/runs/run-rtl-formal-bits-support-20261129-120300/`.
- **Impact:** PDR does not start, so there is no DUT proof result, DRAT certificate, counterexample, DUT waveform, or GUI replay. The 35-property syntax-only fixture is not evidence about the bridge.
- **Classification:** The source uses asynchronous active-low reset. Q3AFORMAL's selected P0 profile currently admits only a single positive-edge event control. This is an unsupported RTL construct, not evidence of a bridge defect.
- **Recommended fix:** Extend the released frontend and transition model to represent `posedge clock or negedge reset` with asynchronous assertion, reset-dominant state updates, and the approved synchronous-release contract. Add independent reset-event and mid-cycle-reset regressions, then rerun PDR and certificate verification without rewriting or preprocessing the DUT RTL.

## Input-version review — Live source worktree differs from the approved example snapshot

This is a verification-input discrepancy, not a Q3AFORMAL tool issue.

- The example snapshot was hash-matched to its source when first copied. A later comparison against the current live source worktree finds 7 of 10 RTL files equal and 3 different: `m_vlsit_axi2tlul_arb.sv`, `m_vlsit_axi2tlul_rd_rob.sv`, and `m_vlsit_axi2tlul_top.sv`.
- The three live files have uncommitted worktree changes in the source repository. The retained G0 snapshot has not been overwritten; all runs reported here use that snapshot.
- The mismatch is behaviorally relevant. The live arbiter/top carry `PARA_ARB_LIMIT`, while the G0 example spec/snapshot removed that parameter. The live read reorder buffer forwards device `d_data` on a TL error, while the G0 example snapshot zeros that error-beat data. The live specification and example specification also differ on these decisions.
- Evidence is in `results/runs/run-rtl-formal-bits-support-20261129-120300/rtl-source-parity-final.json`; file diffs were inspected read-only. No files in the live IP repository were changed by this task.
- Reconcile the RTL, specification and G0-approved plan before using the live worktree as a formal input. The existing G0 run remains scoped to the immutable example snapshot.

## Resolution log

| Date | Action | Result |
|---|---|---|
| 2026-11-29 | Initial SVA-only property discovery | 35 property records recognized against a syntax-only interface fixture; no DUT verification. |
| 2026-11-29 | Initial real-RTL source discovery and PDR | Blocked at `$bits(signal)` sized casts in the arbiter; PDR did not start. |
| 2026-11-29 | Added `$bits(packed_signal)` resolution and sized-cast parsing; built and installed updated R17 executable | PDR regression at widths 3 and 5 returned `PROVEN`; both certificates returned `Q3A_PDR_CERTIFICATE VERIFIED`. Previous executable retained for rollback. |
| 2026-11-29 | Re-ran AXI2TLUL source discovery and PDR on the installed build | `$bits` blocker passed; source/model construction now stops at asynchronous reset event control, Q3A-EXAMPLE-RTL-002. |
| 2026-11-29 | RTL snapshot integrity | No RTL files modified; the copied source set remains the approved verification input. |
