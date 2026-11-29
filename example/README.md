# AXI2TLUL Bridge — Q3AFORMAL Example

**Current verdict.** The example has independently checked safety proofs and replayed waveforms on the live RTL. Overall verification is **partial**. One replayed counterexample exposes a discrepancy if reset is required to erase stored read data. Full transaction accounting under arbitrary traffic, several performance bounds, and live-input sign-off are still open.

**Kết luận hiện tại.** Ví dụ đã có chứng chỉ an toàn được kiểm tra độc lập và waveform phát lại trên RTL live. Kết quả tổng thể là **kiểm chứng một phần**. Một phản ví dụ đã phát lại cho thấy RTL giữ dữ liệu đọc khi reset, khác với cách hiểu reset phải xóa cả dữ liệu đã lưu. Đối soát đầu-cuối với luồng giao dịch tùy ý, một số giới hạn hiệu năng và sign-off bộ đầu vào live vẫn còn mở.

[Verification report / Báo cáo chi tiết](reports/FORMAL_VERIFICATION_REPORT.md) · [Test plan / Kế hoạch](verification/FORMAL_VERIFICATION_TEST_PLAN.md) · [Property inventory / Danh mục](verification/PROPERTY_INVENTORY.csv) · [Tool issues / Vấn đề công cụ](reports/Q3AFORMAL_TOOL_ISSUES.md)

## Quick three-case demo / Ví dụ nhanh ba ca

The self-contained [`axi2tlul-three-case-demo/`](axi2tlul-three-case-demo/) folder preserves the curated PASS, COVER and expected FAIL cases, exact Windows x64 tool build, runnable Makefile/Python runner, RTL/specification inputs, replayable proof and waveform evidence, licenses, and [release validation record](axi2tlul-three-case-demo/RELEASE_VALIDATION.json). Use its README to run or inspect each case. Fresh rerun output is written under `runs/` and is git-ignored.

Thư mục [`axi2tlul-three-case-demo/`](axi2tlul-three-case-demo/) tự chứa ba ca PASS, COVER và FAIL dự kiến; đúng build Q3AFORMAL Windows x64; Makefile và Python runner; RTL/đặc tả; chứng chỉ proof và waveform phát lại; giấy phép và [biên bản xác nhận gói](axi2tlul-three-case-demo/RELEASE_VALIDATION.json). README trong thư mục hướng dẫn chạy và xem riêng từng ca. Kết quả chạy mới nằm dưới `runs/` và được Git bỏ qua.

## Archive policy / Quy ước lưu trữ

[`archive/g0-approved-20261129/`](archive/g0-approved-20261129/) is a frozen historical snapshot of the inputs and evidence approved at Gate G0. It remains in the source repository for audit and provenance, but it is **not** the current verification verdict and is **not** included in the installer or the curated example ZIP. Use this README and the three-case demo above for current results. Raw per-run outputs under `results/runs/` are local development artifacts, are git-ignored, and are not release assets.

[`archive/g0-approved-20261129/`](archive/g0-approved-20261129/) là snapshot lịch sử đã đóng băng của đầu vào và bằng chứng được duyệt tại Gate G0. Thư mục được giữ trong repo mã nguồn để truy vết và kiểm toán, nhưng **không** phải verdict hiện tại và **không** được đóng gói vào bộ cài hay ZIP ví dụ. Dùng README này và demo ba ca ở trên để xem kết quả hiện tại. Dữ liệu chạy thô trong `results/runs/` là dữ liệu phát triển cục bộ, được Git bỏ qua và không phải tài sản phát hành.

## Workflow / Quy trình

| Step / Bước | What the example does / Công việc |
|---|---|
| 1. Freeze inputs / Chốt đầu vào | The live specification and all ten Verilog/SystemVerilog RTL files match their synchronization SHA-256 values. The original Gate G0 approval and the approved snapshot are preserved. The refreshed live-input plan remains a draft pending sign-off. / Đặc tả và 10 tệp RTL live khớp SHA-256. Phê duyệt G0 áp dụng cho snapshot đã lưu. Kế hoạch theo đầu vào live còn chờ sign-off. [Input record](reports/LIVE_INPUT_SYNC_RECORD.json) · [G0 record](verification/G0_SIGNOFF.md) · [Live source review](reports/LIVE_SOURCE_REVIEW.md) |
| 2. Select a model / Chọn mô hình | Use the whole-bridge or focused `.q3a` manifest. The baseline `CFG-FORMAL` uses 32-bit data and addresses, one-bit AXI IDs, four slots and two ID contexts per direction, three-bit TileLink source tags, 18-bit A-user and array storage. Separate manifests exercise arbiter modes, wider fields and focused scenarios. / Chọn manifest toàn bridge hoặc theo khối và giữ đúng tham số, giả định, reset của ca chạy. |
| 3. Build the checks / Viết checker | SystemVerilog Assertions (SVA) use a separate bridge wrapper, environment assumptions and reference monitors. Checks map to plan IDs. Covers request concrete traces. / SVA và mô hình tham chiếu nằm trong `verification/`, tách khỏi RTL. Assertion kiểm tra hành vi, assumption ràng buộc môi trường và cover tìm waveform đạt kịch bản. |
| 4. Prove and verify / Chứng minh và xác minh | Run unbounded safety with Property Directed Reachability (PDR) or bounded checks with an explicit frame limit. Rebuild the model from source to revalidate a certificate. The standalone Deletion Resolution Asymmetric Tautology (DRAT) checker can validate initiation, consecution and safety separately. / Chạy proof an toàn hoặc kiểm tra hữu hạn, sau đó dựng lại mô hình và kiểm tra độc lập ba nghĩa vụ DRAT. |
| 5. Replay and debug / Phát lại và debug | Reopen cover and counterexample evidence against the saved model, then inspect native traces or Value Change Dump (VCD) waveforms. Preserve each run and record the checked scope by requirement. / Phát lại cover và phản ví dụ từ đầu vào đã lưu, kiểm tra waveform, giữ kết quả theo từng ca và cập nhật phạm vi theo yêu cầu. |

## SVA and results / Thống kê SVA và kết quả

### Current SVA sources / Mã SVA hiện tại

| Source group / Nhóm | Assert | Assume | Cover | Total / Tổng |
|---|---:|---:|---:|---:|
| Integrated Event Mask and Four-State checks / Wrapper và monitor toàn bridge | 113 | 19 | 96 | 228 |
| Focused arbiter, request and reorder buffer (ROB) harnesses / Harness theo khối | 54 | 3 | 27 | 84 |
| **Active development suite / Bộ phát triển đang dùng** | **167** | **22** | **123** | **312** |
| Separate legacy syntax fixture / Fixture cú pháp cũ | 23 | 3 | 9 | 35 |

Counts are declaration sites in `verification/*.sv`; manifests activate subsets through preprocessor flags. A declaration can run under multiple parameter sets. The syntax fixture uses a stub. Its 35 declarations are excluded from the active total and from DUT evidence.

Số trên đếm vị trí khai báo trong mã, kể cả các nhánh macro. Mỗi manifest kích hoạt một tập con và một assertion có thể chạy với nhiều cấu hình. Fixture cú pháp dùng stub, nên 35 khai báo của nó được thống kê riêng.

### Checked evidence / Bằng chứng đã xác minh

| Result / Kết quả | Count / Số lượng | Meaning / Cách đọc |
|---|---:|---|
| Unbounded assertion pass / Assertion được chứng minh | **187** | Distinct revalidated PDR certificate model and assertion pairs, spanning **84 assertion labels**. / Cặp mô hình và assertion đã xác minh lại, thuộc 84 tên assertion. |
| Bounded assertion pass / Assertion đạt trong giới hạn | **11** | Revalidated four-state proof cases spanning **7 assertion labels**. Other event-profile runs also report `BOUNDED_COMPLETE` at their recorded frame limits. / 11 ca proof bốn trạng thái đã xác minh lại, thuộc 7 tên assertion. Một số bài event cũng hoàn tất kiểm tra hữu hạn theo số frame đã ghi. |
| Cover reached and replayed / Cover đạt và phát lại | **185** | 179 Event Mask witnesses with closed assumptions and 6 Four-State witnesses replayed from source. / 179 waveform Event Mask đã đóng điều kiện giả định và 6 waveform Four-State đã phát lại từ nguồn. |
| Assertion counterexample replayed / Phản ví dụ đã phát lại | **5** | One reset-storage discrepancy, three out-of-contract read-ROB inputs and one superseded DREADY checker failure. / Một sai khác về dữ liệu lưu qua reset, ba ca đầu vào ngoài hợp đồng ROB đọc và một assertion DREADY cũ đã sửa. |

Evidence counts come from archived machine-readable results in [the live run tree](results/runs/axi2tlul-live-eventmask-20261129/), excluding tool-only probes. PDR counts deduplicate by certificate model hash plus property. Event witnesses require a matching solver verdict and closed-assumption replay, deduplicated by model, property, witness step, frame count and clock domain. Four-state proofs use the proof model hash, property and sample bound. Separate directed VCD replays and historical G0 runs sit outside these totals. Timeouts, unsupported inputs, resource limits and open-assumption witnesses remain inconclusive for coverage accounting.

Thống kê dựa trên log máy đọc được, loại lượt lặp, probe công cụ, snapshot G0 và replay VCD có kích thích định sẵn. `TIMEOUT`, `RESOURCE_LIMIT`, `UNSUPPORTED` và witness còn giả định mở được xem là chưa kết luận. Không lấy số lượt proof chia cho số khai báo để tính tỷ lệ pass.

**Plan coverage / Mức độ hoàn thành kế hoạch.** The 35 inventory rows comprise **8 proved**, **7 covered**, **19 partial**, and **1 environment-assumption row** (AXI input holds, recorded as `IMPLEMENTED_SYNTAX_ONLY`). These are plan rows, which often combine multiple SVA and configurations. / Trong 35 mục kế hoạch có **8 mục đã chứng minh**, **7 mục đã đạt cover**, **19 mục đạt một phần** và **1 mục giả định môi trường** về giữ ổn định đầu vào AXI. [Property inventory](verification/PROPERTY_INVENTORY.csv)

### What the checks established / Các hành vi đã kiểm chứng

| Area / Phạm vi | Evidence / Kết quả |
|---|---|
| AXI and TileLink handshakes | R/B and TileLink A hold VALID and payload across stalls. DREADY follows the reset schedule and accepts a response while AXI R or B is stalled. / R, B và A giữ VALID cùng payload khi stall. D nhận phản hồi dù R hoặc B đang stall. |
| Burst translation and capacity | Checked FIXED, INCR and WRAP address geometry, byte masks, tag allocation and reuse. Replayed a 256-beat transfer and a rejected 17-beat FIXED write. / Đã kiểm tra địa chỉ burst, mặt nạ byte và vòng đời tag. Waveform có burst 256 beat và FIXED 17 beat bị từ chối. |
| Ordering and error handling | Checked per-ID retirement and write BRESP from matching D completions, including wrong opcode on an issued tag. Replayed reverse D order for same and distinct AXI IDs. / Đã kiểm tra retire theo ID và BRESP từ đúng phản hồi D, kể cả sai opcode. |
| Reset and finite timing | Checked reset flush of control state, orphan classification and no stale completion before new ingress. X/Z payload checks reached sample index 4. Latency and throughput checks used the recorded finite traffic and device schedules. / Đã kiểm tra reset trạng thái điều khiển, phân loại orphan và kiểm tra X/Z đến mẫu 4. Kết quả hiệu năng áp dụng cho các kịch bản hữu hạn đã ghi. |

## Findings and open scope / Sai khác và phạm vi còn mở

| Item / Hạng mục | Current conclusion / Kết luận hiện tại |
|---|---|
| Reset and stored data / Reset và dữ liệu lưu | `RESET-SPEC-001` replayed. Array entry 0 retained `0xffffffff` across an asynchronous reset, while all 25 monitored outputs and transaction-control state cleared. This conflicts with a literal storage-erasure interpretation of `REQ-RESET-001`. The witness did not show protocol-visible leakage. / RAM giữ dữ liệu cũ nhưng đầu ra và trạng thái giao dịch vẫn về reset. Cần làm rõ yêu cầu có bao gồm xóa nội dung bộ nhớ. [Counterexample](results/bugs/RESET-SPEC-001-storage-retention/README.md) |
| Read ROB demand / Nhu cầu cấp slot đọc | Three standalone failures use `i_alloc_need=0`. The integrated bridge independently proved `1..4` for that interface in the tested configuration. / Ba phản ví dụ thuộc môi trường đầu vào ngoài hợp đồng của bridge. [ROB evidence](results/runs/axi2tlul-live-eventmask-20261129/rob-invariants/) |
| DREADY checker / Checker DREADY | The legacy second-cycle assertion incorrectly carried an obligation across another reset. Its witness replayed and the corrected reset-epoch assertions were proved. / Checker cũ giữ nhầm nghĩa vụ qua xung reset mới. Checker đã được sửa và chứng minh lại. [DREADY evidence](results/runs/axi2tlul-live-eventmask-20261129/d-ready-contract/) |
| Write response order / Thứ tự phản hồi ghi | The cross-ID waveform permits a later BID to complete first, consistent with `DEC-015` and `REQ-FUNC-009`. The phrase “every earlier slot” in `REQ-FUNC-016` needs clarification about the same-ID context. / Waveform cho thấy burst khác ID có thể vượt nhau. Cần làm rõ phạm vi “every earlier slot”. [Write ordering and error proofs](results/runs/axi2tlul-live-eventmask-20261129/write-error-lineage/) |
| Remaining verification / Phần kiểm chứng còn thiếu | Open areas include general end-to-end read/write accounting across arbitrary traffic, full context lifecycle, X/Z beyond the checked sample bound, and generalized latency/throughput. A stale D reply with the same tag as a newly pending request requires a system reset contract. Physical reset timing, arbitrary parameter combinations and unbounded liveness are outside the assessed scope. / Chưa chốt luồng tổng quát, vòng đời context, X/Z ở độ sâu lớn hơn, hiệu năng tổng quát và trường hợp D cũ trùng tag mới. |
| Q3AFORMAL limitations / Giới hạn công cụ | Development profiles resolved the tested asynchronous reset, hierarchical read and four-state array blockers. The ordinary Phase 0 profile still rejects this asynchronous event list. Full-bridge unguided PDR and some longer or wider queries hit time or proof-size limits. Checked guided proofs and smaller submodels have explicit scopes. / Dùng bản development cho RTL này. Các log riêng ghi giới hạn frontend, timeout và giới hạn DRAT. [Tool-issue report](reports/Q3AFORMAL_TOOL_ISSUES.md) |

The original specification and ten RTL files were preserved. / Đặc tả và 10 tệp RTL gốc được giữ nguyên.

## Reproduce / Chạy lại

Use the Event Mask development build on `PATH` and run from `example/`. Use a fresh evidence directory for each attempt. The verification and GUI commands reopen an existing result. / Dùng bản development có Event Mask, chạy từ `example/` và tạo thư mục bằng chứng mới cho mỗi lượt. Lệnh xác minh và GUI mở lại kết quả đã lưu.

```powershell
q3aformal-sourcecheck.exe --version
$proof = ".\results\runs\readme-a-valid-proof"
q3aformal-sourcecheck.exe dev-prove-events .\axi2tlul-eventmask.q3a --property u_sva.as_tl_a_valid_stable --output-dir $proof
$checked = q3aformal-sourcecheck.exe dev-verify-event-proof .\axi2tlul-eventmask.q3a --property u_sva.as_tl_a_valid_stable --evidence-dir $proof | ConvertFrom-Json
$checked.status
foreach ($kind in "initiation", "consecution", "safety") {
    q3aformal-proofcheck.exe --check-drat "$proof\$kind.cnf" "$proof\$kind.q3adrat" --model-sha256 $checked.certificate_model_sha256 --query-kind "pdr-$kind"
}

$waves = ".\results\runs\readme-reset-waves"
q3aformal-sourcecheck.exe dev-check-events .\axi2tlul-eventmask.q3a --property u_sva.c_reset_release --output-dir $waves --frames 3
q3aformal-sourcecheck.exe dev-verify-events .\axi2tlul-eventmask.q3a --property u_sva.c_reset_release --evidence-dir $waves
q3aformal-sourcecheck.exe dev-gui-events .\axi2tlul-eventmask.q3a --property u_sva.c_reset_release --evidence-dir $waves
```

Expected proof statuses are `PROVEN` and `PROOF_REVALIDATED`. The cover should report `COVERED` and then `REVALIDATED` with `open_assumption: false`. Read the JSON verdict for each check. In this profile a replayed `FAIL` can return exit code 0, and a finite `BOUNDED_COMPLETE` can return exit code 1.

Proof kỳ vọng `PROVEN` rồi `PROOF_REVALIDATED`. Cover kỳ vọng `COVERED`, sau đó `REVALIDATED` cùng `open_assumption: false`. Đọc trạng thái JSON để kết luận, vì mã thoát tiến trình không biểu thị pass/fail của assertion.

With GNU Make and a compatible shell, `make help` lists proof, bounded check, replay, GUI and VCD targets. The default event manifest is `axi2tlul-eventmask.q3a`. Set `EVENT_PROJECT` for targeted checks and pass the same `INVARIANT` on proof revalidation.

Với GNU Make và shell tương thích, dùng `make help`. Chọn manifest bằng `EVENT_PROJECT`, chọn thư mục mới bằng `CASE` và truyền lại cùng `INVARIANT` khi xác minh proof có chỉ định bất biến.

```sh
make event-prove EVENT_PROJECT=axi2tlul-write-beat-accounting.q3a PROPERTY=as_write_final_allocation_counts_awlen INVARIANT=write_beat_sequence_invariant CASE=results/runs/awlen-proof
make event-verify-proof EVENT_PROJECT=axi2tlul-write-beat-accounting.q3a PROPERTY=as_write_final_allocation_counts_awlen INVARIANT=write_beat_sequence_invariant CASE=results/runs/awlen-proof
make event-check EVENT_PROJECT=axi2tlul-write-error-lineage-distinct-ids.q3a PROPERTY=u_sva.c_distinct_id_write_b_overtakes_incomplete_older FRAMES=16 CASE=results/runs/write-overtake
make event-replay EVENT_PROJECT=axi2tlul-write-error-lineage-distinct-ids.q3a PROPERTY=u_sva.c_distinct_id_write_b_overtakes_incomplete_older CASE=results/runs/write-overtake
make event-gui EVENT_PROJECT=axi2tlul-write-error-lineage-distinct-ids.q3a PROPERTY=u_sva.c_distinct_id_write_b_overtakes_incomplete_older CASE=results/runs/write-overtake
```

## Files and evidence / Cấu trúc tệp

| Path | Contents / Nội dung |
|---|---|
| [`design/`](design/) | Live specification, exact RTL inputs and source list / Đặc tả live, RTL gốc và filelist. |
| [`verification/`](verification/) | Test plan, gate record, inventory, SVA, reference monitors and syntax fixture / Kế hoạch, biên bản, danh mục, SVA và mô hình tham chiếu. |
| [`Makefile`](Makefile), `*.q3a` | Run commands and parameterized source manifests / Lệnh chạy và manifest theo cấu hình. |
| [`reports/`](reports/) | Verification verdicts, live input review and tool issues / Báo cáo kết quả, rà soát đầu vào và lỗi công cụ. |
| [`results/runs/`](results/runs/), [`results/bugs/`](results/bugs/) | Frozen inputs, run logs, proof clauses, DRAT certificates and retained traces / Snapshot, log, chứng chỉ và waveform đã lưu. |
| [`archive/g0-approved-20261129/`](archive/g0-approved-20261129/) | Original approved inputs and historical results / Đầu vào đã duyệt và kết quả G0. |

See the [Q3AFORMAL User Guide](../q3aformal/USER_GUIDE.md) for CLI, native debug GUI, and VCD details. / Xem User Guide để biết thêm về CLI, GUI native và VCD.
