# Q3AFORMAL AXI2TLUL example / Ví dụ Q3AFORMAL AXI2TLUL

This example checks an AXI4 to TileLink Uncached Lightweight (TL-UL) bridge using separate SystemVerilog Assertions (SVA) and the original ten register-transfer level (RTL) source files. It demonstrates a safety proof, a reachable scenario, and a reproducible counterexample. The results apply to these three properties and the recorded configuration. The broader bridge verification is partial.

Ví dụ kiểm chứng bridge AXI4 sang TL-UL bằng SVA riêng và 10 tệp RTL gốc. Ba ca minh họa một proof an toàn, một kịch bản đạt cover và một phản ví dụ có thể tái lập. Kết quả áp dụng cho ba thuộc tính và cấu hình đã ghi. Kiểm chứng tổng thể của bridge vẫn đạt một phần.

| Case / Ca | Property / Thuộc tính | Expected result / Kết quả kỳ vọng |
| --- | --- | --- |
| PASS | `u_sva.as_tl_a_valid_stable` | `PROVEN` and `PROOF_REVALIDATED`. TileLink `A_VALID` holds during a stall. The independent checker accepts three Deletion Resolution Asymmetric Tautology (DRAT) obligations. / `A_VALID` giữ mức trong khi stall. Bộ kiểm tra DRAT chấp nhận ba nghĩa vụ proof. |
| COVER | `u_sva.c_distinct_id_write_b_overtakes_incomplete_older` | `COVERED` and `REVALIDATED`. A later AXI write with a different ID returns B before the earlier write completes. / Giao dịch ghi đến sau, khác ID, trả B trước khi giao dịch cũ hoàn tất. |
| FAIL | `as_literal_reset_clears_written_storage` | `FAIL` and `REVALIDATED`. The read-data array retains a written word after asynchronous reset while transaction state and outputs clear. / RAM đọc giữ dữ liệu qua reset bất đồng bộ trong khi trạng thái giao dịch và đầu ra được xóa. |

The FAIL case tests the literal storage-erasure interpretation of REQ-RESET-001. The witness establishes data retention in the array. It did not exhibit a protocol-visible leak. The COVER case agrees with DEC-015 and REQ-FUNC-009, which allow responses for different IDs to overtake. REQ-FUNC-016 needs clarification about which earlier slots it refers to.

Ca FAIL áp dụng khi hiểu REQ-RESET-001 yêu cầu xóa cả nội dung bộ nhớ. Waveform cho thấy dữ liệu còn trong RAM. Trace này không cho thấy dữ liệu cũ thoát ra qua giao thức. Ca COVER phù hợp với DEC-015 và REQ-FUNC-009. Cụm “every earlier slot” trong REQ-FUNC-016 vẫn cần làm rõ phạm vi theo ID.

## Run on Windows x64 / Chạy trên Windows x64

Extract the ZIP locally. Use Python 3.9 or later. The two portable Windows executables under `tools/` are the exact Event Mask development binaries used to verify the example. The runner checks their SHA-256 values and the source checker build ID before running. GNU Make is optional.

Giải nén ZIP và dùng Python 3.9 trở lên. Hai tệp thực thi Windows trong `tools/` chính là bản development có Event Mask đã dùng để kiểm chứng ví dụ. Runner kiểm tra SHA-256 của cả hai tệp và build ID trước khi chạy. Có thể dùng GNU Make hoặc gọi trực tiếp Python.

**Q3AFORMAL build ID** · `b81909deccf241188c45cbb5a2c78ddfea19aec0d212e305cd37bb1ec2a5b4c0` [Build and executable hashes](tools/build.json)

From the extracted `q3aformal-axi2tlul-example` directory / Chạy từ thư mục đã giải nén:

~~~powershell
python run_example.py test
python run_example.py verify
python run_example.py gui-cover
python run_example.py gui-fail
~~~

- `test` creates fresh proof and witness artifacts, then independently checks the proof and replays both witnesses. / Tạo kết quả mới, kiểm tra chứng chỉ độc lập và phát lại hai waveform.
- `verify` checks the retained evidence in `evidence/`. / Xác minh kết quả mẫu đã đóng gói.
- `pass`, `cover` and `fail` rerun individual cases. / Chạy riêng từng ca.
- `gui-cover` and `gui-fail` open the included native waveforms. / Mở waveform có sẵn bằng GUI native.

The equivalent Make targets are `make test`, `make verify`, `make pass`, `make cover`, `make fail`, `make gui-cover` and `make gui-fail`. Fresh logs and artifacts go to a new directory under `runs/`. The expected FAIL is a successful demonstration. The runner reports an error if the verdict or replay differs from the table.

Có thể gọi các target tương ứng trong Makefile. Mỗi lượt ghi log và kết quả vào thư mục mới dưới `runs/`. Ca FAIL đạt khi công cụ tìm và phát lại đúng phản ví dụ. Runner báo lỗi nếu trạng thái thực tế khác bảng trên.

## Contents and scope / Nội dung và phạm vi

- [Design specification](design/AXI2TLUL_Bridge_Design_Specification.md), ten RTL files and source list in `design/`. / Đặc tả, 10 tệp RTL và filelist.
- Three project manifests and the active SVA/wrapper pair in `verification/`. / Ba manifest và cặp tệp SVA/wrapper.
- [Retained result summary](evidence/summary.json), proof clauses and certificates, native waveforms and replay logs in `evidence/`. / Tổng hợp kết quả, mệnh đề, chứng chỉ, waveform và log phát lại.
- Tool license and runtime notices in [LICENSE](LICENSE) and [tools/licenses/](tools/licenses/). The bridge IP preserves its [original license and notices](design/LICENSE). / Giữ nguyên giấy phép và thông báo nguồn của công cụ và bridge IP.

The three manifests use CFG-FORMAL with 32-bit data/address, one-bit AXI IDs, four read and four write slots, two ID contexts per direction, three-bit TileLink source tags, and array storage. The cover additionally uses a directed traffic model. Check the project manifests and SVA before generalizing the results to arbitrary traffic, other parameters, or physical reset timing.

Ba manifest dùng CFG-FORMAL với dữ liệu và địa chỉ 32 bit, AXI ID 1 bit, bốn slot đọc, bốn slot ghi, hai context mỗi hướng, tag nguồn TL-UL 3 bit và lưu trữ dạng mảng. Ca cover dùng thêm mô hình giao dịch định hướng. Các kết quả chỉ bao phủ cấu hình, giả định và ngữ nghĩa reset số đã ghi.
