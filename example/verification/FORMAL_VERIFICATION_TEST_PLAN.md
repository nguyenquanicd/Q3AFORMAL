# AXI2TLUL Bridge — Formal Verification Test Plan

**Revision:** 0.4 — live-input review draft, 2026-11-29  
**Status:** Live-input review draft. G0 approval is recorded for the archived snapshot. The Event Mask Synthesis development profile has executed proofs and covers on the refreshed source. Track the checked results and remaining scope in the [verification report](../reports/FORMAL_VERIFICATION_REPORT.md).
**Design source:** `../design/AXI2TLUL_Bridge_Design_Specification.md`, document version 0.1, status Draft.

## 1. Executive summary / Tóm tắt

This plan targets safety and transaction-correctness properties of the AXI4 Subordinate to TileLink Uncached Lightweight (TL-UL) host bridge. It prioritizes legal AXI/TL-UL handshakes, AXI burst-to-single-beat conversion, address and lane-mask generation, source-tag uniqueness, per-ID ordering, read-burst non-interleaving, slot/context limits, arbitration, reset, and error behavior, with four explicitly enumerated status events. The highest-value multi-cycle properties use finite sequence delays, positive bounded repetition, implications, and guarded `$past` only within Q3AFORMAL's documented supported profile.

Kế hoạch tập trung vào safety và tính đúng đắn giao dịch của bridge AXI4 Subordinate sang TL-UL host. Ưu tiên handshake AXI/TL-UL, tách burst AXI thành request TL-UL từng beat, tính địa chỉ/mask, tính duy nhất của tag, thứ tự theo ID, không xen kẽ read burst, giới hạn slot/context, arbitration, reset và xử lý lỗi, với bốn status event được liệt kê rõ. Property nhiều chu kỳ sẽ dùng delay hữu hạn, repetition có giới hạn dương, implication và `$past` có guard khởi tạo trong phạm vi Q3AFORMAL hỗ trợ.

Formal is not a substitute for the simulation-specific requirement REQ-VER-001, which asks for random-delay protocol checkers and a scoreboard. This plan uses symbolic environments and formal reference monitors. It does not claim full IEEE 1800 semantic coverage, exhaustive proof of all legal parameter values, or unbounded liveness.

Formal không thay thế phần yêu cầu riêng cho simulation REQ-VER-001 (protocol checker, thiết bị random delay và scoreboard). Kế hoạch dùng môi trường symbolic cùng monitor/reference model cho formal. Kế hoạch không khẳng định hỗ trợ đầy đủ ngữ nghĩa IEEE 1800, chứng minh mọi parameter hợp lệ, hoặc chứng minh liveness không giới hạn.

## 2. Specification review / Phân tích đặc tả

### 2.1 Confirmed scope stated by the specification

- One AXI4 Manager connects through the bridge to one TL-UL device/fabric host interface, on one clock and one reset domain.
- AXI read/write bursts support INCR, WRAP, and FIXED, including narrow and unaligned transfers. TL-UL has no burst, so each accepted legal AXI beat becomes one TL-UL A request.
- The bridge supports outstanding read/write beats, source tags, per-ID AXI response ordering, different-ID overtaking, and non-interleaved R bursts.
- The A channel is shared by reads and writes and can issue at most one request per cycle. `PARA_ARB_MODE` selects round-robin, read-priority, or write-priority behavior.
- Errors include TL `d_error`, wrong D opcode, orphan response, illegal AXI burst, and WLAST/AWLEN mismatch. AXI error status outputs are `o_evt_axi_err_rd` and `o_evt_axi_err_wr`.
- Documented exclusions include AXI3/AXI4-Lite/AXI5/USER, width conversion, CDC, in-bridge integrity generation/checking, TL device timeout, exclusive monitoring, and software-visible CSRs.

### 2.2 Important limits that the plan must preserve

| Specified behavior or limit | Formal treatment |
|---|---|
| `o_tl_d_ready` is intended to remain asserted after reset; the bridge does not support D-channel backpressure | Prove the approved reset-to-ready timing. Constrain the device to obey TL response validity, but do not model a response stall that the bridge cannot request. |
| Each D response uses the request's source tag; a normal environment answers each accepted request exactly once | Use this as the normal-environment contract. Use a separate fault-injection contract for wrong-opcode and orphan-response recovery so those cases are not accidentally assumed away. |
| No TL request for an illegal AXI burst; bridge returns SLVERR and status event | Assert no A handshake during the rejected transaction and check the corresponding AXI error completion/event. Avoid asserting “no AVALID” before the engine's transaction is actually accepted. |
| WSTRB may be zero or non-contiguous and is forwarded through the lane mask; the target may return `d_error` | Cover these legal input patterns and check the specified mapping; do not assume a full strobe. |
| AXI exclusive accesses are treated as normal accesses and can return only OKAY/SLVERR, never EXOKAY | Check the documented response encoding; no exclusive monitor property is in scope. |
| The bridge has no timeout and response progress depends on the external device | Safety properties are unconditional where possible. Any bounded progress claim requires an explicit response bound; no such end-to-end bound is currently approved. |
| Data widths may reach 1024 bits, but the current Q3AFORMAL bit-blaster documents a maximum 64-bit expression width | Start with 32-bit formal data. Do not claim the 64–1024-bit configurations are proved by this run. Treat parameter/elaboration coverage separately. |

### 2.3 Specification ambiguities and inconsistencies to resolve

| ID | Finding in the supplied specification | Proposed handling for this plan | User decision needed before the affected property is finalized |
|---|---|---|---|
| SPEC-AMB-01 | The earlier Section 6.3 wording said the first cycle after reset release; the refreshed Section 6.3 now says the second cycle, matching Sections 6.2/7.3, REQ-IF-006, and SVA-003. | Use the second-cycle timing stated by the refreshed requirement. | Cycle timing is resolved. Review ASM-002 separately because its no-D-backpressure limitation remains marked “Needs confirmation.” |
| SPEC-AMB-02 | The earlier spec said three status pulses while listing four outputs. The refreshed spec now says four in the scope, events, register-model, hierarchy, SVA, and diagnostics sections. | Treat orphan, bad-response, AXI-read-error, and AXI-write-error as four independent status outputs. | Resolved in the refreshed text; no behavior decision remains. The document revision metadata should still be updated. |
| SPEC-AMB-03 | REQ-ERR-005 and REQ-RESET-003 now define one orphan event per channel-D handshake, but ASM-004 remains “Needs confirmation.” | Check one event for each handshake where `i_tl_d_valid && o_tl_d_ready` and the source is not allocated; Section 6.4 places the event in the next cycle. Adjacent orphan handshakes may produce adjacent high output cycles. | Confirm that the normative requirement closes ASM-004, or keep ASM-004 open as an approval dependency. |
| SPEC-AMB-04 | Section 15.4 proposes CFG-MIN with `PARA_NUM_ID_RD=PARA_NUM_ID_WR=1`, but SVA-008 asks to cover different-ID overtaking and SVA-013 asks about multiple active ID contexts. | Do not use CFG-MIN as the sole configuration for ordering/reorder proofs. Use the proposed CFG-FORMAL below with two contexts and four slots. | Approve the reduced configuration and its proof claims. |
| SPEC-AMB-05 | Section 15.4 calls liveness “bounded” but says a fair environment without an agreed response bound; the IP has no TL timeout. | Defer end-to-end response liveness. Prove safety and bounded arbitration progress only where the bound and eligibility conditions are explicit. | Confirm whether any device-response bound/fairness assumption should be part of this example. |
| SPEC-AMB-06 | Section 15.3 says assertions are disabled during reset, and Section 7.3 defines asynchronous assertion / synchronous release; the assertion sampling/reset model must match the source reset implementation. | Determine the precise reset sampling model during RTL preflight; use explicit initialization guards and avoid relying on a guessed asynchronous event model. | Confirm whether formal reset begins asserted and whether only synchronous release is assumed. |

### 2.4 Delta in the selected live specification and RTL

The active design copy is synchronized to the selected live worktree. The synchronization record reports exact SHA-256 matches for all 10 RTL files. The G0-approved snapshot is retained under `../archive/g0-approved-20261129/`; G0 sign-off does not automatically approve these live inputs.

Plan-impacting changes:

1. **Bounded priority arbitration:** the live specification adds `PARA_ARB_LIMIT`, `REQ-FUNC-021`, and `DEC-023`. With a positive limit N, the preferred direction may win N consecutive ties; the next tie grants the other direction. `CFG-RDLIM` uses read priority/limit 3 and `CFG-WRLIM` uses write priority/limit 2. Round-robin mode is unaffected. Limit 0 retains fixed priority and has no starvation-freedom claim.
2. **Read error payload:** `REQ-ERR-001` requires zero `RDATA` on a TL `d_error` read beat. `DEC-022` also requires zero data for wrong-opcode and illegal-burst read errors. This replaces the G0 plan's “d_data preserved” expectation.
3. **Q3AFORMAL frontend status:** `$bits(packed_signal)` and its sized-cast use are now supported in the installed build and focused regressions passed. The regular DUT path still stops on the asynchronous reset event list before property elaboration. The development event-mask wrapper attempts so far were generated from the G0 interface and are not evidence for the live source.

The live specification still identifies itself as version 0.1 / Draft. Its Section 20 marks ASM-002, ASM-004, and ASM-006–017 as needing confirmation even where normative requirements now define overlapping behavior. This plan records those ledger conflicts without editing the source specification.

### 2.5 Author assumptions and ledger conflicts

Keep unresolved assumptions visible until the user or specification owner closes them. In particular:

| Assumption / topic | Live normative contract | Plan treatment |
|---|---|---|
| ASM-002: DREADY remains high after reset release | REQ-IF-006 defines release timing; the design limitation disallows D backpressure. | Check timing from the requirement; retain no-backpressure as an explicit environment/design limitation pending confirmation. |
| ASM-004: orphan response is discarded and pulsed | REQ-ERR-005 and REQ-RESET-003 define one event per unallocated-source D handshake. | Verify the normative requirement, but report that the assumption ledger still says “Needs confirmation.” |
| ASM-006: PutFullData selection | REQ-FUNC-005 defines full aligned transfer-region mask as the criterion. | Derive the checker from the normative truth table and retain the ledger discrepancy. |
| ASM-007: read-error data | REQ-ERR-001 and DEC-022 require zero RDATA for device error, wrong opcode, and illegal-burst errors. | Treat ASM-007 as superseded by DEC-022; do not use its former d_data expectation. |
| ASM-008/012: AW/W association and WLAST mismatch | REQ-FUNC-015 and REQ-ERR-006 define independent W/AW acceptance and AWLEN+1 termination. | Check the normative behavior; keep the assumptions ledger open as a documentation discrepancy. |
| ASM-014: arbitration encodings | REQ-FUNC-013/014/021 and DEC-023 define mode behaviors and the positive-limit bound. | Elaborate modes 0/1/2 separately; use limits 3 and 2 for bounded-priority configurations. |
| ASM-017: read reservation and context pinning | Requirements define no interleaving and performance limits; the assumption describes an implementation strategy. | Verify externally visible safety and cover the reservation behavior; do not make internal strategy a requirement unless necessary to express a reachable proof. |
## 3. Verification configuration proposal / Cấu hình formal đề xuất

### 3.1 CFG-FORMAL (proposed)

| Parameter | Proposed value | Reason |
|---|---:|---|
| `PARA_DATA_W` | 32 | Keeps bit-vector expressions within the currently documented Q3AFORMAL width limit and exercises 4 byte lanes. |
| `PARA_ADDR_W` | 32 | Retains the normal address width and allows 4-KiB-boundary cases. |
| `PARA_AXI_ID_W` | 1 | Two ID values are sufficient to prove same-ID order and construct a different-ID reorder scenario with a small state space. |
| `PARA_TL_SRC_W` | 3 | Four slots need two index bits; one additional bit encodes read/write direction. |
| `PARA_NUM_RD`, `PARA_NUM_WR` | 4 each | Allows several outstanding beats, including a two-beat burst plus another ID's beat. |
| `PARA_NUM_ID_RD`, `PARA_NUM_ID_WR` | 2 each | Required to represent two simultaneous IDs; avoids CFG-MIN's inability to cover cross-ID behavior. |
| `PARA_TL_AUSER_W` | 18 | Minimum width carrying the specified fields. |
| `PARA_ARB_MODE` | 0, 1, and 2 as separate elaborations | Checks round-robin and both priority modes without conflating configurations. Add dedicated bounded-priority elaborations with `PARA_ARB_LIMIT=3` (read priority) and `PARA_ARB_LIMIT=2` (write priority). |
| `PARA_STORE_MACRO` | 0 | Starts with inferred storage; macro integration is a distinct configuration and depends on its model/source list. |

The proposed tag width is `ceil(log2(4)) + 1 = 3`; this satisfies the stated minimum. Keep `PARA_ARB_LIMIT=0` for baseline mode checks. Run separate `CFG-RDLIM` (`PARA_ARB_MODE=1`, limit 3) and `CFG-WRLIM` (`PARA_ARB_MODE=2`, limit 2) for bounded priority. These are tractable proof targets, not proof of CFG-BASE, CFG-WIDE, CFG-MACRO, every burst length/width, or all legal parameters. CFG-MIN cannot replace CFG-FORMAL for cross-ID ordering.

`PARA_TL_SRC_W=3` is the minimum tag width for four read or write slots. CFG-FORMAL dùng 32-bit data, 4 slot và 2 ID context để state space nhỏ nhưng vẫn tạo được concurrency/reorder. Đây không phải bằng chứng cho CFG-BASE/WIDE/MACRO hay mọi parameter hợp lệ. CFG-MIN có thể chạy thêm như cấu hình tối thiểu, nhưng không thay thế CFG-FORMAL khi kiểm tra reorder giữa ID.

## 4. Environment model / Mô hình môi trường

Use separate legal-operation and fault-injection profiles so assumptions do not suppress the behavior being checked.

| Profile | Assumptions | What it enables |
|---|---|---|
| ENV-LEGAL | AXI Manager holds each input VALID/payload stable until handshake; AXI channels remain independent; reset follows the approved contract. TL device raises DVALID only for an outstanding A handshake, returns each source at most once, and uses the response opcode appropriate to the request. D response timing may be nondeterministic unless a property explicitly needs a bound. | Protocol safety, transaction conversion, normal ordering, and capacity invariants. |
| ENV-D-ERROR | Same AXI legality. Device may assert `d_error` on any selected response, including first/middle/last beat; opcode/source remain legal. | Read per-beat SLVERR and sticky write-burst SLVERR behavior. |
| ENV-BAD-OPCODE | A single selected outstanding source may return the wrong opcode; all other responses remain legal. | REQ-ERR-004 recovery without removing all slot lifecycle constraints. |
| ENV-ORPHAN | Device may inject exactly one source that is not outstanding, including a post-reset stale response; legal responses remain otherwise constrained. | REQ-ERR-005/RESET-003 orphan discard and pulse behavior. |
| ENV-RESET | Reset starts asserted; release is synchronous as approved. AXI Manager and device reset together unless the property intentionally injects a late response after reset. | Reset clearing, aborted transactions, ready timing, and stale response handling. |

Assumptions must be checked for consistency and reviewed for over-constraint. For every important assertion, create a cover goal for its antecedent or transaction scenario. A proof with unreachable antecedents or an inconsistent assumption set is not accepted as meaningful evidence.

Giả định của môi trường cần kiểm tra nhất quán, tránh bóp hẹp hành vi DUT. Mỗi assertion quan trọng cần cover tương ứng để chứng minh antecedent/scenario có thể xảy ra. Kết quả proof không có ý nghĩa nếu giả định mâu thuẫn hoặc antecedent không thể đạt.

## 5. Property plan / Kế hoạch property

Properties below define the intent-level verification obligations. The current SVA and inventory are G0 artifacts and are not yet reconciled to the live input set. This revision is a review draft; no implementation status in the G0 inventory is a proof result for the live inputs.

| ID | Class | Property intent and key temporal structure | Spec traceability | Profile/configuration |
|---|---|---|---|---|
| F-AXI-001 | Assumption | For AW, W, and AR separately, once VALID is asserted without READY, VALID and the full channel payload remain stable until handshake. Do not couple AWVALID to WVALID or ARVALID. | REQ-IF-001, REQ-FUNC-015, SVA-001 | ENV-LEGAL |
| F-AXI-002 | Assertion | R and B VALID/payload remain stable through any positive bounded READY stall; the property remains active across the documented stall lengths and does not require READY eventually to rise. | REQ-IF-001, SVA-001 | ENV-LEGAL |
| F-TL-001 | Assertion | When `o_tl_a_valid && !i_tl_a_ready`, A VALID and every A payload field hold stable through the handshake. | REQ-IF-004, SVA-002 | ENV-LEGAL |
| F-TL-002 | Assertion | `o_tl_d_ready` remains 0 through the first cycle after release, becomes 1 in the second cycle, and never falls afterward; D acceptance is independent of AXI RREADY/BREADY. | REQ-IF-006, REQ-FUNC-017, SVA-003 | ENV-LEGAL/RESET |
| F-RD-001 | Assertion | Each accepted legal AR transaction creates exactly `ARLEN+1` Get requests in beat order and exactly the corresponding R beats; `RLAST` is asserted only on the final beat. Use a shadow beat counter and per-burst state rather than an unbounded/dynamic SVA repeat. | REQ-FUNC-001, SVA-006 | ENV-LEGAL |
| F-WR-001 | Assertion | Each accepted legal AW plus its `AWLEN+1` W beats produces one Put request per beat with unchanged data and produces exactly one B only after the final W acceptance and final TL response. | REQ-FUNC-002, REQ-FUNC-016, SVA-007 | ENV-LEGAL |
| F-BURST-001 | Assertion | For FIXED/INCR/WRAP, check successive expected address, aligned TL address, size, and lane mask; cover narrow/unaligned starts, wrap boundary, and fixed-address repetition. The reference arithmetic uses a width-limited model consistent with the approved parameter. | REQ-FUNC-003/004, SVA-011 | ENV-LEGAL |
| F-WSTRB-001 | Assertion + cover | `a_mask` equals the lane mask AND WSTRB; opcode is PutFullData only for a full aligned transfer region, otherwise PutPartialData. Cover zero, one-hot, non-contiguous, full, narrow, and unaligned strobe cases. | REQ-FUNC-005, SVA-010, ASM-006 | ENV-LEGAL |
| F-TAG-001 | Assertion | Every accepted A request has a correctly encoded direction/slot tag; tags are unique across all outstanding read and write requests; a response retires at most one live slot and a reused tag is not considered duplicate after retirement. | REQ-FUNC-007, SVA-005 | ENV-LEGAL |
| F-ID-001 | Assertion | For each ID, returned R beats and B responses preserve the request order even when responses for distinct source tags arrive out of order. Returned RID/BID equals the request ID. | REQ-FUNC-009/010, SVA-008 | ENV-LEGAL, CFG-FORMAL |
| F-ID-002 | Assertion + cover | No two active contexts contain the same ID; active context/slot counts never exceed configured limits; a new ID waits if no context is free and proceeds after one frees. | REQ-FUNC-018, SVA-004/013 | ENV-LEGAL, CFG-FORMAL |
| F-ID-003 | Assertion + cover | After an R burst begins, all R beats through RLAST belong to the same burst; other IDs may have responses buffered/overtake internally but cannot interleave the active AXI R burst. | REQ-FUNC-019/020, SVA-013 | ENV-LEGAL, CFG-FORMAL |
| F-ARB-001 | Assertion + cover | In mode 0, a continuously eligible read/write tie alternates starting with the specified post-reset preference, and neither side waits more than one grant of the other. In modes 1/2 with limit 0, check the configured preferred direction wins every tie; make no starvation-freedom claim for the other direction. | REQ-FUNC-013/014, DEC-023 | ENV-LEGAL, mode-specific elaborations, limit 0 |
| F-ARB-002 | Assertion + cover | In mode 1/2 with positive PARA_ARB_LIMIT=N, while both requesters remain eligible and the A output register can accept a grant, the non-preferred direction is granted after at most N preferred-direction tie grants; a non-preferred grant clears the count. Cover the exact N-boundary and the first tie after reset. | REQ-FUNC-021, DEC-023 | ENV-LEGAL, CFG-RDLIM and CFG-WRLIM |
| F-CAP-001 | Assertion + cover | Outstanding read/write occupancy never exceeds `PARA_NUM_RD/WR`; no A request is issued without a free slot; full occupancy is reachable and blocks further request allocation until retirement. | REQ-PARAM-003, REQ-PERF-004, SVA-004 | ENV-LEGAL, CFG-FORMAL |
| F-ERR-001 | Assertion + cover | A read `d_error` marks only that R beat SLVERR with `RDATA=0`, preserving beat identity and RLAST; any write beat error sticks to the corresponding burst and yields one SLVERR B after the last response. | REQ-ERR-001/002, DEC-022 | ENV-D-ERROR |
| F-ERR-002 | Assertion + cover | Each illegal burst class generates no TL request, returns the documented number/type of AXI error responses, uses zero RDATA for every read error beat, and pulses the matching read/write error event once. Include reserved burst, oversize, illegal WRAP length/alignment, oversized FIXED, and 4-KiB-crossing INCR. | REQ-ERR-003, DEC-022, SVA-009 | ENV-LEGAL (illegal request is a defined DUT input case) |
| F-ERR-003 | Assertion + cover | Wrong D opcode for a live read tag completes that beat with SLVERR and `RDATA=0`; a wrong opcode for a live write tag completes that slot with SLVERR. Both cases pulse one bad-response event; no slot is stranded or double-retired. | REQ-ERR-004, DEC-022, SVA-009 | ENV-BAD-OPCODE |
| F-ERR-004 | Assertion + cover | For each channel-D handshake with an unallocated source, discard that beat and assert `o_evt_orphan_resp` in the following cycle exactly once. Adjacent orphan handshakes may yield adjacent high output cycles; check event-to-handshake correspondence instead of banning consecutive highs. Include the approved late-after-reset case. | REQ-ERR-005, REQ-RESET-003, SVA-009 | ENV-ORPHAN |
| F-WLAST-001 | Assertion + cover | Write burst length follows AWLEN+1 regardless of WLAST mismatch; early/missing WLAST causes the approved event behavior and does not shift following transaction pairing. | REQ-ERR-006, REQ-FUNC-015, ASM-008/012 | ENV-LEGAL |
| F-USER-001 | Assertion + cover | `AxPROT[2]` maps to the specified mubi4 `instr_type`; integrity defaults and reserved `a_user` bits match the spec. Ignored AxCACHE/QOS/REGION values do not affect observable bridge behavior. | REQ-FUNC-008/011/012, REQ-INT-001 | ENV-LEGAL |
| F-RESET-001 | Assertion | During reset, all contractually reset outputs are zero; all outstanding internal slots/contexts are cleared; in-flight work is aborted without AXI completion. Use the approved reset sampling model. | REQ-RESET-001/002, SVA-012 | ENV-RESET |
| F-RESET-002 | Assertion + cover | A stale D beat after reset is treated as orphan only when its source is not outstanding in the new epoch; each such handshake produces one event in the following cycle. | REQ-RESET-003, REQ-ERR-005, ASM-004 | ENV-ORPHAN/RESET |
| F-PERF-001 | Bounded assertion + cover | Prove the documented first-request/response cycle latency and sustained one-beat-per-cycle conditions only under explicit free-slot, receiver-ready, and ideal-device response assumptions. Check the read reservation caveat in ASM-017. | REQ-PERF-001/002/003/005 | ENV-LEGAL, bounded scenario |

### 5.1 Complex sequence candidates

The following are candidate temporal forms, not promised syntax before source preflight: (a) VALID stall followed by handshake within a selected bounded window; (b) request acceptance, bounded TL A stall, A handshake, bounded D response delay, then AXI response; (c) two or more outstanding tagged requests followed by reverse-order D responses and same-ID ordered AXI retirement; (d) a multi-beat read burst represented by a bounded counter invariant plus RLAST endpoint checks; (e) reset followed by a bounded stale response and orphan event. Prefer a small stateful monitor/counter for protocol arithmetic over a giant sequence expansion.

Q3AFORMAL's current documented PDR profile supports finite delays, positive bounded consecutive repetition, linear `|->`/`|=>`, and guarded `$past` within bounded limits. It is not full SVA: PDR temporal windows are limited (currently documented up to 128 samples), unbounded delay/liveness is out of scope, and some delayed `$past`/assumption combinations are rejected. The exact syntax must pass the installed parser and property preflight before the test implementation is committed.

## 6. Coverage plan / Kế hoạch cover

Coverage goals are evidence that scenarios are reachable under the assumptions; cover success does not prove the corresponding safety property.

| Cover ID | Reachability goal |
|---|---|
| C-AXI-001 | AW, W, and AR each see short, medium, and long backpressure; AW-before-W and W-before-AW both occur. |
| C-TL-001 | A request is stalled for multiple cycles; D responses arrive with variable delay and in reordered tag order. |
| C-BURST-001 | INCR, FIXED, and every legal WRAP length; narrow and unaligned first beats; last beat and 4-KiB boundary cases. |
| C-MASK-001 | Full, partial, single-lane, non-contiguous, and zero WSTRB; both write opcodes are reachable. |
| C-ID-001 | Same-ID multiple outstanding requests; two distinct IDs outstanding; later different ID responds first; same-ID outputs remain ordered. |
| C-R-001 | One multi-beat R burst begins, experiences a stall, and ends at RLAST without interleaving another ID. |
| C-CAP-001 | Read and write slots reach full occupancy independently; one more request waits; retirement frees capacity. |
| C-ARB-001 | Read/write tie and single-requester cases under all three arbiter modes; exact bounded-priority boundary at limit 3 for read priority and limit 2 for write priority; limit-0 fixed-priority behavior. |
| C-ERR-001 | Read/write `d_error` at first, middle, and last beat; all illegal burst classes; wrong opcode; multiple orphan D handshakes including back-to-back beats with one event per handshake; WLAST early and missing. |
| C-RESET-001 | Reset in-flight read/write traffic, release to ready, and late response after reset. |
| C-USER-001 | Both values of `AxPROT[2]`; ignored sidebands vary while observable outputs remain functionally invariant. |

If a cover is `UNREACHABLE` or misses its bound, first inspect assumptions, property activation, chosen parameter values, and the RTL source model. Do not count an unreachable error injection as proof that error recovery works.

## 7. Proof and evidence workflow / Quy trình proof và evidence

1. **Input/source preflight:** collect the RTL directory, exact source order, include paths, defines, top module, and parameter values. Record tool version/build ID. Do not edit RTL.
2. **Compatibility inventory:** run Q3AFORMAL source/property discovery and identify unsupported syntax, widths, hierarchy, and assertion binding. Preserve the first failing command/log. Unsupported syntax is a tool-scope limitation unless the construct is documented as supported.
3. **Environment sanity:** prove assumptions are satisfiable; cover reset release, a legal request/response, each important antecedent, and each error profile. Review all assumptions for accidental exclusion of DUT behavior.
4. **Safety proof:** run PDR for inductive invariants/order/slot properties where supported; use BMC for bounded response/latency counterexamples and finite cover goals. Use k-induction only where its proof obligation is appropriate. No run is accepted solely because it exits successfully; inspect the JSON status and property result.
5. **Independent evidence check:** run `verify-pdr` for DRAT proof artifacts and `--verify-bundle <dir> --require-source-model` for a counterexample/witness bundle. Record source/model hashes and build identity.
6. **Waveform review:** retain the original bundle; open it with native GUI. Export VCD/HTML under the run's `waveforms/` directory where supported. For every confirmed RTL bug, create one permanent bug folder with exact command, JSON, logs, bundle, waveform, and concise analysis.
7. **Tool issue classification:** parser/lowering/replay/DRAT/bundle/GUI defects go into `reports/Q3AFORMAL_TOOL_ISSUES.md`, with minimal reproducer and proposed tool-side fix. Do not alter RTL to work around a tool issue without explicit user authorization.
8. **Final report:** report each property as PROVEN, COUNTEREXAMPLE, COVERED, UNREACHABLE, UNKNOWN, unsupported/not run; include assumptions, bounds, configuration, proof/checker evidence, and limitations. A counterexample is not automatically a design bug until replayed against the source and checked against the approved spec.

### 7.1 Acceptance criteria

- All approved must-prove safety properties have conclusive status and independently verified proof evidence where the engine produces it.
- Every critical assertion has a reachable activation/cover or an explicit explanation of why the scenario is excluded.
- Normal-operation assumptions are satisfiable, reviewed, and separated from deliberate malformed-response tests.
- Counterexamples are source-grounded and replayed; all tool-side errors are classified and reported separately.
- Every run is reproducible from its command, manifest, source hashes, parameter set, and Q3AFORMAL build ID.
- No RTL source file is modified. Unsupported RTL/SVA constructs and unproved configurations are listed as gaps, not silently reduced.

## 8. Decisions recorded / Quyết định đã ghi nhận

The user approved the original CFG-FORMAL and requested SVA subset for the G0 snapshot. The user later selected the live worktree and requested both RTL and specification be synchronized into this example. This revision is a refreshed-input draft and awaits sign-off; see `../reports/LIVE_SOURCE_REVIEW.md`. The original decision remains recorded in `G0_SIGNOFF.md` and archived with its exact inputs.

The following specification assumptions remain open and are not silently promoted to approved behavior: ASM-002, ASM-004, and ASM-006–017 (except where a newer normative requirement directly resolves the behavior). End-to-end liveness, simulation-only REQ-VER-001, asynchronous reset timing, and parameter configurations beyond CFG-FORMAL remain outside this Q3AFORMAL proof objective.

## 9. Current implementation and execution status / Trạng thái triển khai

- `../axi2tlul.q3a` selects the synchronized ten-file live RTL set. The active formal configuration must be reconciled with the live arbitration-limit configurations before sign-off.
- The active `axi2tlul_sva.sv` and `PROPERTY_INVENTORY.csv` are G0 artifacts. They are not yet a complete or approved verification set for the live inputs.
- `$bits(packed_signal)` support and its sized-cast use are installed; focused PDR/independent-certificate regressions passed at widths 3 and 5. These are tool regressions, not DUT evidence.
- The regular live RTL source-check/PDR path still stops at the arbiter asynchronous reset event list (`posedge i_clk or negedge i_rst_n`) before property elaboration. No DUT proof has completed.
- The earlier development event-mask wrapper was based on G0 and failed on unsupported/stale wrapper syntax. It must be regenerated from the live top-level interface and revalidated before use.
- No DUT proof, DUT counterexample, DUT DRAT certificate, live-source cover trace, or DUT waveform is available. The current status is `UNSUPPORTED/NOT RUN` for DUT properties, not PASS and not an RTL bug finding.
- No RTL file has been modified. After sign-off, update the live SVA and inventory, validate the development event-mask integration, then run proof, independent DRAT verification, cover, bundle replay, and waveform review. Preserve every run.