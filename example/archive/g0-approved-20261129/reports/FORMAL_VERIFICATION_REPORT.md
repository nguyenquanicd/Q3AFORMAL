# AXI2TLUL Bridge — Q3AFORMAL Formal Verification Report

**Report date:** 2026-11-29  
**Specification:** `design/AXI2TLUL_Bridge_Design_Specification.md`, supplied refreshed copy  
**Approved plan:** Revision 0.3, G0 approval recorded in `verification/G0_SIGNOFF.md`  
**RTL edits in this task:** None. The ten-file example snapshot matched its supplied source during the initial copy. A later recheck against the live source worktree now finds 7/10 files equal and 3/10 different (`arb`, `rd_rob`, `top`); the changes are in the live source worktree, not edits made to the retained example snapshot. The G0-approved snapshot remains intact pending a source-version decision. See `Q3AFORMAL_TOOL_ISSUES.md` and `results/runs/run-rtl-formal-bits-support-20261129-120300/rtl-source-parity-final.json`.

## Executive result

**DUT formal verification did not complete.** The updated and installed frontend now accepts the RTL's `$bits(w_rd_src)` / `$bits(w_wr_src)` sized casts. The real project then stops at `m_vlsit_axi2tlul_arb.sv:203:33`, where the P0 profile rejects `always_ff @(posedge clock, negedge reset)`. PDR still does not start. This is reported as `UNSUPPORTED`, not as a pass, counterexample, or RTL design bug.

**Chưa hoàn tất formal verification cho DUT.** Frontend mới đã nhận các sized cast dùng `$bits(w_rd_src)` / `$bits(w_wr_src)`. Project thật sau đó dừng tại `m_vlsit_axi2tlul_arb.sv:203:33` vì profile P0 chưa hỗ trợ `always_ff @(posedge clock, negedge reset)`. PDR chưa khởi chạy. Kết quả là `UNSUPPORTED`, không phải pass, counterexample hay lỗi thiết kế RTL.

## Work completed / Công việc đã hoàn tất

- Recorded user approval of CFG-FORMAL and the SVA scope at G0.
- Copied all ten RTL files from the supplied source list into `design/rtl`; SHA-256 matched 10/10 files. Original and copied RTL were not edited.
- Created `axi2tlul.q3a` with 32-bit data/address, AXI ID width 1, four read/write slots, two read/write ID contexts, TL source width 3, A-user width 18, array storage, and arbiter mode 0. Modes 1 and 2 remain to be separately elaborated.
- Authored 35 SVA records: 3 AXI input-stability assumptions, 23 assertions, and 9 cover declarations. Q3AFORMAL property discovery on `axi2tlul_sva_syntax.q3a` returned exit code 0 and enumerated the records. This is only a syntax/interface check because that project uses an unconstrained stub instead of the DUT.
- Extended Q3AFORMAL to resolve direct packed-signal `$bits` queries in sized casts, added parameterized PDR regression tests at widths 3 and 5, and retained a supplementary development-profile test for function-local packed signals.
- Installed the updated R17 executable after saving the previous executable and its hash. The installed build identity and rollback copy are recorded under `results/runs/run-rtl-formal-bits-support-20261129-120300/`.
- Re-ran the real RTL source/property discovery and PDR on the installed executable. Both pass the `$bits` locations and now stop before model construction at the asynchronous reset event control. Exact commands and logs are retained in the new run folder.

## Formal run record / Bản ghi lệnh

| Run | Command/result | Meaning |
|---|---|---|
| `results/runs/run-rtl-formal-preflight-20261129-101427-da58490c/` | Real project `properties`: exit 2; diagnostic `$bits requires a supported packed data type`. Syntax-only properties: exit 0, 33 records at that earlier SVA revision. | Initial source/property preflight; earlier SVA revision. |
| `results/runs/run-rtl-formal-attempt-20261129-101654-519dd71d/` | First PDR invocation was rejected because `--timeout-ms` was placed after engine options. | CLI usage error, not a design or tool defect; retained for audit. |
| `results/runs/run-rtl-formal-attempt-20261129-101709-9404958c/` | Corrected PDR command: exit 2, status `UNSUPPORTED`, parse diagnostic at `m_vlsit_axi2tlul_arb.sv:139:28`. | PDR did not start; no proof or DRAT artifact exists. |
| `results/runs/run-rtl-formal-bits-support-20261129-120300/` | Updated installed build: two `$bits` casts are accepted; actual project property discovery and PDR now stop at `m_vlsit_axi2tlul_arb.sv:203:33` on asynchronous reset. | `$bits` blocker resolved. DUT proof still did not start; no DUT proof, DRAT, counterexample, or waveform exists. The installed-build PDR smoke test for `$bits(signal)` is `PROVEN` and both certificates are independently revalidated at widths 3 and 5. |

The latest source-worktree comparison is not a proof input update: 7/10 RTL files match the G0 snapshot; the `arb`, `rd_rob`, and `top` files differ. Those deltas affect arbitration parameters and read-error data behavior. The formal runs in this report use only the retained G0 snapshot. The current worktree changes are uncommitted; reconcile the specification, RTL and approved plan before replacing the verification input.

Installed tool build: `642cbd95bdfdded0de2baba9619540152da7a134158c590dee2cf3ebffd80c5e`. The previous executable is preserved in the new run folder for rollback. No formal engine memory peak was measured because the DUT engine never launched. No DUT waveform or GUI replay could be produced. See `Q3AFORMAL_TOOL_ISSUES.md` for the resolved `$bits` issue and the still-open asynchronous-reset limitation.

## Implemented SVA versus plan / Đối chiếu SVA với plan

The exact mapping is in `verification/PROPERTY_INVENTORY.csv`. The current SVA source checks channel stability, response encodings, TL-UL opcode/parameter, blanked Get data, user encoding/integrity defaults, size/alignment, mask shape, tag direction, sampled reset outputs, and DREADY release behavior. It also declares basic handshake/stall/reset covers.

The plan is **not fully implemented**. Major unimplemented obligations include transaction-level read/write burst accounting, full INCR/FIXED/WRAP address checking, WSTRB-to-request correlation, outstanding-tag uniqueness/reuse, ID ordering and response reordering, slot/context occupancy, R-burst non-interleaving, three-mode arbitration, TL error/wrong-opcode/orphan recovery, WLAST/AWLEN mismatch, stale responses after reset, and end-to-end bounded performance. No property in this report is marked proven or covered on the DUT.

SVA source hiện kiểm tra ổn định channel, encoding response, opcode/parameter TL-UL, dữ liệu Get mặc định, encoding user/integrity, size/alignment, hình dạng mask, direction bit của tag, một phần reset và DREADY; đồng thời khai báo cover handshake/stall/reset cơ bản.

Plan **chưa được triển khai đầy đủ**. Các phần lớn còn thiếu gồm đếm burst read/write theo giao dịch, địa chỉ INCR/FIXED/WRAP, liên hệ WSTRB với request, tính duy nhất/tái sử dụng tag, thứ tự ID/reorder, occupancy slot/context, không xen kẽ R burst, ba mode arbitration, lỗi TL/wrong-opcode/orphan, WLAST/AWLEN, response cũ sau reset và performance có giới hạn. Không property nào trong report được đánh dấu proven hoặc covered trên DUT.

## Specification assumptions and scope

ASM-002, ASM-004, and ASM-006–017 remain explicitly open unless a newer normative requirement already resolves the behavior. The current proof attempt did not reach these properties. End-to-end liveness and simulation-only REQ-VER-001 are outside the approved Q3AFORMAL objective. The intended proof configuration is one 32-bit CFG-FORMAL instance; it does not establish support for every legal IP parameter.

ASM-002, ASM-004 và ASM-006–017 vẫn được giữ trạng thái mở trừ khi yêu cầu quy phạm mới đã giải quyết rõ hành vi. Lượt thử hiện tại chưa chạy đến các property này. Liveness end-to-end và REQ-VER-001 chỉ dành cho simulation nằm ngoài mục tiêu Q3AFORMAL đã duyệt. Cấu hình dự kiến là một instance CFG-FORMAL 32-bit; không chứng minh mọi parameter hợp lệ của IP.

## Next technical action

For the currently approved G0 snapshot, the next blocker is native Q3AFORMAL support for the single-clock asynchronous-reset process. Model asynchronous assertion and reset-dominant updates in the approved profile, add reset-event conformance regressions, and preserve the RTL unchanged. The live source worktree also contains uncommitted differences that require a separate input-version decision. After both source and profile scope are settled, rerun source discovery, complete the missing plan-grounded property set, run covers and PDR/BMC by separate arbiter configuration, verify proof certificates and replay bundles, and save reviewed waveforms. Until those steps pass, the AXI2TLUL DUT has no Q3AFORMAL proof verdict.

Bước tiếp theo là hỗ trợ native process reset bất đồng bộ một clock. Mô hình hóa assertion bất đồng bộ và cập nhật ưu tiên reset trong profile đã duyệt; thêm regression cho reset event và giữ nguyên RTL. Sau đó chạy lại source discovery, hoàn tất bộ property theo plan, chạy cover và PDR/BMC theo từng mode arbiter, kiểm tra proof certificate/replay bundle và lưu waveform. Cho đến khi các bước này đạt, DUT AXI2TLUL chưa có verdict proof từ Q3AFORMAL.
