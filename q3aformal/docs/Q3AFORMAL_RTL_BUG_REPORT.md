# Báo cáo lỗi RTL / RTL defect report

## IBEX-RTL-001 — Giá trị chưa reset của writeback đi vào địa chỉ fetch

| Hạng mục | Kết quả |
|---|---|
| **Trạng thái** | Tái hiện và phát lại được trong mô hình SystemVerilog bốn trạng thái |
| **Mức độ đề xuất** | Cao trong cấu hình bị ảnh hưởng vì lỗi xuất hiện trên địa chỉ của một yêu cầu instruction fetch ngay sau khởi động |
| **Cấu hình đã kiểm tra** | `SecureIbex=1`, `WritebackStage=1`, `ResetAll=0`, `DummyInstructions=1`, `FPV_ON=1` |
| **Assertion gốc** | `dut.if_stage_i.IbexInstrAddrUnknown` |
| **Phạm vi** | Snapshot Secure Ibex và môi trường bus của hai manifest bên dưới. RTL thiết kế được giữ nguyên. |

### Kỳ vọng và kết quả

Khi `instr_req_o == 1`, cả 32 bit của `instr_addr_o` phải xác định. Khi tầng writeback (WB) đang rỗng, tín hiệu đếm nghỉ hưu suy đoán của tầng này phải phản ánh rằng chưa có lệnh hợp lệ để cộng vào bộ đếm lệnh đã nghỉ hưu `minstret`.

Ở mẫu 5, Q3AFORMAL trả `COUNTEREXAMPLE`. Trong trace, `instr_req_o=1` và `instr_addr_o=xxxxxxxxxxxxxxxxxxxxxxxxxxxxxx00`. Chạy lại witness từ mô hình nguồn trả cùng phản ví dụ với `witness_revalidated=true`. Reset đã nhả từ mẫu 1. Môi trường yêu cầu đầu vào bus được dùng là giá trị xác định, chỉ có tối đa một request đang chờ cho mỗi cổng, và cho phép grant mới cùng mẫu với response của request cũ.

### Tệp, dòng và RTL liên quan

Các dòng dưới đây được xác định trên [snapshot dùng để chạy](../build/full-cli-regression-final/writeback-resetall-fixture-check/).

| Vai trò | Tệp và dòng | Quan sát |
|---|---|---|
| Khởi tạo bit hợp lệ của WB | [ibex_wb_stage.sv, dòng 95–101](../build/full-cli-regression-final/writeback-resetall-fixture-check/ibex_wb_stage.sv) | Reset đưa `wb_valid_q` về 0. |
| **Nguồn nghi ngờ chính** | [ibex_wb_stage.sv, dòng 103–136 và 158–159](../build/full-cli-regression-final/writeback-resetall-fixture-check/ibex_wb_stage.sv) | Nhánh `ResetAll=0` chỉ ghi `wb_count_q` khi `en_wb_i=1`. Tín hiệu suy đoán lấy `wb_count_q` trực tiếp, trong khi trace cho thấy WB đang rỗng. |
| Đường nối tín hiệu suy đoán | [ibex_core.sv, dòng 835 và 1150](../build/full-cli-regression-final/writeback-resetall-fixture-check/ibex_core.sv) | `perf_instr_ret_wb_spec` nối từ WB vào `instr_ret_spec_i` của khối thanh ghi. |
| X lọt vào dữ liệu Control and Status Register (CSR) | [ibex_cs_registers.sv, dòng 483–494 và 1366](../build/full-cli-regression-final/writeback-resetall-fixture-check/ibex_cs_registers.sv) | Bộ chọn dùng tín hiệu suy đoán để chọn `minstret_next` hoặc `minstret_raw`. Hai giá trị khác nhau ở bit thấp nhất. |
| Chuyển tiếp dữ liệu sang lệnh nhảy | [ibex_wb_stage.sv, dòng 167](../build/full-cli-regression-final/writeback-resetall-fixture-check/ibex_wb_stage.sv) và [ibex_id_stage.sv, dòng 993](../build/full-cli-regression-final/writeback-resetall-fixture-check/ibex_id_stage.sv) | Kết quả CSR được chuyển tiếp từ WB vào toán hạng của lệnh `JALR` khi thanh ghi nguồn khớp. |
| Điểm quan sát cuối | [ibex_if_stage.sv, dòng 208–210 và 809](../build/full-cli-regression-final/writeback-resetall-fixture-check/ibex_if_stage.sv) | `PC_JUMP` chọn đích nhảy. Assertion gốc bắt địa chỉ fetch có X. |

**Logic nghi ngờ trong `ibex_wb_stage.sv`**

```systemverilog
// ResetAll=0 branch, lines 123–135, relevant statements
always_ff @(posedge clk_i) begin
  if (en_wb_i) begin
    // Other writeback registers are assigned here.
    wb_count_q <= instr_perf_count_id_i;
  end
end

// Lines 158–159
assign perf_instr_ret_wb_spec_o = wb_count_q;
assign perf_instr_ret_compressed_wb_spec_o =
    perf_instr_ret_wb_spec_o & wb_compressed_q;
```

**Điểm tiếp nhận trong `ibex_cs_registers.sv:1366`**

```systemverilog
assign mhpmcounter[2] =
    instr_ret_spec_i & ~mcountinhibit[2] ? minstret_next : minstret_raw;
```

### Kịch bản tái hiện

| Mẫu | Giao dịch và tín hiệu quan sát |
|---:|---|
| 0 | Giữ reset mức thấp. |
| 1–2 | Nhả reset. Fetch từ `0x80000080`, có grant ở mẫu 2. `wb_valid_q=0`, `wb_count_q=X`. |
| 3 | Bus trả lệnh hợp lệ `0xB02069F3`, tức `CSRRSI x19, minstret, 0`. |
| 4 | Lệnh đọc `minstret` ở tầng decode. `wb_valid_q=0`, `wb_count_q=X`, `perf_instr_ret_wb_spec=X`, `minstret_raw=0`, `minstret_next=1`. Kết quả đọc là `32'b0000000000000000000000000000000x`. Cùng mẫu, bus trả `0xFF398FE7`, tức `JALR x31, -13(x19)`. Hai response lệnh này đều có `instr_err_i=0`. |
| 5 | Lệnh `JALR` lấy `x19` từ WB qua đường forwarding. Giá trị X lan qua phép tính đích nhảy. `pc_set=1`, mux chọn `PC_JUMP`, và `instr_req_o=1` với địa chỉ `xxxxxxxxxxxxxxxxxxxxxxxxxxxxxx00`. `instr_err_i` ở mẫu này là 1 cho response cùng mẫu, sau khi giá trị X đã xuất hiện ở CSR ở mẫu 4. |

### Nguyên nhân và tác động

`wb_count_q` không có giá trị biết trước sau reset trong nhánh `ResetAll=0`. Việc bỏ reset cho một thanh ghi dữ liệu có thể hợp lệ nếu tất cả nơi dùng giá trị đều được chặn bằng bit hợp lệ. Ở đây, `wb_valid_q=0` không chặn đường đếm suy đoán. Khi hai nhánh mux lần lượt là 0 và 1, điều kiện X tạo X ở bit thấp nhất. Kết quả đó đến địa chỉ fetch qua đường CSR, WB forwarding và `JALR`. Nguyên nhân được khoanh ở nguồn dữ liệu và đường lan truyền trên RTL; assertion trong khối fetch là nơi phát hiện.

Trong phần cứng hai trạng thái, giá trị khởi tạo thực tế của bit WB có thể dẫn đến việc cộng suy đoán thêm một lệnh khi WB rỗng. Đây là hệ quả suy ra từ RTL. Chưa có mô phỏng độc lập hoặc bằng chứng phần cứng cho sai số `minstret` hay một địa chỉ nhảy cụ thể trong trường hợp hai trạng thái. Báo cáo này xác nhận phản ví dụ bốn trạng thái trong cấu hình đã thử.

### Đối chiếu có kiểm soát

Cả hai lượt replay sau dùng **cùng một tệp stimulus** với SHA-256 `122b48cdb167d699ab28c8917933ebc0529754e43787f67de231f13ca0e42a25`. Cùng một assertion có bốn nghĩa vụ được kiểm tra và không còn nghĩa vụ đang chờ ở cuối trace.

| Biến thể | Mẫu 4, lúc đọc CSR | Mẫu 5, lúc phát request | Kết quả của assertion đích |
|---|---|---|---|
| `ResetAll=0` | `wb_count_q=X`, CSR có một bit X | Địa chỉ có 30 bit X | Thất bại ở mẫu 5 |
| `ResetAll=1` | `wb_count_q=0`, CSR trả 0 | Địa chỉ `0xFFFFFFF0` | Không thất bại trên cùng stimulus |

Lượt tìm kiếm độc lập với `ResetAll=1` trả `RESOURCE_LIMIT`; lượt đó chưa kết luận về mọi đầu vào. Kết quả A/B ở trên là replay cùng stimulus. `ResetAll=1` reset nhiều thanh ghi nên đây là kiểm tra đối chứng của cấu hình, còn việc chỉ ra `wb_count_q` dựa trên đường truyền tín hiệu và giá trị quan sát từng mẫu.

### Tái tạo và bằng chứng

Chạy từ thư mục gốc Q3AFORMAL bằng Windows PowerShell. Hai manifest dùng cùng snapshot và chỉ khác thiết lập `ResetAll`.

- Build ID `94ec40e19099a6462e1dd9c4e816d811f75e1b2ea0c3d7c453ded76b727161c5`.
- SHA-256 manifest `ResetAll=0` là `704466d92f9e850237c6a11786222bb0ef2acd13b85b1803f4596dabe50d57fb`.
- SHA-256 manifest `ResetAll=1` là `f9bca0ca9cedf2d983f6d340b06cd81f8e4c290c0a02f876cc661da1b3ec9462`.
- SHA-256 của `ibex_wb_stage.sv` là `065f43ac0c6ec08255e4b1fa82334a25eb49d841dd06e16c3630abfebf3fb444`.

```powershell
$q3a = '.\q3aformal\build\can-o2-watch-grow\root-watch\q3aformal-sourcecheck.exe'
$fixtures = '.\q3aformal\build\full-cli-regression-final\writeback-resetall-fixture-check'
$out = '.\q3aformal\build\secure-ibex-instr-address-repro'
$property = 'dut.if_stage_i.IbexInstrAddrUnknown'

& $q3a dev-prove-four-state "$fixtures\writeback-resetall-reset0.q3a" `
  --property $property --steps 5 --assume-binary-async-reset `
  --save-witness --evidence-dir $out --timeout-ms 300000 --memory-mib 4096

& $q3a dev-verify-four-state "$fixtures\writeback-resetall-reset0.q3a" `
  --property $property --steps 5 --assume-binary-async-reset `
  --evidence-dir $out --timeout-ms 300000 --memory-mib 4096
```

- [Phản ví dụ gốc](../build/can-o2-watch-grow/root-watch/ibex-qualification/witness/counterexample.q3awitness) và [kết quả replay](../build/can-o2-watch-grow/root-watch/ibex-qualification/replay.stdout).
- [Stimulus A/B](../build/can-o2-watch-grow/root-watch/ibex-qualification/instr-address-identical-inputs.stimulus), waveform [ResetAll=0](../build/can-o2-watch-grow/root-watch/ibex-qualification/reset0-identical-inputs.vcd) và [ResetAll=1](../build/can-o2-watch-grow/root-watch/ibex-qualification/reset1-identical-inputs.vcd).
- [Bảng trích tín hiệu từ waveform](../build/can-o2-watch-grow/root-watch/ibex-qualification/instr-address-audit.json) và [log so sánh formal độc lập](../build/can-o2-watch-grow/root-watch/ibex-qualification/compare.stdout).

### Hướng xử lý để chủ sở hữu RTL đánh giá

Đánh giá việc chặn giá trị đếm suy đoán bằng `wb_valid_q` hoặc reset riêng bit điều khiển đếm. Nếu chặn bằng `wb_valid_q`, xác minh ca WB rỗng sau reset và sau khi drain, đồng thời giữ giá trị suy đoán cho lệnh hợp lệ đang ở WB. Chạy lại trace này, thêm assertion chuyên biệt cho việc đọc `minstret` khi WB rỗng, và kiểm tra cả bộ đếm lệnh nén. Báo cáo chưa áp dụng thay đổi RTL.

### English summary

A replay-validated secure Ibex counterexample shows an unknown instruction fetch address at sample 5 with `WritebackStage=1` and `ResetAll=0`. The empty writeback stage exposes an unreset `wb_count_q` as a speculative retirement count. The value contaminates a `minstret` read, reaches the next `JALR` through forwarding, and triggers the original `IbexInstrAddrUnknown` assertion. The same stimulus passes that assertion with `ResetAll=1`. The independent `ResetAll=1` search reached its resource limit. The design sources were left intact.

### Đối chiếu trên bản Windows đã cài / Installed Windows recheck

Bản build `5be477c7f9ebbf6a027a096165912d3101ccb802c61d335edbbdc6cc943e01e6` dựng lại đúng mô hình Secure Ibex `FPV_ON=1`, `ResetAll=0` và phát lại cả năm phản ví dụ gốc ở giới hạn 5 bước. Trong cả năm waveform, mẫu 4 đọc CSR `0xB02` (`MINSTRET`) khi `wb_count_q=X`. Mẫu 5 vi phạm assertion tương ứng. Kết quả tái hiện cùng đường lan truyền giá trị chưa khởi tạo đã mô tả ở trên. Phạm vi kết luận là snapshot và cấu hình đã kiểm tra.

The installed Windows build regenerated the same Secure Ibex model and replayed all five previous counterexamples at the five-step bound. All five waveforms show `wb_count_q=X` while the design reads CSR `0xB02` (`MINSTRET`) at sample 4. The named assertion fails at sample 5. The archived waveform hashes and sampled values are recorded in `known-counterexample-triage.json`.

| Assertion | RTL và dòng / RTL and line | Quan sát ở mẫu 5 / Observation at sample 5 |
| --- | --- | --- |
| `IbexInstrAddrUnknown` | `ibex_if_stage.sv:809` | Địa chỉ fetch có X khi `instr_req_o` hoạt động / Unknown fetch address during a request. |
| `IbexBranchDecisionValid` | `ibex_id_stage.sv:1128` | Quyết định nhánh có X / Unknown branch decision. |
| `IbexDataOffsetKnown` | `ibex_load_store_unit.sv:611` | Offset của truy cập bộ nhớ có X / Unknown data offset. |
| `IbexDataAddrUnknown` | `ibex_load_store_unit.sv:619` | Địa chỉ dữ liệu có X khi gửi yêu cầu / Unknown data address during a request. |
| `IbexCsrWdataIntKnown` | `ibex_core.sv:1170` | Dữ liệu ghi CSR nội bộ có X / Unknown internal CSR write data. |

## CANFD-RTL-001 — Chân phát giữ mức dominant sau khi EML báo bus-off

| Hạng mục | Kết quả |
|---|---|
| Trạng thái | Tái hiện ở fixture ghép EML, BSP và bộ định tuyến chân CAN. Ca hệ thống `m_canfd_top` đã quan sát cho kết quả recessive tại cả 128 mẫu kể từ bus-off. Phạm vi các kích thích khác trên toàn bộ top vẫn mở. |
| Yêu cầu | `REQ-ERR-003` và `REQ-ERR-007` yêu cầu nút dừng hoạt động trên bus khi bus-off. Trên đường phát này, mức `1` là recessive và mức `0` là dominant. |
| Phạm vi | Dùng nguyên RTL của Error Management Logic (EML), Bit Stream Processor (BSP) và `m_canfd_pwr` từ snapshot CAN FD. Fixture tự cấp các xung đếm lỗi phát vào EML, đồng thời giữ `init=0` trong cửa sổ quan sát. Nó không dựng lại nguồn lỗi giao thức từ bộ điều khiển hoàn chỉnh hoặc đường vòng bus-off qua miền thanh ghi. |

### Kịch bản và kết quả

Sau reset, fixture cấp các mẫu bus recessive và yêu cầu một khung phát. BSP đã đưa chân chính xuống mức dominant. Các xung lỗi được cấp cho EML làm Transmit Error Counter (TEC) đi từ 248 lên 256. Không có `tx_point` mới trong hai mẫu sau khi `bus_off` bật, và `init` vẫn ở mức `0`.

| Bước toàn cục | TEC | `bus_off` | `init` | `tx_point` | `can_tx` | `can_tx_b` |
|---:|---:|---:|---:|---:|---:|---:|
| 34 | 248 | 0 | 0 | 0 | 0 | 1 |
| 35 | 256 | 1 | 0 | 0 | 0 | 1 |
| 36 | 256 | 1 | 0 | 0 | 0 | 1 |

Q3AFORMAL trả `COVERED` cho chuỗi trên ở bước 36. Bản build trước trả `REVALIDATED`, và phép đọc độc lập waveform xác nhận các giá trị trong bảng. Một fixture cổng riêng nhận `bus_off` từ bên ngoài cho `FAIL` ở assertion `p_busoff_pin_recessive` và đã phát lại được phản ví dụ. Cùng bộ RTL, hai chứng chỉ đã được kiểm tra lại cho nhánh chặn nhận khung mới khi bus-off và nhánh đưa chân về recessive sau khi BSP lấy mẫu INIT. Hai nhánh này làm rõ điều kiện xảy ra vấn đề.

### Tệp, dòng và logic cần kiểm tra

| Tệp | Quan sát |
|---|---|
| [m_canfd_eml.sv:231](../build/can-optimization-baseline/top-snapshot/016_CAN_Controller/rtl/m_canfd_eml.sv#L231) | `o_bus_off` được suy ra trực tiếp từ ngưỡng TEC. |
| [m_canfd_bsp.sv:714](../build/can-optimization-baseline/top-snapshot/016_CAN_Controller/rtl/m_canfd_bsp.sv#L714) | `i_bus_off` đặt bit phát dự kiến thành recessive. |
| [m_canfd_bsp.sv:1684](../build/can-optimization-baseline/top-snapshot/016_CAN_Controller/rtl/m_canfd_bsp.sv#L1684) | Thanh ghi bit đang phát chỉ được đưa về recessive bởi INIT, điều kiện CDC chưa sẵn sàng hoặc giá trị lấy tại `i_tx_point`. Giữa hai transmit point, bus-off có thể bật trong khi thanh ghi vẫn giữ bit dominant. |
| [m_canfd_bsp.sv:741](../build/can-optimization-baseline/top-snapshot/016_CAN_Controller/rtl/m_canfd_bsp.sv#L741) và [m_canfd_pwr.sv:144](../build/can-optimization-baseline/top-snapshot/016_CAN_Controller/rtl/m_canfd_pwr.sv#L144) | BSP đưa giá trị đang giữ ra bộ định tuyến chân. `m_canfd_pwr` truyền giá trị đó sang chân đang chọn. |

```systemverilog
end else if (i_cfd_ctrl_init || !i_cdc_ready_can) begin
  reg_tx_bit_sent <= 1'b1;
  reg_tx_cmp_en <= 1'b0;
end else if (i_tx_point) begin
  reg_tx_bit_sent <= w_tx_bit_nxt;
```

### Đối chiếu trên `m_canfd_top`

Ca hệ thống dùng RTL đóng băng, kích thích lỗi trên đường CAN và giữ nguyên kết nối thực tế từ BSP sang EML và đường INIT về miền CAN. Phần quan sát được thêm vào bản sao testbench. Quá trình mô phỏng dừng có chủ đích sau 128 mẫu kể từ khi phát hiện bus-off. Bộ phân tích đối chiếu 107 SHA-256 của snapshot và 56 đầu vào trong danh sách build. Make trực tiếp gặp lỗi khởi tạo DLL Windows (`0xC0000142`). G++ đã biên dịch trực tiếp đủ 64 đơn vị C++ do Verilator sinh và mô phỏng thoát với mã `0`.

Timestamp dưới đây là mẫu ghi **1 ns sau cạnh lên của clock CAN**. Chân chính và chân dự phòng đều ở mức recessive xuyên suốt 128 mẫu kể từ bus-off. Hai chân đã recessive từ mẫu trước khi TEC vượt ngưỡng. Kết quả này xác nhận hành vi của ca hệ thống với 32 lần kích thích lỗi và giới hạn quan sát ở độ phân giải mẫu CAN. Các xung ngắn giữa hai mẫu, các kiểu lỗi khác và tình huống chân đang dominant đúng tại cạnh tạo bus-off vẫn nằm ngoài kết luận của trace này.

| Thời điểm (ns) | Quan sát |
|---:|---|
| 3.062.988 | BSP phát `w_evt_tx_err_count=1`, TEC ở 248, cả hai chân recessive. |
| 3.063.013 | TEC lên 256 và `w_bus_off=1`. `w_init_eff_can=0`, cả hai chân vẫn recessive. |
| 3.063.088 | Quan sát `w_cfd_ctrl_init=1`, sau mẫu bus-off 75 ns. |
| 3.063.113 | Quan sát `w_init_can=1` và `w_init_eff_can=1`, sau mẫu bus-off 100 ns. |

[Waveform top](../build/can-o2-watch-grow/busoff-top-system/busoff-top.vcd) · [Bảng đối chiếu waveform](../build/can-o2-watch-grow/busoff-top-system/waveform-audit.json) · [Nhật ký mô phỏng](../build/can-o2-watch-grow/busoff-top-system/run.log)

### Tái hiện

Từ thư mục gốc Q3AFORMAL, dùng bản build đã ghi trong chứng cứ. Script chọn đúng đầu vào cho fixture và xuất waveform sau khi bản build trước kiểm tra bundle.

```powershell
python q3aformal/build/can-o2-watch-grow/busoff-pin-boundary/run-eml.py
```

Chứng cứ gồm [manifest EML](../build/can-o2-watch-grow/busoff-pin-boundary/eml.q3a), [waveform](../build/can-o2-watch-grow/busoff-pin-boundary/eml-cover-wave.vcd), [bảng kiểm tra độc lập waveform](../build/can-o2-watch-grow/busoff-pin-boundary/eml-waveform-audit.json), [kết quả phát lại](../build/can-o2-watch-grow/busoff-pin-boundary/eml-cover-prior-replay.json) và [phản ví dụ cổng BSP](../build/can-o2-watch-grow/busoff-pin-boundary/pin-assertion-replay.json).


## CANFD-RTL-002 — CDC-ready tồn tại sau reset lệch trên snapshot cũ

**Trạng thái / Status**

Tái hiện trên snapshot CAN FD đóng băng. Bản RTL hiện tại đã sửa theo DEC-182.

Reproduced on the frozen CAN FD snapshot. DEC-182 corrects both observed schedules in the current RTL.

**Vị trí / Location**

`rtl/m_canfd_rst.sv:47–70` nối từng chân reset riêng vào bộ đồng bộ. Các khối đăng ký ready tại dòng 94–110 chỉ nhận reset nội bộ của miền tương ứng.

```systemverilog
.i_rst_n_src (i_rst_n_can)
.i_rst_n_src (i_rst_n_bus)
```

**Kịch bản / Scenario**

Cho một miền chạy trước để trạng thái ready được đồng bộ sang miền kia. Assert reset của miền này muộn hơn. Khi hai chân reset đã nhả, miền vừa reset còn chờ các cạnh lấy mẫu để nhả reset nội bộ. Miền kia có thể giữ ready cũ. Trong phản ví dụ BUS ở bước 14, `o_ready_bus=1` trong khi `o_rst_n_can=0`. Phản ví dụ CAN đối xứng xuất hiện ở bước 16. Cả hai lịch được phát lại bằng Icarus Verilog từ cùng trạng thái ban đầu và đầu vào.

An early-running domain exports a ready indication before the peer's reset reaches all local state. After a skewed reset assertion and release, the receiving domain can retain that stale indication while the peer's synchronized reset is still active. The BUS and CAN cases reproduce at global steps 14 and 16 respectively.

**Đối chứng / Control**

Bản RTL hiện tại đưa `w_rst_n_any` vào cả hai bộ đồng bộ tại dòng 58 và 66, thực hiện REQ-RESET-002. Cả hai lịch phản ví dụ trên đều qua kiểm tra ready/reset khi chạy lại trên RTL hiện tại. Các lượt kiểm tra giữ nguyên mã RTL của cả hai phiên bản.

The current implementation feeds both synchronizers with the combined reset required by REQ-RESET-002. Both archived counterexample schedules pass the readiness check on that implementation. Formal controls also reached both ready outputs, asserted each raw pin separately, and revalidated that both resets asserted and both ready outputs cleared at step 13. The frozen source reproduced the opposite result under the same schedules.

[Hồ sơ CAN/BUS / CAN/BUS evidence](Q3AFORMAL_CAN_OPTIMIZATION_ROADMAP.md#canbus-round-trip-through-the-real-clock-domain-crossing-and-memory-arbiter)
