# Q3AFORMAL User Guide / Hướng dẫn sử dụng

## 1. Mục đích và trạng thái hiện tại

**Latest release / Bản mới nhất: [R18 Preview](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18-preview).** Download and installation steps in this guide use R18. R16 and R17 are older releases. Labels such as R151 name internal source builds and have no download. / Phần tải và cài đặt trong hướng dẫn này dùng R18. R16 và R17 là bản cũ. Các nhãn như R151 là bản build nội bộ, không có gói tải.

Some sections also record results from the internal Windows build R151. Q3A-05 and performance benchmarking remain open for it. / Một số phần ghi kết quả của bản build Windows nội bộ R151. Q3A-05 và benchmark hiệu năng của bản đó để lại cho đợt sau.

**Contents / Mục lục** · [Install / Cài đặt](#3-cài-đặt-và-build) · [Examples and waveform / Ví dụ và waveform](#chạy-thử-và-xem-waveform) · [Source build / Build mã nguồn](#build-từ-mã-nguồn) · [Project inputs / Đầu vào](#4-chuẩn-bị-project-rtl) · [Commands / Lệnh](#5-các-lệnh-chạy) · [Results and exit codes / Kết quả và mã thoát](#8-output-và-exit-code)

Q3AFORMAL R18 Preview có gói cho Windows x64, Ubuntu 24.04 x86-64 và macOS 15 (Apple silicon và Intel). Trang phát hành liệt kê các lượt kiểm thử của từng gói. R17 và R16 là bản cũ, giữ lại để tái tạo kết quả nghiệm thu trước đây. [Release R18 Preview](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18-preview) · [R17 Preview (bản cũ)](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r17-preview) · [Nghiệm thu Windows R16 (bản cũ)](evidence/r16/release-acceptance.json)

**English.** Q3AFORMAL R18 Preview provides packages for Windows x64, Ubuntu 24.04 x86-64 and macOS 15 on Apple silicon and Intel. The release page lists the test runs for each package. R17 and R16 are older releases kept for reproducing earlier qualification results.

Bắt đầu tại [Cài đặt](#3-cài-đặt-và-build) và [Chạy thử và xem waveform](#chạy-thử-và-xem-waveform). Các ví dụ chuyên sâu dùng cú pháp PowerShell. Trên Linux, dùng `./prototype/bin/q3aformal-sourcecheck` với các lệnh dòng lệnh tương ứng.

**English.** Start with installation and the proof, cover and waveform examples in this guide. Commands written as PowerShell examples use the same CLI subcommands on Ubuntu and macOS. The repository README summarizes the platform packages, resource measurements and AXI2TLUL example. [Q3AFORMAL README](../README.md)

Q3AFormal đọc mã RTL SystemVerilog và thuộc tính SystemVerilog Assertions (SVA) trong phạm vi một clock cạnh lên và dữ liệu hai giá trị. Ba chế độ kiểm chứng gồm Bounded Model Checking (BMC), k-induction và Property Directed Reachability (PDR). Công cụ phát lại phản ví dụ và cover witness trước khi công bố. Chứng minh k-induction và PDR đi kèm bằng chứng Deletion Resolution Asymmetric Tautology (DRAT). Các giới hạn ngữ nghĩa và giới hạn riêng từng engine nằm trong hồ sơ Phase 1. [Phạm vi Phase 1](specs/003-phase1-block-mvp/plan.md#supported-phase-1-language-profile)

Profile `Q3A-P0-R0.9.1` đã hỗ trợ một phần các cấu trúc mà review liệt kê là thiếu: packed `typedef`/`enum`/`struct`, package types/constants, automatic functions/tasks, finite procedural `for`, `always @*`/`always @(*)` đủ sensitivity và `always @(posedge clk)`. Đây là subset đã có proof/replay regression; interface, union, class, general memory và reset bất đồng bộ vẫn nằm ngoài profile R0.9.1. Profile tùy chọn `Q3A-P0-R0.10` mở rộng phép toán hai giá trị với phép nhân, chia `/` lấy dư `%` và lũy thừa nguyên `**` trên dữ liệu packed, bảy phép reduction, `===`/`!==`, dịch logic `<<` và `>>`, dịch số học `<<<` và `>>>` với số bit dịch hằng hoặc runtime, và size cast nguyên như `4'(data)`. `$bits(packet.header.tag)` và `$bits(bank[i].header.tag)` trả về độ rộng khai báo của trường packed lồng nhau và có thể dùng để đặt độ rộng ép kiểu. Giá trị của `i` không ảnh hưởng đến độ rộng. Trong khối `generate`, truy vấn đọc độ rộng theo phạm vi khai báo của toán hạng, kể cả khi khối bên trong khai báo tham số trùng tên. Quy tắc này cũng áp dụng cho `$bits(bus_t)` và độ rộng của phép ép kiểu `bus_t'(value)`. R0.10 cũng hỗ trợ packed union không gắn tag với các trường cùng độ rộng, trong phạm vi phép chọn và phép gán packed của product. R0.10 đọc được phần tử packed theo chỉ số runtime và lát cắt `+:` hoặc `-:` có độ rộng cố định. Khi phép đọc với chỉ số hằng hoặc runtime vượt biên, các bit trong biên giữ giá trị và các bit ngoài biên được mô hình hóa bằng giá trị hai trạng thái tự do. R0.10 cũng hỗ trợ ghi cả phần tử, struct lồng nhau hoặc một trường trong mảng packed struct qua chỉ số runtime, ví dụ `bank[index] <= value` hoặc `bank[index].field <= data`. Khi ghi toàn bộ trường `enum`, giá trị gán phải cùng kiểu `enum`. Có thể ép kiểu tường minh bằng `mode_t'(bits)` trong phạm vi module hoặc package. Có thể dùng assignment pattern theo vị trí, theo tên trường, với `default` hoặc pattern lồng nhau trong phép gán thủ tục đơn và lệnh `assign` liên tục. Khi `assign` ghi một phần tử, chỉ số đích phải là hằng. Các khối tổ hợp có thể ghi những trường không chồng lấn của cùng một packed struct nếu tổng các phép ghi bao phủ mọi bit. Chỉ vùng được chọn thay đổi. Nếu chỉ số vượt biên, giá trị trước đó được giữ lại. Phép chia có dấu làm tròn về 0, số dư khác 0 mang dấu của số bị chia. Khi mẫu số bằng 0, kết quả nhận giá trị tự do theo độ rộng biểu thức. Lũy thừa nguyên dùng độ rộng đã xác định của cơ số và giữ nguyên kiểu của số mũ. Cổng module vẫn phải khớp chính xác độ rộng. Do profile này không chứa X/Z, case equality có cùng kết quả với `==`/`!=`; profile này không thêm reset bất đồng bộ hay hỗ trợ nhiều clock. Khai báo `option profile Q3A-P0-R0.10` trong manifest phiên bản 2 để chọn nó. Profile R0.9.1 cũ vẫn giữ nguyên giới hạn toán tử. [Ma trận cơ sở và phần mở rộng](prototype/corpus/conformance-matrix.csv) · [Ma trận bổ sung Phase 1](prototype/corpus/phase1-conformance-additions.csv) · [Chi tiết frontend](prototype/source/frontend/README.md)

### Độ rộng và dấu của hằng số

Hằng số nhị phân, bát phân, thập phân và thập lục phân có độ rộng khai báo được kiểm tra ở các dạng gán và cây biểu thức ghi trong ma trận. Với phép gán trực tiếp sang đích rộng hơn, hằng unsigned được mở rộng zero và hằng signed được mở rộng dấu. Đích hẹp hơn giữ các bit thấp. Dùng ma trận để tra các tổ hợp toán tử, độ rộng và ngữ cảnh đã kiểm thử. [Bằng chứng RTL-006](prototype/corpus/results/t017-rtl006-sized-literal-conformance-2026-11-20.md)


### Lệnh chứng minh Phase 1

Lệnh `prove` chạy một thuộc tính bằng bounded model checking (BMC), k-induction hoặc Property Directed Reachability (PDR). Manifest phiên bản 2 cho phép chọn sẵn engine, thuộc tính và độ sâu. Manifest phiên bản 1 tiếp tục dùng được với các tùy chọn trên dòng lệnh. Kết quả là một đối tượng JavaScript Object Notation (JSON) trên standard output. Mã thoát `0` biểu thị chứng minh hoặc witness đã kiểm tra, `1` biểu thị chưa kết luận, `2` biểu thị lỗi thiết lập và `3` biểu thị lỗi engine. [Hướng dẫn lệnh Phase 1](specs/003-phase1-block-mvp/plan.md#initial-proof-interface) · [Cú pháp manifest](prototype/source/source_manager/README.md#manifest-format)

Manifest phiên bản 2 nhận `define NAME [TOKENS]` để đặt macro dạng đối tượng trước khi đọc RTL. Ví dụ, `define ENABLE_CHECKS` bật nhánh điều kiện và `define DATA_WIDTH (8 + 8)` đặt giá trị để mở rộng trong source. Dùng `include_dir "rtl/include"` để thêm thư mục tìm header sau thư mục của tệp đang include. Các đường dẫn phải nằm trong project. Bundle lưu môi trường macro và nội dung các header thực sự được dùng.

Để dùng chung RTL nằm ngoài thư mục manifest, khai báo `source_root "../common"` trước các dòng `source`, rồi tham chiếu tệp bằng `source systemverilog "../common/leaf.sv"`. Chỉ các thư mục khai báo rõ mới được phép truy cập; đường dẫn tuyệt đối và thư mục ngoài chưa khai báo vẫn bị chặn. Tool lưu đường dẫn ảo an toàn trong identity và bundle, không lưu thành phần `..`.

**English.** To share RTL outside the manifest directory, declare `source_root "../common"` before `source` entries, then reference files with `source systemverilog "../common/leaf.sv"`. Only explicitly declared roots are allowed; absolute paths and undeclared directories remain blocked. The tool stores safe virtual paths in source identities and bundles, never parent-directory traversal.

Khai báo tệp monitor và tệp `bind` bằng `property_source systemverilog "PATH"`. Dùng `bind leaf monitor u_checks (clk, data);` để gắn monitor vào mọi instance của module `leaf`. Dùng `bind top.g_lane[1].u_leaf monitor u_checks (clk, data);` để gắn vào đúng một instance. Monitor chỉ có cổng input và các cổng phải khớp độ rộng. Khi chạy `--property`, dùng tên thuộc tính sau elaboration, chẳng hạn `g_lane[1].u_leaf.u_checks.p_valid`.

Tệp SVA độc lập cũng dùng `property_source systemverilog "PATH"`. Có thể tham chiếu đường dẫn tương đối từ module top hoặc chỉ rõ `$root.<top>.`. Ví dụ, assertion trong tệp riêng có thể đọc tín hiệu nội bộ của lane 1. Trong profile Event Mask, các thuộc tính trong cùng tệp có thể dùng clock khác nhau. Mỗi thuộc tính lấy mẫu và cập nhật lịch sử theo clock của chính nó.

**English.** A standalone SVA file can reference a static path relative to the selected top or use `$root.<top>.`. In the Event Mask profile, properties in the same file can use different clocks. Each property samples and updates its history on its own clock.

```systemverilog
p_valid: assert property (@(posedge $root.top.clk)
    g_lane[1].u_leaf.valid |=> g_lane[1].u_leaf.ready);
```

Chạy `q3aformal-sourcecheck.exe properties .\project.q3a` để liệt kê assertion, assumption và cover sau elaboration, cùng tệp nguồn, dòng, clock và tín hiệu tham chiếu. Nếu lượt `prove` dùng `--parameter NAME VALUE`, truyền cùng giá trị cho `properties` để xem cùng cấu hình. `signals.rtl` lần ngược trạng thái lịch sử về tín hiệu được lấy mẫu. `signals.model` ghi các tham chiếu trực tiếp của mô hình, gồm trạng thái lịch sử do công cụ sinh. Cả hai danh sách dùng tên đã triển khai và được kiểm tra lại trong bundle mới.

Khai báo macro có tham số trong tệp SystemVerilog hoặc header. Macro hỗ trợ giá trị mặc định, lời gọi lồng nhau và dấu phẩy trong các cặp ngoặc của đối số. Để viết định nghĩa trên nhiều dòng, đặt dấu `\` ngay trước ký tự xuống dòng LF hoặc CRLF.

```systemverilog
`define IS_EXPECTED(VALUE, EXPECTED = 2'b10) \
    ((VALUE) == (EXPECTED))
// Invoke inside a property with the default EXPECTED value.
// `IS_EXPECTED({high_bit, low_bit})
```

Dùng hai dấu backtick liền nhau để ghép các mảnh trong macro. Ví dụ sau mở rộng lời gọi thành tên tín hiệu `ready_1`.

```systemverilog
`define LANE_READY(N) ready_``N
// `LANE_READY(1)
```

Tên header trong lệnh include có thể lấy từ macro. Kết quả mở rộng phải là đúng một đường dẫn tương đối trong dấu ngoặc kép. Công cụ tìm từ thư mục của tệp chứa lệnh include trước, sau đó theo thứ tự `include_dir` trong manifest.

```systemverilog
`define DESIGN_HEADER "config.svh"
`include `DESIGN_HEADER
```

Macro có thể tạo chuỗi đường dẫn trên một dòng bằng cặp dấu backtick và ngoặc kép. Ví dụ này chọn `config_1.svh`.

```systemverilog
`define CONFIG(N) `"config_``N.svh`"
`include `CONFIG(1)
```

Với mã thoát `2`, đọc trường `status` để phân biệt `SETUP_ERROR` cho cách gọi hoặc cú pháp không hợp lệ, `ELABORATION_ERROR` khi cấu hình thiết kế không dựng được mô hình, và `UNSUPPORTED` khi công cụ nhận diện tính năng ngoài phạm vi đã hỗ trợ. Khi lỗi có vị trí nguồn, mảng `diagnostics` cung cấp mã lỗi, mức độ, thông báo, tệp, dòng và cột.

Khi engine chạm giới hạn tài nguyên, `prove` trả `RESOURCE_LIMIT` với mã thoát `1`. Trường `resource_limit` cho biết giới hạn liên quan đến bộ nhớ, tìm kiếm hoặc xử lý bằng chứng. Khi PDR chạm độ sâu đã chọn mà chưa kết luận, trạng thái là `UNKNOWN`.

Dòng `Q3A_PDR_SEARCH_STATS` trên standard error ghi số lượt giải SAT và số lần dựng CNF. `state_bits` và `signal_bits` lần lượt là số bit trạng thái và tổng số bit tín hiệu trong vùng phụ thuộc dùng để tìm kiếm. `full_state_bits` và `full_signal_bits` mô tả mô hình đầy đủ dùng để kiểm tra tính khả thi ban đầu, chứng chỉ và witness.

Khi so sánh waveform của thuộc tính kéo theo giữa các engine, kiểm tra ý nghĩa mốc `candidate_frame`. Trong ca `|=>` đã kiểm thử, BMC và PDR đánh dấu mẫu đánh giá vế sau, còn witness cơ sở của k-induction đánh dấu mẫu bắt đầu nghĩa vụ. Trace lưu cả hai mẫu. [Ca đối chiếu giữa các engine](specs/003-phase1-block-mvp/plan.md#cross-engine-witness-agreement)

Với assertion, `properties[].vacuity` ghi riêng khả năng kích hoạt và phạm vi đã kiểm tra. `NOT_DETECTED_WITHIN_SCOPE` nghĩa là đã tìm thấy kích hoạt trong phạm vi đó. `INCOMPLETE` có thể đi cùng một lượt tìm hữu hạn chưa thấy kích hoạt hoặc một proof chưa kiểm tra kích hoạt. Trước khi tạo chứng chỉ, k-induction kiểm tra tính khả thi của phần đầu vết chạy. Nếu assumption mâu thuẫn trong phạm vi này, công cụ trả `INCONSISTENT_MODEL_OR_ASSUMPTIONS`.

Để kiểm tra riêng khả năng kích hoạt của một assertion, thêm `--check-activation` với engine PDR. Kết quả `ACTIVATION_UNREACHABLE` đi cùng chứng chỉ DRAT riêng và vacuity `DETECTED` trong phạm vi mô hình đã kiểm tra. `ACTIVATION_REACHED` cho biết công cụ đã phát lại một vết có đủ cửa sổ đánh giá. Dùng `--bundle-dir` để lưu waveform và `debug` để xem waveform cùng assertion gốc. Nếu hết độ sâu mà chưa kết luận, công cụ trả `UNKNOWN`. Khi mở lại chứng chỉ kích hoạt, dùng cùng tùy chọn. [Lệnh mẫu và phạm vi](specs/003-phase1-block-mvp/plan.md#feasibility-and-vacuity)

**Kiểm tra kích hoạt hữu hạn / Bounded activation.** Dùng BMC với `--check-activation` để kiểm tra assertion có đủ điều kiện và đủ mẫu để đánh giá trong giới hạn đã chọn. `ACTIVATION_REACHED` trả về mẫu witness đã phát lại trong `properties[].vacuity.witness_frame`. `ACTIVATION_BOUNDED_MISS` trả mã thoát 1, nghĩa là chưa tìm thấy kích hoạt có thể đánh giá trong giới hạn. Kiểm tra `boundary_obligations` để biết giả định thời gian còn mở. Với `--bundle-dir`, BMC ghi bundle cho witness đã kiểm chứng. Dùng `--verify-bundle` để kiểm tra lại.

Use BMC with `--check-activation` to find an eligible assertion attempt with enough samples to evaluate within the requested bound. `ACTIVATION_REACHED` returns the replayed witness sample in `properties[].vacuity.witness_frame`. `ACTIVATION_BOUNDED_MISS` exits with code 1 and reports the absence of an evaluable activation within that bound. Check `boundary_obligations` for open temporal assumptions. With `--bundle-dir`, BMC writes a bundle when it finds a replay-validated witness. Use `--verify-bundle` to revalidate it.

```powershell
q3aformal-sourcecheck prove project.q3a --engine bmc --property a_request --frames 16 --check-activation --bundle-dir activation
q3aformal-sourcecheck --verify-bundle activation --require-source-model
```

**Điểm kết thúc khớp / Assertion endpoint.** Thêm `--check-endpoint` vào lượt BMC để tìm mẫu kết thúc của một lần khớp. Với implication, witness phải có cả vế trước khớp và vế sau khớp. Kết quả `ENDPOINT_REACHED` ghi mẫu kết thúc tại `properties[].endpoint.witness_frame`. `ENDPOINT_BOUNDED_MISS` báo chưa có điểm khớp trong giới hạn. Nếu giả định mâu thuẫn, kết quả là `INCONSISTENT_MODEL_OR_ASSUMPTIONS`. Chạy activation và endpoint thành hai lệnh riêng. Có thể lưu bundle của witness để xác minh lại hoặc mở trong GUI.

Add `--check-endpoint` to a BMC run to search for a completed match. For an implication, both the antecedent and consequent must match. `ENDPOINT_REACHED` reports the end sample in `properties[].endpoint.witness_frame`. `ENDPOINT_BOUNDED_MISS` reports a finite miss. Contradictory assumptions yield `INCONSISTENT_MODEL_OR_ASSUMPTIONS`. Submit activation and endpoint as separate queries. Save a witness bundle to verify it or open it in the GUI.

```powershell
q3aformal-sourcecheck prove project.q3a --engine bmc --property a_request --frames 16 --check-endpoint --bundle-dir endpoint
q3aformal-sourcecheck --verify-bundle endpoint --require-source-model
```

Đặt `--timeout-ms N`, `--cancel-file PATH`, `--run-record PATH` và `--parameter NAME VALUE` ở bất kỳ vị trí nào sau manifest của lệnh `prove`. Mỗi cờ phải đứng liền với đối số của nó. `N` là số nguyên từ 1 đến 86.400.000 mili giây. Khi một điểm kiểm tra phát hiện đã hết thời gian, lệnh trả `TIMEOUT`, mã thoát `1` và các trường `timeout_ms`, `elapsed_ms` và `timeout_stage`. Thời gian nạp đầu vào của lệnh `prove` được tính vào ngân sách. Công cụ kiểm tra thời hạn khi đọc danh sách tệp và xử lý các tệp nguồn, kể cả header. Một thao tác đọc, phân tích hoặc xuất bằng chứng có thể tiếp tục đến điểm kiểm tra kế tiếp hoặc tới khi hoàn thành thao tác xuất đã bắt đầu. Đây là thời hạn của lượt chứng minh, không phải cơ chế buộc tiến trình dừng đúng mili giây chỉ định.

**Tinh chỉnh trạng thái PDR / PDR state refinement.** Thêm `--state-refinement` vào lượt `prove --engine pdr` để thử tinh chỉnh mô hình trạng thái cho assertion. Q3AFORMAL kiểm tra khả năng xảy ra của phản ví dụ trên mô hình gốc. Khi nghi vấn chỉ xuất hiện trên mô hình trừu tượng, công cụ khôi phục phương trình cập nhật ở điểm sai lệch đầu tiên. Sau tối đa bốn vòng, công cụ có thể quay lại tìm kiếm trên mô hình đầy đủ. Các vòng dùng chung ngân sách truy vấn, RAM và thời gian.

Use `--state-refinement` with `prove --engine pdr` to enable optional counterexample-guided refinement for assertions. The tool checks candidate failures on the original model. If a candidate is spurious, it restores next-state equations at the first divergence. The search can fall back to the exact model after at most four rounds under the same query, memory, and time budgets. The returned proof is independently checked on the source model. The JSON `state_refinement` object reports the rounds, spurious candidates, restored equations, and bounded checks. [Counterexample-Guided Abstraction Refinement](https://cs.uwaterloo.ca/~bbonakda/teaching/ECE725/papers/CEGAR.pdf#page=1)

Để hủy một lượt `prove` hoặc `prove-batch` trong terminal Windows, nhấn `Ctrl+C` hoặc `Ctrl+Break`. Q3AFORMAL dừng tại điểm kiểm tra và trả `CANCELLED` với mã thoát `1`. Với `prove`, tùy chọn `--run-record PATH` lưu kết quả JSON tại đường dẫn đã chọn, gồm nguyên nhân dừng và các bước đã hoàn tất. Khi chưa chọn đường dẫn, Q3AFORMAL tạo tệp `q3a-cancelled-<pid>-<id>.json` trong thư mục hiện tại và ghi vị trí vào standard error. Với `prove-batch`, nếu hủy khi đang nạp dự án chung, `batch.json` ghi `cancellation_stage: source_loading` và đánh dấu toàn bộ công việc là `NOT_RUN`. Nếu đã bắt đầu một công việc, công cụ lưu bản ghi của công việc đó và đánh dấu các công việc chưa chạy là `NOT_RUN`.

Để hủy từ một tiến trình khác, đặt `--cancel-file PATH` trước phần chọn engine rồi tạo tệp đó. Tệp rỗng cũng hợp lệ. Chọn tên mới cho mỗi lượt vì tệp đã tồn tại sẽ yêu cầu hủy ngay. Nếu chỉ chỉ định `--cancel-file`, hồ sơ mặc định nằm tại `PATH.result.json`. Q3AFORMAL yêu cầu thư mục đích đã tồn tại và giữ nguyên các hồ sơ có sẵn.

```powershell
.\prototype\bin\q3aformal-sourcecheck.exe prove prototype/counter4-fail.q3a --cancel-file .\job.cancel --run-record .\job.json --engine bmc --property p_wraps_to_zero --frames 10000
```

Trong cửa sổ PowerShell thứ hai, chạy `New-Item -ItemType File -Path .\job.cancel` để yêu cầu hủy. Mở lại hồ sơ của lượt bị dừng bằng lệnh sau.

```powershell
.\prototype\bin\q3aformal-sourcecheck.exe --verify-bundle .\job.json
```

Với hồ sơ `TIMEOUT` hoặc `CANCELLED`, lệnh kiểm tra cấu trúc và in trạng thái đã lưu, lý do dừng, bước hoàn tất và mã băm Secure Hash Algorithm 256-bit (SHA-256) của tệp. Mã thoát `0` cùng `STRUCTURE_VALID` xác nhận cấu trúc hồ sơ hợp lệ. Dòng `INTERRUPTION_METADATA_ONLY` cho biết phạm vi kiểm tra là thông tin về lượt dừng. Khi cần xác minh chứng minh hoặc witness, truyền đường dẫn thư mục bundle cho cùng lệnh.

Ví dụ dưới đây dùng manifest PDR có sẵn. Lệnh thứ hai dựng lại ba nghĩa vụ chứng minh và kiểm tra từng bằng chứng Deletion Resolution Asymmetric Tautology (DRAT).

```powershell
.\prototype\bin\q3aformal-sourcecheck.exe prove prototype/pdr-pipeline.q3a --evidence-dir proof-pdr
.\prototype\bin\q3aformal-sourcecheck.exe verify-pdr prototype/pdr-pipeline.q3a --property p_safe --evidence-dir proof-pdr
```

Chọn thư mục chứng chỉ mới trong một thư mục cha đã có. Q3AFormal ghi tạm các bản ghi DRAT trên đĩa. Sau khi bộ kiểm tra chấp nhận cả ba nghĩa vụ, công cụ công bố cùng lúc invariant, ba truy vấn, ba tệp DRAT và `run-configuration.json` chứa cấu hình tìm kiếm ban đầu. Lệnh từ chối ghi đè nếu thư mục đích đã tồn tại.

Khi chứng chỉ PDR được ghi thành công, JSON của `prove` và từng tác vụ `prove-batch` có trường `certificate`. Trường này ghi đường dẫn tuyệt đối, mã định danh bản build và bộ kiểm tra, mã băm mô hình và mã băm SHA-256 của từng cặp truy vấn CNF và tệp DRAT. Dùng `verify-pdr` để dựng lại các truy vấn từ nguồn và kiểm tra lại chứng chỉ. Khi có `run-configuration.json`, lệnh đối chiếu cấu hình với mô hình và bằng chứng đã xác minh rồi in mã băm của tệp. Chứng chỉ cũ vẫn mở được khi thiếu tệp cấu hình.

Sau khi xác định thuộc tính và cấu hình tìm kiếm, BMC, k-induction và PDR ghi trường `run_configuration` trong kết quả JSON. Trường này ghi mã định danh bản build và nguồn, danh sách tệp và header được dùng cùng mã băm, tham số sau khi áp dụng ghi đè, macro, thứ tự giả định, clock, mục tiêu và chính sách reset. BMC ghi `transition_count`, k-induction ghi `induction_depth`, còn PDR ghi `maximum_depth` và `maximum_search_queries`. Các script PDR hiện có vẫn đọc được cấu hình qua `pdr_configuration`.

Các trường ngân sách bộ nhớ trong `run_configuration` tính bằng byte. `search_private_limit_bytes` là giới hạn tiến trình hiệu lực; công cụ lấy mức thấp hơn giữa giới hạn host thích nghi và giới hạn cấu hình nếu có. `search_configured_private_limit_bytes` là giới hạn tường minh thấp nhất từ `Q3A_MEMORY_LIMIT_MIB` và `--job-memory-mib` (0 nghĩa là không cấu hình). `search_host_private_limit_bytes` được tính theo `baseline + available_at_start / 2`; `search_private_baseline_bytes` là bộ nhớ private đã dùng lúc bắt đầu; `search_available_at_start_bytes` là RAM khả dụng lúc bắt đầu. `search_physical_reserve_bytes` là mức RAM khả dụng cần giữ lại trong suốt lượt chạy, tính theo `min(512 MiB, available_at_start / 4)`. Chính sách được ghi tường minh trong `search_private_limit_policy` và `search_physical_reserve_policy`. Các lệnh phát triển `dev-check-events` và `dev-prove-events` đưa cùng thông tin vào đối tượng JSON `resource_limits`, kể cả khi trả `RESOURCE_LIMIT`. Giá trị 0 nghĩa là phép đo hoặc giới hạn tương ứng không được thiết lập. Các trường này giải thích vì sao giới hạn hiệu lực có thể thấp hơn yêu cầu cấu hình; chúng không cam kết toàn bộ RAM host thuộc riêng Q3AFORMAL. `elapsed_ms` ghi thời gian chạy. Dùng `--run-record <path>` để lưu cùng nội dung JSON ra tệp. Bản ghi gián đoạn `TIMEOUT` và `CANCELLED` dùng định dạng phiên bản 1. Nếu truy vấn đã được xác định trước khi dừng, `resolved_configuration` lưu mã băm manifest, dấu vân tay cấu hình đầy đủ, mục tiêu, độ sâu và các giới hạn của engine. Lệnh mở lại in `Q3A_RUN_RESOLVED_CONFIGURATION_SHA256` khi trường này hợp lệ. Hồ sơ cũ và lượt dừng sớm có thể thiếu trường này. Bản ghi ở bước `source_loading` có danh sách công việc hoàn tất rỗng và chưa có mã băm tập nguồn. Nếu engine và thuộc tính do manifest chọn, các trường đó chỉ xuất hiện sau khi công cụ đọc xong manifest.

PDR mặc định dùng tối đa 10.000 truy vấn SAT trong tìm kiếm. Thêm `--max-queries N` sau tùy chọn engine để đặt ngân sách cho một lượt `prove`. Ví dụ `--timeout-ms 60000 --engine pdr --property p_safe --max-queries 50000 --evidence-dir proof-pdr`. Thời hạn và chính sách bộ nhớ cùng áp dụng. Kết quả chạm ngân sách truy vấn trả `RESOURCE_LIMIT` với mã thoát 1.

PDR xử lý assertion, cover và assumption với độ trễ hữu hạn `##[m:n]`, khoảng lặp dương `[*m:n]`, phép kéo theo `|->` và `|=>`, và `$past` có điều kiện lịch sử hợp lệ. Assertion và assumption chờ hết cửa sổ của vế sau trước khi quyết định. Cover có thể báo tại mẫu đầu tiên khớp. Khoảng từ mẫu bắt đầu đến mẫu kết thúc tối đa 128 bước clock. Nếu các assumption khiến phần đầu của vết chạy không thể thỏa mãn trong giới hạn kiểm tra, lệnh trả `INCONSISTENT_MODEL_OR_ASSUMPTIONS`. Khi phát lại witness, bundle ghi rõ những nghĩa vụ ở cuối vết chạy chưa đủ mẫu để đánh giá. [Ví dụ SVA dùng khoảng](prototype/pdr-range-sequence.q3a) · [Ví dụ assumption nhiều mẫu](prototype/pdr-temporal-assumptions.q3a)

Khi tìm thấy cover witness và phát lại thành công, lệnh trả `COVERED`. Nếu chứng chỉ loại trừ mục tiêu trên mọi đường đi hợp lệ, lệnh trả `UNREACHABLE` với mã thoát `0`. Một lượt BMC không tìm thấy witness trong giới hạn trả `BOUNDED_COVER_MISS`.

```powershell
.\prototype\bin\q3aformal-sourcecheck.exe prove prototype/pdr-cover.q3a --evidence-dir cover-proof
.\prototype\bin\q3aformal-sourcecheck.exe verify-pdr prototype/pdr-cover.q3a --property p_never --evidence-dir cover-proof
```

### Chạy nhiều thuộc tính

Lệnh `prove-batch` chạy danh sách thuộc tính theo thứ tự trên cùng một manifest dự án. Ví dụ `prototype/batch-pipeline.q3b` gồm ba công việc trên cùng thiết kế.

```powershell
.\prototype\bin\q3aformal-sourcecheck.exe prove-batch prototype/pdr-pipeline.q3a --plan prototype/batch-pipeline.q3b --output-dir batch-results
```

Trong tệp kế hoạch, dòng `memory_mib` đặt trần bộ nhớ riêng của tiến trình Q3AFORMAL. Mỗi dòng `job` ghi mã công việc, engine, tên thuộc tính, độ sâu và giới hạn thời gian tính bằng mili giây. Công cụ chạy từng việc và áp dụng thêm giới hạn bộ nhớ do hệ thống hoặc biến môi trường đặt nếu giới hạn đó thấp hơn. Mỗi công việc có thư mục `job-<id>` riêng và `result.json`. Tệp `batch.json` giữ kết quả theo thứ tự cùng mã băm của kế hoạch, mã nguồn và bản build.

Nếu một tác vụ PDR cần ngân sách truy vấn riêng, dùng kế hoạch `Q3AFORMAL_BATCH 2` và thêm `max_queries N` ở cuối dòng tác vụ.

```text
Q3AFORMAL_BATCH 2
memory_mib 384
job proof-wide pdr p_safe 12 60000 max_queries 50000
job proof-default pdr p_safe 12 30000
```

Tác vụ PDR bỏ qua hậu tố này dùng mặc định 10.000 truy vấn. Ngân sách đã khai báo xuất hiện trong `batch.json`. Kết quả PDR có cấu hình tìm kiếm ghi ngân sách hiệu lực trong `result.json`. Kế hoạch `Q3AFORMAL_BATCH 1` vẫn đọc được.


Một công việc chưa kết luận hoặc bị từ chối vẫn được ghi lại và hàng đợi tiếp tục. Mã thoát của batch là mã cao nhất trong các việc đã chạy. Nếu hủy bằng `--cancel-file PATH`, batch trả `CANCELLED` và mã `1`, giữ kết quả đã có và đánh dấu những việc còn lại là `NOT_RUN`. Chọn tên thư mục đầu ra mới trong một thư mục cha đã tồn tại.

### Quét tham số trong bản thử nghiệm Phase 3

Dùng kế hoạch `Q3AFORMAL_BATCH 3` và thêm một hoặc nhiều mục `param NAME VALUE` ở cuối mỗi dòng `job`. Giá trị trên dòng ghi đè tham số cùng tên trong manifest cho riêng cấu hình đó.

```text
Q3AFORMAL_BATCH 3
memory_mib 768
job fixed induction p_hold 2 30000 param DROP_STALL 0
job faulty bmc p_hold 8 30000 param DROP_STALL 1
```

Chạy bằng `prove-batch`. Báo cáo giữ giá trị khai báo và giá trị thực tế giải quyết được cho từng job. Khi tiếp tục batch, công cụ dựng lại đúng cấu hình trước khi kiểm tra bằng chứng. Kết luận chỉ áp dụng cho các cấu hình liệt kê trong kế hoạch. [Hợp đồng quét tham số](specs/005-phase3-profile-expansion/parameter-sweep.md) · [Bộ kiểm thử quét tham số / Parameter sweep tests](specs/005-phase3-profile-expansion/test_parameter_sweep.ps1)

### Kiểm tra activation và endpoint hàng loạt / Batch assertion reachability

Trong kế hoạch `Q3AFORMAL_BATCH 3`, thêm `goal activation` cho job BMC hoặc PDR và `goal endpoint` cho job BMC. Tạo hai job cho cùng assertion để lấy hai kết quả riêng. Khi resume, batch kiểm tra lại bundle witness và chứng chỉ PDR đã lưu. Kết quả chưa kết luận được chạy lại.

In a `Q3AFORMAL_BATCH 3` plan, add `goal activation` to a BMC or PDR job and `goal endpoint` to a BMC job. Use two jobs for the same assertion to collect both results. On resume, the batch revalidates completed witness bundles and PDR certificates. Inconclusive jobs run again.

```text
Q3AFORMAL_BATCH 3
memory_mib 384
job request-active bmc a_request 16 10000 goal activation
job request-completed bmc a_request 16 10000 goal endpoint
job request-unreachable pdr a_request 32 10000 goal activation
```

```powershell
q3aformal-sourcecheck prove-batch project.q3a --plan reachability.q3b --output-dir reachability --checkpoint --workers 2
q3aformal-sourcecheck prove-batch project.q3a --plan reachability.q3b --output-dir reachability --resume --workers 2
```

### Các profile trong R18 Preview

Các gói cung cấp lệnh dòng lệnh cho bộ nhớ đồng bộ một clock, lịch cạnh đa clock, hàm lấy mẫu, thuộc tính liveness và logic bốn trạng thái theo phạm vi đã công bố. Giao diện waveform native chạy trên Windows. Mọi nền tảng đều có thể tạo waveform HTML ngoại tuyến. [Gói phát hành](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18-preview) · [Lệnh theo profile](docs/windows-development-preview.md)

### Đánh giá RTL tổ hợp với bốn trạng thái

Bật `-EnableDevelopmentFourState` khi build và khai báo `option profile Q3A-FOUR-STATE-DEVELOPMENT` trong manifest phiên bản 2. Dùng `dev-eval-four-state PROJECT --input NAME BITS` với mỗi cổng vào. Chuỗi bit dùng `0`, `1`, `x`, `z` và phải đúng độ rộng cổng. Lệnh trả giá trị của một bộ đầu vào cụ thể. [Phạm vi và ví dụ](specs/005-phase3-profile-expansion/four-state-expressions.md#evaluate-source-rtl)

Profile Four-State giữ `X/Z` khi dựng hằng từ assignment pattern của struct đóng gói, vector và mảng hằng có thể biểu diễn trong giới hạn độ rộng đóng gói. Việc sao chép mảng cùng kích thước và chọn phần tử cũng giữ các giá trị này. Bảng hằng lớn dùng lưu trữ từng phần tử yêu cầu dữ liệu đã biết.

The Four-State profile preserves `X/Z` in constant assignment patterns for packed structs, vectors, and constant arrays within the packed storage limit. Shape-compatible array copies and element selections preserve these values. Large constant tables with separate element storage require known entries.

Dùng `dev-prove-four-state PROJECT --expect OUTPUT BITS --evidence-dir DIR` để kiểm tra giá trị chính xác của cổng ra trên mọi tổ hợp đầu vào bốn trạng thái. Dùng `dev-verify-four-state` với cùng tham số để dựng lại truy vấn từ RTL và kiểm tra chứng chỉ. [Lệnh mẫu và ý nghĩa kết quả](specs/005-phase3-profile-expansion/four-state-expressions.md#prove-an-exact-output-value)

Với RTL tuần tự được hỗ trợ, thêm `--steps N` để kiểm tra đúng mẫu sau N lần cập nhật. Bản development hiện hỗ trợ chỉ số mẫu từ 0 đến 512. / The current development CLI accepts sample indices from 0 through 512. Mẫu 0 dùng trạng thái khởi tạo `X`. Phản ví dụ có đầy đủ các mẫu đến thời điểm kiểm tra. [Ngữ nghĩa lấy mẫu và lệnh chạy](specs/005-phase3-profile-expansion/four-state-expressions.md#check-a-sampled-sequential-design)

Dùng `dev-prove-four-state PROJECT --property NAME --evidence-dir DIR --steps N` để kiểm tra chuỗi assertion hữu hạn hoặc phép kéo theo `|->`, `|=>` trong phạm vi N bước. Với r8, dùng `or` để nhận đường khớp từ một trong hai chuỗi, `and` để yêu cầu cả hai khớp và `intersect` để yêu cầu cùng điểm kết thúc. Kết quả phản ví dụ chỉ rõ mẫu kích hoạt và mẫu vi phạm. [Cú pháp và lệnh mẫu](specs/005-phase3-profile-expansion/four-state-expressions.md#check-a-named-sampled-assertion)

Khai báo `assume property` để giới hạn đầu vào hợp lệ. Nếu các giả định đã hoàn tất mâu thuẫn, kết quả là `INCONSISTENT`. Phản ví dụ còn phụ thuộc giả định qua biên được đánh dấu `WITNESS_PENDING_ASSUMPTION`. [Giả định và biên kiểm tra](specs/005-phase3-profile-expansion/four-state-expressions.md#constrain-the-sampled-environment)

Assertion hữu hạn hỗ trợ `$past`, `$stable`, `$changed`, `$rose` và `$fell` trên tín hiệu logic đóng gói và phép chọn bit hoặc lát có chỉ số hằng. `$past(signal, N)` nhận N từ 1 đến 128. Mẫu lịch sử chưa tồn tại có giá trị `X`. [Cú pháp và ngữ nghĩa](specs/005-phase3-profile-expansion/four-state-expressions.md#use-sampled-history)

**Tiếng Việt.** Chứng chỉ Four-State gắn với mã build đã tạo chứng chỉ. Dùng đúng bản build đó cùng RTL, manifest và các tùy chọn ban đầu để xác minh lại. Khi chuyển sang bản build khác, chạy lại `dev-prove-four-state` để tạo chứng chỉ cho bản mới.

**English.** Four-State certificates are bound to the emitting build ID. To revalidate a certificate from source, use that executable with the original RTL, manifest and proof options. On a different build, run `dev-prove-four-state` again to generate a certificate for that build.

Dùng cùng lệnh `dev-prove-four-state --property NAME` để tìm một chuỗi khớp với `cover property`. `COVERED` kèm trace JSON đã được phát lại, mẫu bắt đầu và mẫu hoàn tất chuỗi. Công cụ lưu các mẫu đầu vào trong `cover.q3awitness`. Dùng `dev-verify-four-state` với cùng project, property và số bước để mở lại bằng chứng. Chế độ này dựng lại trace từ RTL mà không chạy lại bộ giải SAT. `NOT_FOUND_WITHIN_BOUND` kèm chứng chỉ cho toàn bộ phạm vi mẫu đã chọn. [Ví dụ và cách kiểm tra bằng chứng](specs/005-phase3-profile-expansion/four-state-expressions.md#find-a-completed-cover-match)

Thêm `--save-witness` khi chạy `dev-prove-four-state` để lưu phản ví dụ thành `counterexample.q3awitness`. Mở lại bằng `dev-verify-four-state` với cùng tham số kiểm chứng. Công cụ dựng lại trace từ RTL và kiểm tra điểm vi phạm cùng các giả định đã hoàn tất. [Lệnh và định dạng bằng chứng](specs/005-phase3-profile-expansion/four-state-expressions.md#save-and-reopen-a-counterexample)

Thêm `--vcd FILE` để xuất dạng sóng của trace cover hoặc phản ví dụ. Dạng sóng giữ nguyên `X` và `Z` và đánh dấu các mẫu khớp hoặc vi phạm. Dùng `trace view-vcd FILE` để tạo tệp HTML xem ngoại tuyến. [Lệnh mẫu](specs/005-phase3-profile-expansion/four-state-expressions.md#inspect-a-replayed-waveform)

### Phát lại nhiều clock / Explicit-clock replay

**Tiếng Việt.** Với bản build Four-State Development có lệnh explicit-clock replay, có thể phát lại RTL nhiều clock. Dùng `dev-lower-four-state project.q3a` để lấy thứ tự tín hiệu `input` trong mảng `signals`. Viết dòng đầu `Q3A_FOUR_STATE_STIMULUS_3`. Mỗi dòng tiếp theo nối các giá trị đầu vào theo đúng thứ tự và độ rộng, từ bit cao đến bit thấp, kết thúc bằng LF. Clock nhận `0/1`. Các đầu vào dữ liệu nhận `0/1/x/z`. Dòng dữ liệu đầu đặt mức clock ban đầu. Từ dòng thứ hai, công cụ phát hiện thay đổi mức clock và tính các cập nhật trùng cạnh từ cùng trạng thái trước cạnh.

**English.** In a Four-State development build with explicit-clock replay, use this mode for multi-clock RTL. Run `dev-lower-four-state project.q3a` and use the order and widths of the `input` entries in `signals`. Start the stimulus file with `Q3A_FOUR_STATE_STIMULUS_3`. Each subsequent line joins the input values in that order, most significant bit first, followed by LF. Clocks take `0/1`. Data inputs take `0/1/x/z`. The first row establishes clock levels. From the second row onward, coincident edges use the same pre-edge state.

~~~powershell
q3aformal-sourcecheck.exe dev-replay-four-state project.q3a --stimulus clocks.txt --steps 19 --vcd replayed.vcd
~~~

`--steps 19` đọc 20 dòng dữ liệu. `TRACE_REPLAYED` xác nhận đã phát lại dữ liệu và xuất VCD. Với reset bất đồng bộ nhị phân, thêm `--assume-binary-async-reset`. Tín hiệu reset và tín hiệu đánh dấu xung giữa hai mẫu nhận `0/1` theo thứ tự input của mô hình.

`--steps 19` reads 20 data rows. `TRACE_REPLAYED` confirms the replay and VCD export. For binary asynchronous resets, add `--assume-binary-async-reset`. Reset and between-sample pulse marker inputs take `0/1` in the model's input order.

**Chứng minh giá trị đầu ra / Exact-value proof.** Với cùng profile, `dev-prove-four-state project.q3a --expect QR BITS --evidence-dir DIR --steps N` xét các lịch clock nhị phân độc lập tới bước N. Có thể thêm `--memory-mib 192` và `--assume-binary-async-reset` khi cần. Dùng `dev-verify-four-state` với cùng tùy chọn để mở lại.

In the same profile, `dev-prove-four-state project.q3a --expect QR BITS --evidence-dir DIR --steps N` checks the exact output across independent binary clock schedules through step N. Use `--memory-mib 192` and `--assume-binary-async-reset` as needed. Reopen evidence with `dev-verify-four-state` and the same options.

**Thuộc tính có tên / Named properties.** Bản source build Windows có hỗ trợ này cho phép chọn assertion hoặc cover bằng `--property`. Mỗi thuộc tính SystemVerilog Assertions (SVA) hữu hạn có một clock lấy mẫu cố định. Các thuộc tính trong cùng thiết kế có thể dùng clock và cạnh khác nhau. Bước toàn cục có thể không có cạnh hoặc có nhiều cạnh đồng thời. Thêm `--check-assertions` khi replay để kiểm tra các assertion trong mô hình. Với chuỗi chuyển clock bên trong cùng một thuộc tính, dùng profile Event Mask nhị phân.

A Windows source build with this support accepts `--property` for a named assertion or cover. Each finite SystemVerilog Assertions (SVA) property has one fixed sampling clock. Properties in the same model can use different clocks and edge polarities. A global step can contain no edge or several simultaneous edges. Add `--check-assertions` to evaluate the assertions during replay. Use the binary Event Mask profile for a sequence that changes its clock within a property.

~~~powershell
q3aformal-sourcecheck.exe dev-prove-four-state project.q3a --property p_example --evidence-dir proof --steps 8
q3aformal-sourcecheck.exe dev-verify-four-state project.q3a --property p_example --evidence-dir proof --steps 8
q3aformal-sourcecheck.exe dev-replay-four-state project.q3a --stimulus clocks.txt --steps 19 --check-assertions --vcd checked.vcd
~~~

### Kiểm tra liveness trong bản build phát triển Phase 3

Bật `-EnableDevelopmentLiveness` khi build để dùng `dev-check-liveness`. Lệnh nhận hai tín hiệu RTL một bit biểu diễn yêu cầu và phản hồi. Có thể thêm `--justice SIGNAL` cho mỗi điều kiện phải xuất hiện vô hạn lần. Đồ thị chỉ mở rộng từ các mẫu khởi tạo hợp lệ. Với chế độ tín hiệu trực tiếp trên manifest sản phẩm, khai báo startup reset giới hạn mẫu đầu. Dùng `--evidence FILE` để lưu kết quả và `dev-verify-liveness` để xác minh lại bằng cùng project, các vị từ và giới hạn đồ thị. [Phạm vi hỗ trợ và lệnh mẫu](specs/005-phase3-profile-expansion/fair-cycle-liveness.md#save-and-reopen-evidence)

**Symbolic liveness / Kiểm tra liveness ký hiệu.** Dùng `--engine pdr --evidence DIRECTORY` với `dev-check-liveness` để chạy phép chuyển liveness thành safety. Lệnh trả phản ví dụ hoặc một vòng lặp công bằng dưới dạng tiền tố và vòng lặp trong JSON. Bản phát triển lưu chứng chỉ DRAT cho kết luận loại trừ. Dùng `dev-verify-liveness --engine pdr --proof-kind KIND` cùng project, danh sách justice và thư mục bằng chứng để kiểm lại chứng chỉ.

The development build also supports symbolic liveness through Property Directed Reachability (PDR). The proof directory holds independently checked Deletion Resolution Asymmetric Tautology (DRAT) artifacts. The JSON result contains a replayed prefix and loop when one exists. Reopen the exclusion certificate with the reported `proof_kind`.

~~~powershell
q3aformal-sourcecheck.exe dev-check-liveness project.q3a --request req --response ack --justice grant --engine pdr --evidence live-proof
q3aformal-sourcecheck.exe dev-verify-liveness project.q3a --request req --response ack --justice grant --engine pdr --evidence live-proof --proof-kind no-violation
~~~

**Liveness đa clock / Multi-clock liveness.** Với bản build bật cả Event Mask và Liveness, truy vấn trực tiếp có thể dùng hai miền clock khác nhau. Dùng `--request-clock DOMAIN` và `--response-clock DOMAIN` để chọn cạnh lấy mẫu của hai tín hiệu. Một phản hồi cùng bước toàn cục có thể hoàn thành yêu cầu vừa được lấy mẫu. Thêm `--fair-clock DOMAIN` cho mỗi miền mà bạn giả định sẽ có cạnh vô hạn lần. Nếu mô hình có cạnh xuống, truyền tên miền như `"negedge ack_clk"`. Dùng cùng các tùy chọn khi xác minh chứng chỉ hoặc phát lại vòng lặp.

A build with both Event Mask and Liveness enabled can sample a direct request and response on different modeled clock domains. A response on the same global step can discharge a new request. Use `--fair-clock` for each edge that must occur infinitely often. Clock fairness is explicit. Use the same signals, clocks and fairness options when reopening the evidence. This interface checks direct signals.

~~~powershell
q3aformal-sourcecheck.exe dev-check-liveness project.q3a --request req --request-clock req_clk --response ack --response-clock ack_clk --fair-clock ack_clk --engine pdr --evidence live-proof
q3aformal-sourcecheck.exe dev-verify-liveness project.q3a --request req --request-clock req_clk --response ack --response-clock ack_clk --fair-clock ack_clk --engine pdr --evidence live-proof --proof-kind no-violation
~~~

**Assertion liveness đa clock theo tên / Named multi-clock assertion.** Với manifest Event Mask synthesis, chọn assertion bằng `--property`. Clock ở vế trước xác định mẫu kích hoạt. Clock ở vế sau xác định mẫu phản hồi. `|->` cho phép phản hồi ngay trong bước kích hoạt nếu hai cạnh trùng nhau. `|=>` bắt đầu chờ ở cạnh đích đến sau. Điều kiện `disable iff` có thể hủy yêu cầu đang chờ giữa hai cạnh. [IEEE 1800-2017 §16.13](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=449)

In the Event Mask synthesis profile, use `--property` for a finite single-clock antecedent followed by an explicitly clocked `s_eventually` Boolean response. The source supplies both clocks. `|->` can use a simultaneous destination edge, while `|=>` starts at a strictly later destination edge. An outer `disable iff` aborts pending work between clock edges. Use the same fairness options for proof and replay.

~~~systemverilog
ack_eventual: assert property (@(posedge req_clk) disable iff (!rst_n)
    req |=> @(posedge ack_clk) s_eventually ack);
~~~

~~~powershell
q3aformal-sourcecheck.exe dev-check-liveness project.q3a --property ack_eventual --fair-clock ack_clk --engine pdr --evidence ack-proof
q3aformal-sourcecheck.exe dev-verify-liveness project.q3a --property ack_eventual --fair-clock ack_clk --engine pdr --evidence ack-proof --proof-kind no-violation
~~~

Thêm `s_eventually[2:$] ack` để chỉ nhận phản hồi từ offset 2 trở đi trong miền clock đích. Mẫu đầu tiên tại thời điểm chuyển miền là offset 0. Mỗi cận là hằng trong khoảng 0 đến 128. Nếu miền đích ngừng có cạnh trước khi phản hồi, nghĩa vụ vẫn tồn tại cho đến khi được hủy bằng `disable iff`. Dùng `s_eventually[1:3] ack` để giới hạn phản hồi trong các offset 1, 2 hoặc 3. `disable iff` có thể hủy trong lúc cửa sổ còn mở. Nếu phản hồi đã quá hạn, điều kiện hủy đến sau không xóa vi phạm.

Use `s_eventually[2:$] ack` to accept a response at destination sample offset 2 or later. Offset 0 is the first eligible destination edge at the implication's clock handoff. Each explicit bound is a constant from 0 through 128. A stalled destination leaves the obligation pending unless `disable iff` cancels it. Use `s_eventually[1:3] ack` to require a response at offsets 1 through 3 inclusive. `disable iff` can abort an open attempt. A later abort does not cancel an expired attempt.

Dùng dạng weak `eventually[1:3] ack` khi yêu cầu chỉ vi phạm nếu clock đích đi đến offset cuối mà chưa thấy phản hồi hợp lệ. Dạng này yêu cầu hai cận hữu hạn. Nếu clock dừng trước hạn, lần kích hoạt đó không tạo phản ví dụ. Dạng strong `s_eventually[1:3]` vẫn yêu cầu phản hồi thực sự. [IEEE 1800-2017 §16.12.13](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=436)

Use weak `eventually[1:3] ack` when a miss requires the destination clock to reach the final offset without an eligible response. Both bounds must be finite. If the destination stops before the deadline, that attempt contributes no violation. Strong `s_eventually[1:3]` still requires an actual response.

Dùng `nexttime[n] p` hoặc `s_nexttime[n] p` để kiểm tra điều kiện Boolean tại đúng offset `n` của clock đích. Bỏ chỉ số thì offset mặc định là 1. Với `always[m:n] p`, mỗi cạnh hiện có trong cửa sổ phải thỏa `p`. Dạng `always[m:$]` và `always p` tiếp tục kiểm tra khi clock còn chạy. Dạng mạnh `s_always[m:n] p` yêu cầu cả cạnh cuối của cửa sổ và tất cả mẫu trong cửa sổ đều hợp lệ.

Use `nexttime[n] p` and `s_nexttime[n] p` to check a Boolean operand at exactly destination offset `n`. The default offset is 1. Weak `always[m:n] p` checks every existing destination edge in the window. `always[m:$]` and plain `always p` continue checking as the destination clock runs. Strong `s_always[m:n] p` also requires the final edge of its finite window to occur. [IEEE 1800-2017 §§16.12.10–16.12.11](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=432)

**Lưu và phát lại vòng lặp PDR / Archive and replay a PDR loop.** Thêm `--witness loop.q3atrace` khi chạy để lưu vòng lặp. Khi mở lại, dùng cùng project, truy vấn và danh sách justice. Thêm `--vcd loop.vcd` để xuất VCD sau khi công cụ đã kiểm lại trạng thái đầu, chuyển trạng thái RTL, điều kiện fairness và điểm đóng vòng. Với kết quả `VIOLATION`, dùng `--proof-kind violation` và đường dẫn witness. Với `NO_VIOLATION`, dùng `--proof-kind no-violation`, thư mục chứng chỉ và đường dẫn witness.

Add `--witness loop.q3atrace` to archive a symbolic loop. Replay uses the same project, query, and justice conditions. Use `--vcd` on replay to export the verified prefix and period.

~~~powershell
q3aformal-sourcecheck.exe dev-check-liveness project.q3a --request req --response ack --engine pdr --evidence live-proof --witness loop.q3atrace
q3aformal-sourcecheck.exe dev-verify-liveness project.q3a --request req --response ack --engine pdr --proof-kind no-violation --evidence live-proof --witness loop.q3atrace --vcd loop.vcd
~~~

Với assertion SVA dùng `|-> s_eventually` hoặc `|=> s_eventually`, khai báo `option profile Q3A-LIVENESS-DEVELOPMENT` trong manifest phiên bản 2 rồi chọn assertion bằng `--property NAME`. Vế kích hoạt có thể là chuỗi hữu hạn, chẳng hạn `req ##[1:2] accept`. Mỗi điểm khớp tạo một yêu cầu phản hồi. `|->` cho phép phản hồi ngay tại điểm khớp, còn `|=>` bắt đầu chờ từ mẫu kế tiếp. [Cú pháp và ví dụ](specs/005-phase3-profile-expansion/fair-cycle-liveness.md#named-systemverilog-assertions)

Để bắt đầu chờ phản hồi từ mẫu thứ `m`, dùng `req |-> s_eventually [m:$] ack` hoặc `req |-> strong(##[m:$] ack)`. `|=>` cộng thêm một mẫu. Phản hồi trước cửa sổ không hoàn thành yêu cầu. Mỗi điểm khớp của vế trước được dịch độc lập. Trong VCD, `__q3a_liveness.request` đánh dấu mẫu sau khi đã áp dụng độ trễ `m`. Giới hạn cửa sổ hữu hạn của monitor là 128 mẫu.

Với profile liveness, `req |-> strong(hold[*m:$] ##0 ack)` yêu cầu ít nhất `m` mẫu `hold` liên tiếp và cho phép `ack` trùng mẫu cuối. Dạng `##1` đặt `ack` ở mẫu sau chuỗi `hold`. Dùng `[+]` thay cho `[*1:$]`. Phạm vi hiện tại gồm hai biểu thức Boolean một clock ở vế sau của implication, với `1 <= m <= 128`. Hai yêu cầu chồng nhau có thể đủ điều kiện nhận `ack` ở hai mẫu khác nhau.

In the liveness profile, `strong(hold[*m:$] ##0 ack)` allows the terminal match at the last sample of at least `m` consecutive hold samples. The `##1` form places the terminal match one sample after the final hold sample. `[+]` is equivalent to `[*1:$]`. Use single-clock Boolean operands in an implication consequent, with a minimum from 1 to 128. An acknowledgement can close an older eligible attempt while a newer attempt still requires the hold condition. [IEEE 1800-2017 §16.9.2](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=393)

Có thể bọc toàn bộ property liveness bằng `sync_accept_on(guard)` hoặc `sync_reject_on(guard)`. Guard dùng giá trị tại mẫu clock. Khi guard accept đúng, công cụ kết thúc các lần đánh giá còn mở, kể cả lần đang khớp vế trước hoặc chờ hết độ trễ. Guard reject tạo lỗi trên đường chạy công bằng. Nếu nhiều guard cùng đúng, guard ngoài cùng được ưu tiên. Một lần accept về sau vẫn giữ lỗi đã xảy ra.

Wrap a complete single-clock liveness property in `sync_accept_on(guard)` or `sync_reject_on(guard)`. A true accept guard closes active attempts, including finite antecedent matches and delayed responses. A true reject guard records a failure, which the engine checks for a fair infinite continuation. Simultaneous guards use outermost priority. A completed failure persists through later acceptance. [IEEE 1800-2017 §16.12.14](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=437)

```systemverilog
a_response: assert property (@(posedge clk)
    sync_accept_on(cancel) (req |-> s_eventually [2:$] ack));
```

Khi đặt guard ở vế sau của implication, guard bắt đầu có hiệu lực tại điểm khớp của vế trước với `|->` hoặc ở mẫu kế tiếp với `|=>`. Nếu phản hồi có độ trễ tối thiểu, guard vẫn được xét trong lúc chờ. Guard ở vế sau chỉ kết thúc các lần đánh giá đã bắt đầu vế sau. Có thể kết hợp guard ngoài implication và guard ở vế sau. Khi chúng cùng đúng, guard ngoài được ưu tiên.

A guard in the implication consequent begins at the antecedent endpoint for `|->` and one sample later for `|=>`. It remains active while a delayed response is waiting for its first eligible sample. A consequent guard affects only attempts whose consequents have started. An outer guard takes precedence on a shared sample. [IEEE 1800-2017 §16.12.7 and §16.12.14](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=437)

```systemverilog
a_response: assert property (@(posedge clk)
    req |=> sync_reject_on(error) s_eventually [2:$] ack);
```

Trong profile liveness, đặt `s_eventually ack` trực tiếp trong assertion để yêu cầu phản hồi từ mỗi cạnh lấy mẫu. `s_eventually [m:n] ack` và `strong(##[m:n] ack)` giới hạn phản hồi vào cửa sổ từ `m` đến `n`, tính cả hai đầu. Dùng trực tiếp hoặc ở vế sau của `|->` và `|=>`. Mỗi lần kích hoạt giữ hạn riêng; một phản hồi có thể hoàn tất các yêu cầu đã đủ tuổi trên cùng mẫu. Giới hạn đã hỗ trợ là `0 <= m <= n <= 128`.

Use standalone `s_eventually ack` to require a future or same-sample response from every assertion sample. The finite forms `s_eventually [m:n] ack` and `strong(##[m:n] ack)` accept a response at either endpoint of the inclusive window. They support `|->` and `|=>`, with `|=>` adding one sample before the window starts. Supported finite bounds are `0 <= m <= n <= 128`. In an exported witness, `__q3a_liveness_deadline_miss` marks an expired response window. [IEEE 1800-2017 §16.12.13](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=436)

```systemverilog
a_recurring_ready: assert property (@(posedge clk) s_eventually ready);
a_deadline: assert property (@(posedge clk) req |=> s_eventually [1:8] ack);
a_hold: assert property (@(posedge clk) req |-> s_always [1:4] valid);
```

Với đường chạy công bằng vô hạn, `eventually [m:n] ack` có cùng kết quả với `s_eventually [m:n] ack`. `always [m:n] valid` và `s_always [m:n] valid` yêu cầu `valid` đúng ở **mọi mẫu** trong khoảng. `always valid` bắt đầu kiểm tra ngay, còn `always [m:$] valid` kiểm tra từ mẫu thứ `m` trở đi. Tín hiệu `__q3a_liveness_always_miss` đánh dấu mẫu mà một cửa sổ đang hiệu lực gặp điều kiện sai.

On fair infinite executions, `eventually [m:n] ack` has the same result as `s_eventually [m:n] ack`. The finite forms `always [m:n] valid` and `s_always [m:n] valid` require `valid` at **every sample** in the window. Use `always valid` to start at offset zero or `always [m:$] valid` to start at offset `m` and continue indefinitely. The `__q3a_liveness_always_miss` waveform signal marks a false sample inside an active window. [Liveness syntax and bounds](specs/005-phase3-profile-expansion/fair-cycle-liveness.md#always-and-finite-weak-eventually)

Với `dev-check-liveness --engine pdr`, Q3AFORMAL thử tìm vòng lặp bằng SAT tới 16 bước chuyển theo mặc định. Với một số monitor dài, công cụ còn dò đồ thị có giới hạn để tìm phản ví dụ hoặc đề xuất bất biến. Phản ví dụ phải phát lại được trên mô hình nguồn. Bất biến phải qua cả ba nghĩa vụ chứng minh và bộ kiểm tra DRAT độc lập. Dùng `--bounded-probe-frames 0` để tắt cả hai phép dò.

For `dev-check-liveness --engine pdr`, the SAT loop probe defaults to 16 transitions. Selected long monitors also use a capped graph to look for a witness or propose an invariant. Every witness is replayed on the source model. An invariant counts as a proof only after independent DRAT checks for initiation, consecution and safety. Set `--bounded-probe-frames 0` to disable both probes. [Search limits and evidence](specs/005-phase3-profile-expansion/fair-cycle-liveness.md#bounded-probes-and-pdr)

Với `hold until ack`, điều kiện `hold` phải đúng ở mọi mẫu trước khi `ack` đến. Dạng `until_with` kiểm tra cả mẫu có `ack`. Hai dạng yếu cho phép `ack` không bao giờ đến nếu `hold` luôn đúng. Dùng `s_until` hoặc `s_until_with` khi cần chứng minh `ack` cuối cùng sẽ đến.

For `hold until ack`, hold must remain true until the sample before the first acknowledgement. The `_with` forms include the acknowledgement sample. Strong `s_until` and `s_until_with` also require an acknowledgement eventually. [Until semantics](specs/005-phase3-profile-expansion/fair-cycle-liveness.md#until-and-nexttime)

`nexttime valid` và `s_nexttime valid` kiểm tra đúng mẫu kế tiếp. Dùng `nexttime [n] valid` hoặc `s_nexttime [n] valid` để kiểm tra đúng độ lệch mẫu `n`, với `0 <= n <= 128`. Sau `|=>`, tính `n` từ mẫu kế tiếp điểm khớp của vế trước.

`nexttime valid` and `s_nexttime valid` check the next sample. Their indexed forms check exactly offset `n`, with `0 <= n <= 128`. After `|=>`, count from the sample following the antecedent match. The weak and strong forms agree on fair infinite executions for the supported Boolean operand. [Nexttime syntax and bounds](specs/005-phase3-profile-expansion/fair-cycle-liveness.md#until-and-nexttime)

Trong profile liveness một clock, `nexttime always valid` bắt đầu kiểm tra `valid` ở mẫu kế tiếp và tiếp tục ở mọi mẫu sau đó. `s_nexttime [2] (hold until done)` bắt đầu kiểm tra `until` sau hai mẫu. Các độ lệch của `nexttime` lồng nhau được cộng dồn. Guard nằm bên trong một lớp `nexttime` chỉ có hiệu lực khi đã đến mẫu bắt đầu của lớp đó.

Single-clock liveness also supports temporal operands such as `nexttime always valid`, `s_nexttime [2] s_eventually ack`, and `s_nexttime [2] (hold until done)`. Nested offsets add together. A synchronous abort inside a shifted operand takes effect only after that operand starts, while an enclosing guard can cancel the delay itself. [Supported operands and guard scope](specs/005-phase3-profile-expansion/fair-cycle-liveness.md#until-and-nexttime)

Khai báo property không có tham số trong module rồi gọi bằng tên hoặc `p()`, kể cả trong `nexttime` và ở vế sau của implication. Property không khai báo clock dùng clock của assertion gọi nó. Nếu có clock riêng, clock đó phải trỏ đến cùng tín hiệu và cùng cạnh lấy mẫu. Quy tắc này cũng áp dụng cho property của module con nối trực tiếp về clock ở top.

Reuse a parameterless module property by its name or with `()`, including inside `nexttime` and as an implication consequent. A declaration without an event uses the caller's sampling event. An explicit event must resolve to the same signal and edge. Child-module clock ports may resolve to the same top input. [Named liveness properties](specs/005-phase3-profile-expansion/fair-cycle-liveness.md#named-systemverilog-assertions)

Assertion liveness trong `for` hoặc nhánh `if` hay `case` của `generate` dùng tên phân cấp sau elaboration, ví dụ `lane[2].a_ready` hoặc `u_child.lane[0].a_ready`. Biểu thức viết trực tiếp trong assertion dùng tín hiệu và hằng của instance đang xét. Property hoặc sequence cấp module được gọi từ assertion vẫn dùng phạm vi khai báo ban đầu.

Select a generated assertion using its elaborated hierarchy name, such as `lane[2].a_ready` or `u_child.lane[0].a_ready`. Inline expressions use the active block's local signals and constants. A referenced module property or sequence retains its declaration scope. Only elaborated branches contribute checks. [Generated liveness assertions](specs/005-phase3-profile-expansion/fair-cycle-liveness.md#generated-liveness-assertions)

Property và sequence không tham số có thể khai báo ngay trong khối `generate`. Khi gọi từ khối lồng bên trong, phần thân vẫn dùng tín hiệu, tham số cục bộ và giá trị `genvar` tại nơi khai báo. Tên khai báo ở một nhánh không tự xuất hiện trong nhánh anh em.

Parameterless properties and sequences can be declared inside a generate block. A call from a descendant block keeps the declaration's signals, parameters, and iteration value. Bare names follow the enclosing lexical scopes. [Generate-block scope rules](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=730)

Use `s_eventually [m:$] ack` or `strong(##[m:$] ack)` as the implication consequent when the response can arrive only from offset `m` onward. Nonoverlapping implication adds one sample. Each antecedent endpoint starts its own delay. An early response does not discharge that delayed obligation. The VCD request indicator shows the antecedent endpoint after offset `m` is applied. Both the explicit graph and PDR engines support this syntax. [Liveness profile and evidence workflow](specs/005-phase3-profile-expansion/fair-cycle-liveness.md#named-systemverilog-assertions)

Engine đồ thị dùng `state` dạng số JSON cho bố cục tối đa 53 bit. Với bố cục rộng hơn, kết quả ghi `state_encoding: "hex"` và mỗi `state` là chuỗi `0x...` để giữ đủ bit khi đọc bằng JavaScript. Số tổ hợp trạng thái ban đầu, số tổ hợp đầu vào mỗi mẫu và kích thước đồ thị vẫn bị giới hạn.

The explicit graph keeps numeric JSON `state` for layouts up to 53 bits. Wider layouts set `state_encoding: "hex"` and use `0x...` strings so readers preserve every bit. Initial assignments, input combinations per sample, and graph size remain subject to enumeration limits. [Graph evidence and encoding](specs/005-phase3-profile-expansion/fair-cycle-liveness.md#check-a-systemverilog-design)

Thêm `--vcd FILE` khi mở lại bằng chứng có vòng lặp để xuất dạng sóng RTL và các dấu mốc bắt đầu, kết thúc vòng. Dùng `trace view-vcd FILE` để tạo tệp xem HTML. [Xuất và xem dạng sóng](specs/005-phase3-profile-expansion/fair-cycle-liveness.md#inspect-the-loop-waveform)

### Hàm lấy mẫu trong profile phát triển Phase 3

Bản build riêng với `-EnableDevelopmentSampledValues` chấp nhận khai báo `option profile Q3A-SAMPLED-VALUE-DEVELOPMENT` trong manifest phiên bản 2. Trong assertion một clock, $stable và $changed so sánh toàn bộ giá trị đã lấy mẫu, còn $rose và $fell xét cạnh của bit thấp nhất. Khi lịch sử chưa đủ mẫu, điều kiện bảo vệ lịch sử của profile được áp dụng. [Cách build, lệnh chạy và giới hạn ngữ nghĩa](specs/005-phase3-profile-expansion/sampled-value-profile.md)

### Tiếp tục batch bị gián đoạn trong bản thử nghiệm Phase 2

Bản thử nghiệm Phase 2 có hai tùy chọn bổ sung cho `prove-batch`. Thêm `--checkpoint` khi khởi tạo vào thư mục mới. Sau khi gián đoạn, dùng cùng thư mục đầu ra và thay bằng `--resume`.

```powershell
.\q3aformal-sourcecheck.exe prove-batch design.q3a --plan jobs.q3b --output-dir proof-results --checkpoint
.\q3aformal-sourcecheck.exe prove-batch design.q3a --plan jobs.q3b --output-dir proof-results --resume
```

Giữ nguyên đường dẫn tuyệt đối của thư mục kết quả, mã nguồn, manifest, kế hoạch và bản build. Q3AFormal kiểm tra lại bằng chứng từ nguồn trước khi sử dụng kết quả đã ghi nhận. Job chưa hoàn tất hoặc chưa kết luận được chạy lại. Mỗi lần gọi giữ một thư mục `attempt-N` riêng và ghi các kết quả tái sử dụng bằng trường `reused`. Gói Windows Phase 1 vẫn dùng cách chạy batch được mô tả ở trên. [Đặc tả checkpoint](specs/004-phase2-subsystem/batch-scheduling-resume-review.md#serial-checkpoint-interface) · [Bộ kiểm thử checkpoint / Checkpoint tests](specs/004-phase2-subsystem/test_batch_checkpoint.ps1)

### Chạy batch song song trong bản thử nghiệm Phase 2

Thêm `--workers 2` vào lệnh khởi tạo hoặc tiếp tục batch có checkpoint. Mặc định là một worker. Bản thử nghiệm hỗ trợ từ hai đến tám worker trong chế độ song song.

```powershell
.\q3aformal-sourcecheck.exe prove-batch design.q3a --plan jobs.q3b --output-dir proof-results --checkpoint --workers 2
```

Giá trị `memory_mib` trong kế hoạch bao gồm phần điều phối và các worker. Phần điều phối giữ tối thiểu 64 MiB hoặc một phần tư ngân sách, tùy mức nào lớn hơn. Phần còn lại chia đều theo MiB cho các worker, với ít nhất 32 MiB cho mỗi worker. Windows giới hạn bộ nhớ cam kết của từng cây tiến trình. Khi bộ nhớ vật lý còn ít, bộ điều phối hoãn nhận job mới. Kết quả vẫn được ghi theo thứ tự trong kế hoạch. [Thiết kế tài nguyên](specs/004-phase2-subsystem/batch-scheduling-resume-review.md#optional-parallel-workers) · [Bộ kiểm thử worker song song / Parallel worker tests](specs/004-phase2-subsystem/test_parallel_batch.ps1)

### Chứng minh hợp thành trong bản thử nghiệm Phase 2

Dùng `prove-composition` với kế hoạch `.q3c` để chứng minh các bảo đảm từ RTL theo thứ tự phụ thuộc, rồi kiểm tra thuộc tính cấp subsystem. Dùng `verify-composition` với cùng dự án, kế hoạch và thư mục chứng chỉ để dựng lại truy vấn và kiểm tra bằng chứng.

```powershell
.\q3aformal-sourcecheck.exe prove-composition design.q3a --plan plan.q3c --output-dir certificate
.\q3aformal-sourcecheck.exe verify-composition design.q3a --plan plan.q3c --evidence-dir certificate
```

Phạm vi hiện tại là một clock, thuộc tính an toàn theo từng mẫu và quy nạp một bước. `UNPROVEN` chỉ ra nghĩa vụ còn mở ở mô hình của khối. Có thể dùng lệnh `prove` trên mô hình toàn thiết kế và phát lại witness để kiểm chứng một vi phạm cụ thể. [Cú pháp kế hoạch và giới hạn](specs/004-phase2-subsystem/proof-composition-review.md#q3aformal-composition-plan-and-source-checks) · [Bộ kiểm thử chứng minh hợp thành / Proof composition tests](specs/004-phase2-subsystem/test_proof_composition.ps1)

### Kiểm tra tương đương trong bản thử nghiệm Phase 2

Dùng `check-equivalence` để so sánh hai dự án RTL với kế hoạch `.q3e`. Kế hoạch ghép mọi cổng theo hướng, độ rộng, dấu và phạm vi bit. Chọn `initial independent` để xét mọi cặp trạng thái đầu, `initial matched` cùng ít nhất một dòng `state` để ràng buộc cặp trạng thái ở mẫu 0, hoặc `reset <cổng bên tham chiếu> high|low` để quan sát từ sau cạnh reset đầu tiên. Với `initial matched`, phép so sánh đầu ra bắt đầu ở mẫu 0 và công cụ chứng minh riêng rằng quan hệ tiếp tục đúng ở các mẫu sau.

```powershell
.\q3aformal-sourcecheck.exe check-equivalence ref.q3a imp.q3a --plan pair.q3e --output-dir evidence
.\q3aformal-sourcecheck.exe verify-equivalence ref.q3a imp.q3a --plan pair.q3e --evidence-dir evidence
```

`EQUIVALENT` đi kèm chứng chỉ. `NOT_EQUIVALENT` đi kèm trace phát lại được, số mẫu sai lệch và giá trị ở hai đầu ra. Cả hai là kết quả đã xác minh và trả mã thoát 0. Phạm vi hiện tại là một clock, logic hai giá trị và so sánh đầu ra tại cùng một mẫu. [Cú pháp kế hoạch](specs/004-phase2-subsystem/memory-and-equivalence-review.md#q3aformal-equivalence-plan) · [Bộ kiểm thử tương đương / Equivalence tests](specs/004-phase2-subsystem/test_equivalence.ps1)

Có thể thêm dòng `state y encoded invert` vào kế hoạch để yêu cầu hai thanh ghi tương ứng bù bit cho nhau. Dùng `equal` để yêu cầu bằng nhau. Công cụ kiểm tra quan hệ trạng thái trên mô hình từ nguồn bằng chứng chỉ riêng. `STATE_RELATION_VIOLATED` đi kèm trace và phân biệt sai lệch ở mẫu quan sát đầu tiên với sai lệch ở những mẫu sau. [Cú pháp quan hệ trạng thái](specs/004-phase2-subsystem/memory-and-equivalence-review.md#declared-state-correspondence)

Khi có sai lệch đã phát lại, công cụ tạo `paired-witness.vcd` cho đầu ra hoặc `state-witness.vcd` cho quan hệ trạng thái. Các tín hiệu nằm trong nhóm `shared`, `reference` và `implementation`. Tín hiệu `failure_sample` đánh dấu mẫu sai lệch. Dùng lệnh sau để tạo trang xem offline. [Bộ kiểm thử waveform đối chiếu / Paired waveform tests](specs/005-phase3-profile-expansion/test_paired_waveform.ps1)

```powershell
.\q3aformal-sourcecheck.exe trace view-vcd evidence/paired-witness.vcd > paired-waveform.html
```

### Đọc waveform VCD

Để xem VCD ngoài dưới dạng HTML, chạy lệnh sau rồi mở tệp trong trình duyệt khi lệnh trả mã thoát 0.

```powershell
.\prototype\bin\q3aformal-sourcecheck.exe trace view-vcd input.vcd > external-waveform.html
```

Trang chạy ngoại tuyến, hỗ trợ tìm tín hiệu, chuyển theo mẫu và nhảy đến lần đổi giá trị. Chọn `Pin signal` để đối chiếu nhiều tín hiệu theo cùng cột timestamp. Bảng giữ các tín hiệu đã ghim khi bạn đổi bộ lọc, và tô sáng cột của mẫu hiện tại. Giá trị số được giữ giữa các mẫu và sự kiện chỉ xuất hiện ở mẫu có ghi sự kiện. Giá trị X/Z và timestamp gốc được giữ nguyên. Trang nạp dữ liệu VCD vào bộ nhớ của trình duyệt.


Dùng `trace import-vcd <file.vcd>` để đọc Value Change Dump (VCD) bên ngoài, hoặc thêm `--q3a-roundtrip` khi đọc lại VCD do Q3AFORMAL xuất. Lệnh giữ timestamp chính xác, timescale, tên tín hiệu và độ rộng. VCD bên ngoài giữ giá trị X/Z để hiển thị. Các tín hiệu dùng chung mã định danh được hiển thị dưới tên và phạm vi riêng nếu có cùng độ rộng và cùng loại dữ liệu sự kiện hoặc tín hiệu số. Chế độ `--q3a-roundtrip` yêu cầu mỗi khai báo có mã định danh riêng. Chỉ sử dụng dữ liệu xuất khi lệnh trả mã thoát 0. [Cú pháp và phạm vi hỗ trợ](specs/003-phase1-block-mvp/plan.md#vcd-import)

### Đọc trace theo cửa sổ thời gian

Bundle mới chứa `trace.q3atrace` cho witness đã replay. Dùng `trace window <file.q3atrace> --first N --last N --signal NAME` để lấy giá trị và các lần thay đổi trong khoảng mẫu đã chọn. Chạy `--verify-bundle` khi cần xác minh trace theo witness gốc. [Định dạng trace và cú pháp](specs/003-phase1-block-mvp/plan.md#indexed-witness-traces)

VCD và HTML mặc định hiển thị cổng top-level, clock, trạng thái và các tín hiệu liên quan tới thuộc tính, giả định hoặc điều khiển tuần tự. Lặp `--trace-signal NAME` để thêm tín hiệu bằng tên phân cấp, hoặc dùng `--trace-all` để xuất toàn bộ. Bundle lưu cấu hình hiển thị trong `trace/capture.json` và giữ witness đầy đủ cho replay. [Cấu hình chọn tín hiệu](specs/003-phase1-block-mvp/plan.md#waveform-signal-selection)

Bundle k-induction có `base.trace.q3atrace` cho phản ví dụ bước cơ sở và `step.trace.q3atrace` cho countermodel bước quy nạp khi từng nghĩa vụ tương ứng có witness đã replay. Cả hai dùng được với lệnh `trace window`. [Trace của k-induction](specs/003-phase1-block-mvp/plan.md#indexed-induction-witnesses)

Các lệnh `trace window`, `trace import-vcd` và `trace view-vcd` hỗ trợ đường dẫn dài trên Windows. Đặt đường dẫn trong dấu ngoặc kép nếu có khoảng trắng.

### Mở giao diện debug native

The toolbar groups controls in two rows of eight. **Project files** lists the verified project snapshot, including its manifest and archived RTL. Select **Project folder** to browse another local directory. Click a file to preview it read-only. Large files show a bounded preview, and binary or non-UTF-8 files show hexadecimal bytes. Drag the separators to size the project tree, signals, run details, waveform, or source preview.

Thanh công cụ bố trí hai hàng, mỗi hàng tám nút. **Project files** hiển thị snapshot đã xác minh, gồm manifest và RTL lưu trong bundle. Chọn **Project folder** để duyệt thư mục khác trên máy. Bấm tên tệp để xem ở chế độ chỉ đọc. Tệp lớn hiển thị phần đầu và tệp nhị phân hoặc khác UTF-8 hiển thị dạng HEX. Kéo các vạch chia để chỉnh kích thước cây project, danh sách tín hiệu, thông tin lượt chạy, waveform hoặc khung đọc tệp.

Trên Windows, chạy `q3aformal-sourcecheck.exe gui` để mở GUI. Chọn **Open bundle** để xác minh và hiển thị waveform cùng RTL của witness, hoặc dùng `gui <bundle-directory>` để mở thẳng. **Project folder** mở cây thư mục project và cho phép xem tệp ở chế độ chỉ đọc.

GUI có bốn thanh chia kéo được. Thanh dọc đổi độ rộng hai cột. Cột trái có hai thanh ngang, lần lượt nằm giữa cây project và danh sách tín hiệu, rồi giữa danh sách tín hiệu và thông tin lượt chạy. Thanh ngang bên phải chia waveform và mã nguồn.

Chọn **Full screen** trên thanh công cụ, **View → Full Screen** hoặc nhấn `F11` để mở toàn màn hình trên màn hình hiện tại. Nhấn lại `F11`, nhấn `Esc` hoặc bấm **Full screen** để khôi phục kích thước và vị trí trước đó. **Help → About Q3AFORMAL** hiển thị phiên bản, build ID, tác giả và liên kết GitHub.

Chọn tín hiệu để mở dòng RTL tương ứng, hoặc chọn dòng RTL rồi bấm **Show signal**. **Prev change** và **Next change** duyệt các lần đổi giá trị. **Radix** chuyển giữa hệ thập lục phân, nhị phân và thập phân không dấu. Dùng **Mark/clear** và **Next marker** để tạo hoặc duyệt marker, cùng **Save group** và **Use group** để lưu hoặc áp dụng nhóm tín hiệu. **Save session** và **Open session** lưu hoặc mở lại trạng thái JSON của cùng bundle.

**English.** Run `q3aformal-sourcecheck.exe gui` on Windows to open the debugger. Select **Open bundle** to verify and display a witness waveform and its RTL source, or launch `gui <bundle-directory>` to open it directly. **Project folder** opens the project tree with read-only file previews.

Drag the vertical splitter to resize the two columns. On the left, two horizontal splitters separate the project tree, signal list, and run details. On the right, the horizontal splitter separates the waveform and source panels.

Select **Full screen** on the toolbar, choose **View → Full Screen**, or press `F11` to fill the current monitor. Press `F11` again, press `Esc`, or click **Full screen** to restore the previous window placement. **Help → About Q3AFORMAL** shows the version, build ID, authors, and GitHub link.

Select a signal to navigate to its RTL line, or select an RTL line and click **Show signal**. Use **Prev change** and **Next change** to visit signal transitions or **Radix** to change value display. **Mark/clear** and **Next marker** manage sample markers. **Save group** and **Use group** save and apply signal groups. **Save session** and **Open session** save or reopen the JSON state for the same bundle.

**Clock trong waveform / Clock display.** Dòng `[sampled]` của proof một clock vẽ một xung minh họa cho mỗi mẫu. Cạnh lên nằm tại đầu mẫu và cạnh xuống nằm ở giữa mẫu. Khi thu nhỏ, dải màu biểu thị hoạt động clock. Khoảng giữa hai mẫu là quy ước hiển thị, vì trace chỉ ghi cạnh lấy mẫu. Với Event Mask, dòng `[edge]` đánh dấu các cạnh theo lịch đã phát lại. GUI hiển thị trực tiếp mức logic của clock nếu trace có lưu. **Prev change** và **Next change** trên dòng clock lấy mẫu hoặc dòng cạnh sẽ chuyển giữa các sự kiện lấy mẫu.

The `[sampled]` lane for single-clock proofs draws an illustrative pulse per sample. The rising edge aligns with the sample and the falling edge appears halfway through the sample interval. At overview zoom, a band represents clock activity. Timing between samples is a display convention because the trace records only sampling edges. Event Mask `[edge]` lanes mark the replayed schedule. The GUI displays recorded logic levels directly when the trace includes them. **Prev change** and **Next change** on a sampled-clock or event lane move between sampling events.

![Giao diện tím của Q3AFORMAL với cây project và waveform trên Windows](docs/images/native-debug-gui-vlsit.png)

*Ảnh chụp bản Windows build từ mã nguồn hiện tại, hiển thị cây project và phản ví dụ startup reset tại transition 8. / Screenshot of the current Windows source build with its project tree and a startup-reset counterexample at transition 8.*

Khởi chạy GUI rỗng bằng lệnh dưới đây; sau đó bấm **Open bundle** trong cửa sổ và chọn thư mục bundle. Kéo các thanh chia để điều chỉnh bố cục. Dùng `F11` để bật hoặc tắt toàn màn hình và `Esc` để thoát.

~~~powershell
Set-Location "$env:LOCALAPPDATA\Q3AFORMAL"
.\prototype\bin\q3aformal-sourcecheck.exe gui
~~~

Nếu bạn đã cài bằng `--prefix`, hãy đổi thư mục ở dòng đầu thành prefix đó. Nếu muốn mở thẳng một bundle đã biết, dùng `q3aformal-sourcecheck.exe gui <bundle-directory>`.

**English.** To open an empty GUI and choose a bundle later, run:

~~~powershell
Set-Location "$env:LOCALAPPDATA\Q3AFORMAL"
.\prototype\bin\q3aformal-sourcecheck.exe gui
~~~

Select **Open bundle** and choose a witness bundle. If you supplied a custom installation prefix, use that path in the first line. To open a known bundle directly, run `q3aformal-sourcecheck.exe gui <bundle-directory>`.

Với witness của k-induction, dùng `gui <bundle-directory> --obligation base` hoặc `gui <bundle-directory> --obligation step` để chọn phần bằng chứng cần xem. Có thể truyền `--group LABEL SIGNAL` nhiều lần để tạo nhóm tín hiệu khi mở cửa sổ. Dùng `--reset SIGNAL high|low` để tô các khoảng reset đang có hiệu lực, kể cả khi tín hiệu reset không nằm trong nhóm đang hiển thị.

Trên Windows và Linux, chạy `debug <bundle-directory>` và lưu đầu ra thành HTML để mở trang offline. Trang mở tại mẫu witness và liên kết tín hiệu với dòng nguồn trong bundle. Đính kèm tệp `.q3atrace` để xem thêm mẫu hoặc tín hiệu. Có thể lưu và khôi phục phiên debug cho cùng bundle. [Cú pháp và phạm vi trình debug](specs/003-phase1-block-mvp/plan.md#four-panel-debug-view)

Dùng **Previous change** và **Next change** để tới mẫu gần nhất có tín hiệu đang chọn đổi giá trị.

Sau khi đính kèm trace, chọn **Index changes** để lập chỉ mục điểm đổi cho các tín hiệu đang chọn. Trạng thái hiển thị số khối đã xử lý. **Stop indexing** hoặc thao tác điều hướng waveform sẽ dừng tác vụ. Lần chạy lại dùng các mục đã hoàn tất. Chỉ mục sử dụng tối đa 32 KiB dữ liệu cho mỗi trace đính kèm và tách riêng khỏi bộ nhớ đệm cửa sổ đang xem.

Thêm `--reset SIGNAL high|low` để tô vùng reset có hiệu lực theo cực tính đã cấu hình. Dùng `--group LABEL SIGNAL` để tạo nhóm lọc, chẳng hạn nhóm tín hiệu APB hoặc CSR.

Dùng hai nút mũi tên để dịch cửa sổ hiển thị và giữ nguyên con trỏ. **Zoom (frames)** chọn 16, 32 hoặc 64 mẫu trong cửa sổ. **Mark cursor** đánh dấu mẫu hiện tại. Dùng **Go to marker** hoặc **Remove marker** để mở hoặc xóa mốc đã chọn. **Save session** lưu marker, vị trí cửa sổ, con trỏ, nhóm và tín hiệu cho cùng bundle. Khi mở lại phiên, đính kèm tệp `.q3atrace` nếu cửa sổ nằm ngoài phần waveform đã nhúng.

## 2. Yêu cầu môi trường

**English: System requirements.**

| Hệ điều hành / OS | Môi trường chạy / Runtime | Xem waveform / Waveform viewer |
| --- | --- | --- |
| Windows x64 | PowerShell và Python 3 nếu dùng trình cài đặt | Cửa sổ native bằng `gui` hoặc HTML ngoại tuyến |
| Ubuntu 24.04 x86-64 | Thư viện hệ thống GNU C/C++ và Python 3 nếu dùng trình cài đặt | HTML ngoại tuyến trong trình duyệt |
| macOS 15 (Apple silicon hoặc Intel) | Python 3 nếu dùng gói cài; dùng đúng artifact cho kiến trúc máy | HTML ngoại tuyến trong trình duyệt |

Gói phát hành tích hợp bộ giải Boolean satisfiability (SAT). Tùy chọn build từ mã nguồn cần trình biên dịch C++17. Trên Linux, hỗ trợ đã được xác minh cho Ubuntu 24.04 x86-64.

**English.** Release packages include the Boolean satisfiability (SAT) solver. Building from source requires a C++17 compiler. Linux support has been qualified on Ubuntu 24.04 x86-64. The native debug GUI is currently available only on Windows; Linux and macOS use the offline HTML waveform viewer.

### Dung lượng và RAM / Package size and RAM

| Gói / Package | Tải về / Download | Sau cài / Expanded | Tải về + cài / Both kept | RAM tham khảo / RAM reference |
| --- | ---: | ---: | ---: | --- |
| Windows x64, R18 Preview | 4.85 MiB | 14.67 MiB | 19.52 MiB | No separate RAM benchmark / Chưa có benchmark RAM riêng |
| Windows x64, older R16 / bản R16 cũ | 2.92 MiB | 9.87 MiB | 12.79 MiB | 55.62 MiB maximum in the recorded R16 qualification / Đỉnh 55.62 MiB trong nghiệm thu R16 đã ghi nhận |
| Ubuntu 24.04 x86-64, R18 Preview | 3.25 MiB | 8.08 MiB | 11.33 MiB | Số đo từng lượt benchmark nằm trong [kết quả Linux của R18](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18-preview/linux-x86-64-verdict.json). |
| macOS 15, R18 Preview | arm64 2.90 MiB, x64 3.04 MiB | arm64 7.01 MiB, x64 7.69 MiB | arm64 9.91 MiB, x64 10.73 MiB | Chưa có benchmark RAM |

Dung lượng R18 được đo từ gói build trên GitHub Actions. Số liệu R16 áp dụng cho gói cũ. Tổng tải về + cài đặt là mức sàn khi giữ lại cả archive lẫn thư mục cài; chưa gồm source snapshot, chứng chỉ, bundle và waveform. Chưa có một mức RAM tối thiểu áp dụng cho mọi RTL. Nhu cầu thay đổi theo số trạng thái, độ rộng tín hiệu, thuộc tính, độ sâu và quá trình tìm chứng minh. Qualification Secure Ibex từng cấu hình ngân sách tìm kiếm 4 GiB cho mỗi thuộc tính; đây là giới hạn của lượt chạy, không phải mức RAM tiêu thụ đo được. Với proof lớn, nên chạy ít thuộc tính đồng thời và để đủ RAM trống cho mô hình cùng quá trình tìm kiếm.

**English.** The archive-plus-install figure is the minimum storage footprint when keeping both the download and installed files; it excludes proof evidence, source snapshots, witness bundles and waveforms. There is no single RAM minimum for every RTL design. Memory use varies with state size, signal widths, properties, proof depth and solver search. Secure Ibex qualification used a 4 GiB per-property search budget; this is a configured limit, not measured memory consumption. For large proofs, run fewer properties concurrently and leave enough free memory for the model and proof search. The tool reports a resource-limited status when a configured budget is reached.

## 3. Cài đặt và build

### Cài đặt bằng trình cài tự nhận diện hệ điều hành

1. Tải [install.py](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18-preview/install.py) và [INSTALL_SHA256SUMS](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18-preview/INSTALL_SHA256SUMS) từ [R18 Preview](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18-preview).
2. Tải [ZIP Windows x64 R18 Preview](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18-preview/q3aformal-windows-x64.zip) hoặc [gói Ubuntu 24.04 x86-64](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18-preview/q3aformal-linux-x64.tar.gz) vào cùng thư mục với hai tệp trên.
3. Mở terminal tại thư mục tải về và chạy lệnh phù hợp. Trình cài đặt nhận diện hệ điều hành và kiến trúc, kiểm tra mã băm SHA‑256 rồi giải nén.

**English.** For a new Windows installation, put the [Windows x64 R18 Preview ZIP](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18-preview/q3aformal-windows-x64.zip), [install.py](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18-preview/install.py) and [INSTALL_SHA256SUMS](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18-preview/INSTALL_SHA256SUMS) in the same folder. On Ubuntu, use the Linux archive with the same installer and checksum file. The installer detects your platform, verifies the archive and extracts it.

R16 and R17 are older releases kept for reference. To reproduce an earlier qualification, download every file from that release page into its own folder and use the installer from the same release. R16 has no installer, so check its ZIP against `SHA256SUMS` and extract it: [R16](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r16) · [R17 Preview](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r17-preview). The R16 and R17 packages do not include the four example projects used in their README. Use R18 to run those examples.

R16 và R17 là bản cũ, giữ lại để tham khảo. Để tái tạo kết quả nghiệm thu cũ, tải mọi tệp từ đúng trang phát hành đó vào một thư mục riêng và dùng trình cài của cùng bản. R16 không có trình cài, nên kiểm tra ZIP với `SHA256SUMS` rồi giải nén: [R16](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r16) · [R17 Preview](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r17-preview). Gói R16 và R17 thiếu bốn project ví dụ được nhắc trong README đi kèm. Dùng R18 để chạy các ví dụ đó.

Trên macOS, tải gói R18 cho [Apple silicon (arm64)](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18-preview/q3aformal-macos-arm64.tar.gz) hoặc [Intel (x86-64)](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18-preview/q3aformal-macos-x64.tar.gz) vào cùng thư mục với `install.py` và `INSTALL_SHA256SUMS`, rồi làm theo [hướng dẫn cài đặt macOS](docs/macos.md). GUI native hiện chỉ có trên Windows.

**English.** On macOS, download the R18 archive for [Apple silicon (arm64)](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18-preview/q3aformal-macos-arm64.tar.gz) or [Intel (x86-64)](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18-preview/q3aformal-macos-x64.tar.gz) beside `install.py` and `INSTALL_SHA256SUMS`, then follow the [macOS installation guide](docs/macos.md). The native GUI is Windows-only.

**Windows PowerShell**

~~~powershell
python install.py
~~~

Nếu dùng Python Launcher, có thể chạy `py -3 install.py`.

**Linux**

~~~sh
python3 install.py
~~~

Windows mặc định cài vào `%LOCALAPPDATA%\Q3AFORMAL`. Linux mặc định cài vào `~/.local/opt/q3aformal`. Dùng `--prefix PATH` để chọn thư mục đích mới hoặc `--assets-dir PATH` để chỉ định nơi chứa các tệp tải về. Nếu thư mục đích đã tồn tại, hãy chọn một thư mục mới.

**English.** The installer requires a new destination. Use `--prefix PATH` to choose one or `--assets-dir PATH` if the downloads are elsewhere.

**Verify Windows R18 / Xác minh Windows R18.** Run from the download folder and choose a fresh installation directory. / Chạy trong thư mục tải về và chọn một thư mục cài mới.

~~~powershell
$prefix = Join-Path $env:LOCALAPPDATA 'Q3AFORMAL-R18'
python install.py --prefix $prefix
$q3a = Join-Path $prefix 'prototype\bin\q3aformal-sourcecheck.exe'
& $q3a --version
& $q3a gui
~~~

Check that `version` is `r18-preview` and that **Help → About Q3AFORMAL** lists **Nguyễn Đắc Tâm** and **Nguyễn Quân**. / Kiểm tra `version` là `r18-preview` và **Help → About Q3AFORMAL** hiển thị **Nguyễn Đắc Tâm** và **Nguyễn Quân**.

### Cài thủ công

Đối chiếu SHA‑256 với dòng tương ứng trong `INSTALL_SHA256SUMS`. Trên Windows dùng `Get-FileHash -Algorithm SHA256` rồi `Expand-Archive`. Trên Linux dùng `sha256sum` rồi `tar -xzf q3aformal-linux-x64.tar.gz -C PATH` với `PATH` là thư mục đích đã tạo. Sau khi giải nén, hai executable trong `prototype/bin` chạy trực tiếp.

### Chạy thử và xem waveform

Chạy từ thư mục cài đặt hoặc thư mục đã giải nén, nơi có thư mục `prototype`. Thay đường dẫn ở dòng đầu nếu đã chọn `--prefix` hoặc giải nén thủ công. Chọn tên thư mục đầu ra mới khi chạy lại.

**Windows PowerShell**

~~~powershell
Set-Location "$env:LOCALAPPDATA\Q3AFORMAL"
$q3a = '.\prototype\bin\q3aformal-sourcecheck.exe'
& $q3a --version
& $q3a prove prototype/pdr-pipeline.q3a --evidence-dir safety-proof
& $q3a verify-pdr prototype/pdr-pipeline.q3a --property p_safe --evidence-dir safety-proof
& $q3a prove prototype/pdr-cover.q3a --engine pdr --property p_hit --evidence-dir cover-proof --bundle-dir cover-witness
& $q3a --verify-bundle cover-witness --require-source-model
& $q3a gui cover-witness
~~~

Cửa sổ native mở tại mẫu witness. Để tạo tệp HTML ngoại tuyến, chạy `& $q3a debug cover-witness > cover-witness.html` trong PowerShell 7.4 trở lên và mở tệp bằng trình duyệt.

**Linux**

~~~sh
cd "$HOME/.local/opt/q3aformal"
q3a=./prototype/bin/q3aformal-sourcecheck
"$q3a" --version
"$q3a" prove prototype/pdr-pipeline.q3a --evidence-dir safety-proof
"$q3a" verify-pdr prototype/pdr-pipeline.q3a --property p_safe --evidence-dir safety-proof
"$q3a" prove prototype/pdr-cover.q3a --engine pdr --property p_hit --evidence-dir cover-proof --bundle-dir cover-witness
"$q3a" --verify-bundle cover-witness --require-source-model
"$q3a" debug cover-witness > cover-witness.html
~~~

Mở `cover-witness.html` bằng trình duyệt, hoặc sao chép tệp sang máy có trình duyệt nếu Linux chạy qua terminal từ xa. Nếu đã có tệp Value Change Dump (VCD) riêng, dùng `& $q3a trace view-vcd input.vcd > input.html` trên PowerShell 7.4 trở lên hoặc `"$q3a" trace view-vcd input.vcd > input.html` trên Linux.

Ví dụ an toàn trả `PROVEN` và lưu chứng chỉ vào `safety-proof`. Ví dụ cover trả `COVERED`. Lệnh xác minh bundle trả `Q3A_BUNDLE_STATUS REVALIDATED` sau khi xác minh lại mô hình từ nguồn và phát lại witness. [Điều hướng waveform và phiên debug](#mở-giao-diện-debug-native)

### Kiểm thử gói Linux bằng GitHub Actions

Workflow này kiểm tra bản R17 cũ. Workflow tải lại gói R17 Preview công khai, cài vào thư mục mới trên máy ảo Ubuntu 24.04 x86-64 ngoài WSL, chạy hai ví dụ ở trên và kiểm tra waveform HTML bằng trình duyệt chạy nền. Workflow dùng gói phát hành đã đóng gói và kiểm tra SHA-256 trước khi cài.

1. Đăng nhập GitHub bằng tài khoản có quyền ghi vào repo. Mở tab **Actions** và chọn [Q3AFORMAL R17 Ubuntu Release Audit](https://github.com/nguyenquanicd/Q3AFORMAL/actions/workflows/r17-ubuntu-release-audit.yml).
2. Bấm **Run workflow**, chọn nhánh `main`, rồi bấm **Run workflow** lần nữa. Workflow dùng sẵn release `r17-preview`. Có thể bấm lại để tạo lượt chạy mới.
3. Mở lượt chạy mới trong danh sách. Chọn job **Verify public R17 assets on Ubuntu 24.04 x86-64** để xem từng bước và log.
4. Khi lượt chạy kết thúc, mở **Summary**, cuộn đến **Artifacts** và tải `r17-release-audit-ubuntu-24.04`. Giải nén tệp ZIP, đọc `verdict.json` để xem kết quả, rồi mở `cover-witness.html` và `input.html` trong trình duyệt để xem waveform cover và VCD. ZIP cũng chứa `input.vcd` cùng log đầu ra. Nếu một bước thất bại, mở log của bước đó và tải bằng chứng đã thu được nếu có.

### Build từ mã nguồn

Use PowerShell 7 and an x64 MinGW-w64 C++17 compiler on Windows. Add `g++`, `windres`, and `objdump` to `PATH`. If needed, pass `-Compiler '<path-to-g++.exe>'` to the build scripts. Run the following from the repository root. / Trên Windows, dùng PowerShell 7 và trình biên dịch MinGW-w64 x64 hỗ trợ C++17. Thêm `g++`, `windres` và `objdump` vào `PATH`. Nếu cần, truyền `-Compiler '<path-to-g++.exe>'` vào script. Chạy từ thư mục gốc của repo.

~~~powershell
Set-Location q3aformal
.\prototype\source\source_manager\build.ps1
.\prototype\checker\build.ps1
.\prototype\bin\q3aformal-sourcecheck.exe --version
~~~

Use a separate executable for a build that enables the development profiles. The command below enables the Event Mask profile used by the AXI2TLUL example, along with the other development profiles shown. / Dùng tệp thực thi riêng cho bản bật các profile phát triển. Lệnh dưới đây bật Event Mask cho ví dụ AXI2TLUL và các profile phát triển được liệt kê.

~~~powershell
.\prototype\source\source_manager\build.ps1 `
    -Output build\development\q3aformal-sourcecheck.exe `
    -EnableDevelopmentMemory -EnableDevelopmentEventMask -EnableDevelopmentSampledValues `
    -EnableDevelopmentLiveness -EnableDevelopmentFourState
~~~

A source build has its own build identity. Ubuntu and macOS use CMake 3.20 or later, a C++17 compiler and Python 3. / Bản tự build có định danh riêng. Trên Ubuntu và macOS, dùng CMake 3.20 trở lên, trình biên dịch C++17 và Python 3. [Ubuntu build / Build trên Ubuntu](docs/linux.md#build-and-validate) · [macOS build / Build trên macOS](docs/macos.md#build-and-package) · [AXI2TLUL example / Ví dụ AXI2TLUL](../example/README.md)

### R151 Windows source provenance / Nguồn build R151 trên Windows

The verified R151 Windows Event Mask executable reported base commit `445cd6639aa5f24845bf138821e1d12c63349a45` and `source_dirty: true` in `--version`. The build included local source changes. There is no verified GitHub commit or tag for the complete R151 source snapshot. The source-build commands above build the selected checkout. Recreating the verified executable requires the exact local snapshot and build configuration, including the GNU Compiler Collection (GCC) 16.2.0 MinGW-w64 toolchain, `-Compact` and the five development switches shown above. Use `--version` to compare build identities. The verified Event Mask build ID was `411196afdbc2d04f3ca1358d0a0d5ff4bccb0563242e978988455a51e8f7af61`.

Bản Event Mask R151 trên Windows đã kiểm chứng báo commit nền `445cd6639aa5f24845bf138821e1d12c63349a45` và `source_dirty: true` khi chạy `--version`. Bản build có thay đổi mã nguồn cục bộ. Hiện chưa có commit hoặc tag GitHub đã xác minh cho toàn bộ mã nguồn R151. Các lệnh build ở trên dùng mã nguồn của checkout đang chọn. Để tái tạo đúng bản đã kiểm chứng, cần snapshot cục bộ chính xác và cấu hình tương ứng, gồm bộ biên dịch MinGW-w64 GCC 16.2.0, cờ `-Compact` và năm cờ phát triển ở trên. Chạy `--version` để đối chiếu build ID với giá trị đã ghi ở trên.

### macOS 15 trên Apple silicon và Intel

[R18 Preview](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18-preview) có gói cho macOS 15. Tải gói phù hợp với kiến trúc của máy hoặc dùng CMake để build từ mã nguồn. Giữ `install.py`, `INSTALL_SHA256SUMS` và gói `.tar.gz` trong cùng thư mục rồi chạy `python3 install.py`. Dùng các lệnh Linux trong mục chạy thử ở trên và mở waveform bằng `open cover-witness.html`. [Hướng dẫn build và chạy macOS](docs/macos.md) · [Workflow macOS](https://github.com/nguyenquanicd/Q3AFORMAL/actions/workflows/macos-cli.yml)

### Thử nghiệm kiểm chứng bộ nhớ ở bản phát triển

**English.** With `option profile Q3A-FOUR-STATE-DEVELOPMENT`, `--elaborate-project` accepts fixed-width unpacked signal arrays up to 1,048,576 logical bits per array. The development transition builder and replay support internal unpacked arrays up to 32,768 logical bits per array. Unpacked ports retain the 4,096-bit limit, and packed vectors retain the 8,192-bit limit. The sampled single-clock Four-State SAT path requires unpacked storage to fit within 8,192 bits. The explicit-clock exact-value path handles internal arrays through 32,768 bits for its supported operations. A larger array rejected during lowering is reported with its source location, depth, element width, and total size. For the separate single-clock exact-memory experiment, build with `-EnableDevelopmentMemory` and use `dev-prove-memory` with `--max-cells`. `Q3A-EXACT-MEMORY-DEVELOPMENT` is selected internally by that command. The dual-clock SRAM in issue 0912 elaborates in Four-State. Use explicit-clock replay to generate a Four-State waveform at full depth. Use `--expect` for bounded exact-value checks or the binary Event Mask workflow below for full-depth property proofs.

**Tiếng Việt.** Với `option profile Q3A-FOUR-STATE-DEVELOPMENT`, lệnh `--elaborate-project` nhận mảng tín hiệu unpacked có phần tử độ rộng cố định, tối đa 1.048.576 bit logic mỗi mảng. Bản phát triển dựng và phát lại mô hình cho mảng unpacked nội bộ đến 32.768 bit logic mỗi mảng. Cổng unpacked giữ giới hạn 4.096 bit, còn vector packed giữ giới hạn 8.192 bit. Đường chứng minh Four-State lấy mẫu một clock hỗ trợ mảng đến 8.192 bit. Đường chứng minh giá trị chính xác theo mức clock hỗ trợ mảng nội bộ đến 32.768 bit đối với các phép toán được hỗ trợ. Khi từ chối mảng lớn hơn ở bước dựng mô hình, công cụ báo vị trí khai báo, độ sâu, độ rộng phần tử và tổng số bit. Để thử bộ nhớ một clock theo mô hình exact-memory, build với `-EnableDevelopmentMemory` và chạy `dev-prove-memory` với `--max-cells`. Lệnh tự chọn profile nội bộ `Q3A-EXACT-MEMORY-DEVELOPMENT`. SRAM hai clock trong báo cáo 0912 đã qua bước elaboration của Four-State. Dùng replay lấy mức clock từ đầu vào để tạo waveform Four-State đủ độ sâu. Dùng `--expect` để kiểm tra giá trị chính xác trong giới hạn bước, hoặc dùng quy trình Event Mask nhị phân ở phần dưới để chứng minh thuộc tính trên đủ độ sâu.

Bản build với `-EnableDevelopmentMemory` bổ sung `dev-prove-memory` và `dev-verify-memory` cho cấu hình bộ nhớ đồng bộ một clock đang thử nghiệm. Cần một manifest dự án, tên assertion, thư mục bằng chứng và giới hạn số ô nhớ. Bản build phát triển hiện công bố thư mục bằng chứng sau khi cả ba chứng chỉ đã được kiểm tra. Khi mở lại kết quả, công cụ dựng lại mô hình từ mã nguồn rồi xác minh riêng chứng chỉ đọc, ghi và thuộc tính chính. [Cách build và chạy thử](specs/004-phase2-subsystem/memory-and-equivalence-review.md#development-command-line)

Dùng `--activation-frames N` với lệnh chứng minh hoặc mở lại chứng chỉ để kiểm tra assertion có mẫu đánh giá trong N bước chuyển trạng thái. Kết quả phân biệt mẫu đã phát lại, mẫu còn phụ thuộc giả định tương lai và trường hợp chưa tìm được mẫu trong giới hạn. Khi các giả định mâu thuẫn trong phạm vi đã kiểm tra, công cụ trả `INCONSISTENT`. [Kiểm tra kích hoạt assertion](specs/004-phase2-subsystem/memory-and-equivalence-review.md#assumption-feasibility-and-assertion-activation)

Thêm `--diagnose-range` khi chạy `dev-prove-memory` để yêu cầu tìm vị trí đọc hoặc ghi vượt biên. Khi phát lại được trace, công cụ trả tệp, dòng, địa chỉ và khoảng hợp lệ tại mẫu lỗi đầu tiên của trace. [Chi tiết chẩn đoán](specs/004-phase2-subsystem/memory-and-equivalence-review.md#range-diagnostics) Dùng `--range-trace FILE` để lưu trace và `dev-verify-memory-range` để mở lại bằng đúng manifest cùng thuộc tính. [Lệnh lưu và mở lại](specs/004-phase2-subsystem/memory-and-equivalence-review.md#save-and-reopen-a-range-trace) Dùng `dev-gui-memory-range` để xem dạng sóng và mã RTL tại mẫu lỗi trên Windows. [Lệnh mở giao diện](specs/004-phase2-subsystem/memory-and-equivalence-review.md#native-windows-range-viewer)

### Thử nghiệm kiểm chứng nhiều miền clock

Bản build riêng với `-EnableDevelopmentEventMask` cung cấp `dev-check-events` và `dev-verify-events`. Các lệnh lấy manifest dự án, tên thuộc tính, thư mục lưu bằng chứng và giới hạn số bước toàn cục khi chạy kiểm tra. Trace ghi cả bước toàn cục lẫn mẫu riêng theo miền clock. Thêm hai lệnh `dev-prove-events` và `dev-verify-event-proof` để chứng minh an toàn theo mô hình cạnh đã chọn và xác minh lại chứng chỉ. Công cụ giữ trạng thái chưa kết luận khi trace vẫn còn nghĩa vụ giả định. [Cách build và chạy thử](specs/004-phase2-subsystem/multi-clock-scheduling-review.md#development-event-commands)

**English.** In the current development source build, `Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT` supports up to 1,024 words and 32,768 total bits per inferred unpacked memory. Both limits apply to the same array. Each address bit is preserved. The issue 0912 SRAM uses two independent clock events, active-low write masks, and the pre-edge value on simultaneous read and write. Use `dev-export-event-vcd` after checking a cover or counterexample to export its validated waveform. This profile uses binary signal values. [SRAM qualification](docs/Q3AFORMAL_REVIEW_AND_OPTIMIZATION.md#full-depth-event-mask-sram-candidate)

**Tiếng Việt.** Bản build phát triển từ mã nguồn hiện tại hỗ trợ tối đa 1.024 từ và 32.768 bit cho mỗi bộ nhớ unpacked trong profile `Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT`. Mỗi mảng phải đáp ứng cả hai giới hạn. Mô hình giữ đủ các bit địa chỉ. Ca SRAM 0912 dùng hai sự kiện clock độc lập, mặt nạ ghi tích cực mức thấp và giá trị trước cạnh khi đọc ghi đồng thời. Dùng `dev-export-event-vcd` sau khi kiểm tra cover hoặc counterexample để xuất waveform đã xác minh. Profile này dùng giá trị tín hiệu nhị phân. [Kết quả kiểm tra SRAM](docs/Q3AFORMAL_REVIEW_AND_OPTIMIZATION.md#full-depth-event-mask-sram-candidate)

Với bản build bật event-mask synthesis, dùng `q3aformal-sourcecheck properties project.q3a --json` để xem tên property sau elaboration, vị trí nguồn và miền clock gốc. Dùng tên đó cho `dev-check-events` hoặc `dev-prove-events`. Truyền cùng `--parameter NAME VALUE` khi cần liệt kê theo một cấu hình cụ thể.

With a build that enables event-mask synthesis, run `q3aformal-sourcecheck properties project.q3a --json` to get the elaborated property names, source locations, and original clock domains. Pass those names to `dev-check-events` or `dev-prove-events`. Use the same `--parameter NAME VALUE` overrides when listing a particular configuration.

Với cover, `dev-prove-events` thử tìm witness hữu hạn qua tối đa bốn transition trước khi chạy PDR. Nếu tìm được, tool phát hành witness và xác minh lại từ RTL. Nếu không tìm được hoặc bounded query chạm giới hạn tài nguyên, tool chuyển sang PDR; kết quả bounded miss không được xem là chứng minh unreachable.

For cover properties, `dev-prove-events` first searches for a finite witness through at most four transitions. A found witness is published and revalidated from RTL. If the bounded query misses or reaches a resource limit, the command proceeds to PDR; a bounded miss is never treated as proof of unreachability.

Với assertion Event Mask, thêm `--state-refinement on` vào `dev-prove-events` để thử tinh chỉnh trạng thái. Công cụ giữ nguyên lịch cạnh clock, reset tổng hợp và trạng thái của bộ theo dõi thuộc tính. Phần thử tinh chỉnh dùng tối đa một phần tám ngân sách truy vấn PDR. Q3AFORMAL dành phần ngân sách còn lại cho PDR trên mô hình đầy đủ nếu cần. Chứng chỉ và phản ví dụ được kiểm tra trên mô hình đầy đủ. Đối tượng JSON `pdr_search` báo số truy vấn và số lần dựng công thức SAT. Nếu bật tinh chỉnh, `state_refinement` báo thêm số vòng và số phản ví dụ chỉ xuất hiện trong mô hình trừu tượng.

For Event Mask assertions, add `--state-refinement on` to `dev-prove-events` to try state refinement. The abstraction retains clock scheduling, synthesized reset scheduling, and property monitor state. The trial uses at most one eighth of the PDR query budget, leaving the rest for exact PDR if needed. Certificates and counterexamples are checked against the full model. The `pdr_search` JSON object reports the query and SAT formula build counts, and `state_refinement` adds the round and spurious counterexample counts when enabled.

**Thử lại bằng mã hóa compact / Compact encoding retry.** Với assertion Event Mask, khi manifest không chỉ định `event_cnf`, `dev-prove-events` có thể thử lại một lần bằng `compact-v1` nếu SAT chạm giới hạn lan truyền. Lần thử dùng phần ngân sách truy vấn còn lại và giữ hạn thời gian, giới hạn bộ nhớ của lệnh. Trường `pdr_search.compact_retry` ghi nhận lần thử lại. Dùng cùng manifest với `dev-verify-event-proof` để xác minh chứng chỉ. Tùy chọn `--state-refinement on` tiếp tục dùng luồng tinh chỉnh riêng.

For Event Mask assertions with no manifest `event_cnf` setting, `dev-prove-events` can retry once with `compact-v1` after the SAT propagation limit. The retry uses the remaining query budget and the original time and memory limits. The `pdr_search.compact_retry` field records the retry. Use the same manifest with `dev-verify-event-proof` to check the certificate. The `--state-refinement on` option continues to use its separate refinement flow.

**Phạm vi R151.** Bản development có Event Mask hỗ trợ liệt kê thuộc tính bằng cả `properties` và `properties --json`. Chạy proof và xác minh lại bằng các lệnh `dev-*` tương ứng. Phạm vi này yêu cầu build với `-EnableDevelopmentEventMask`. Profile vẫn ở trạng thái development đối với `prove` và `prove-batch`.

**R151 scope.** The Event Mask development build supports property discovery through both `properties` and `properties --json`. Use the corresponding `dev-*` commands for proof and revalidation. This workflow requires `-EnableDevelopmentEventMask`. The profile remains in development for `prove` and `prove-batch`.

Với thiết kế có reset bất đồng bộ, manifest phiên bản 2 có thể khai báo `initial_reset i_rst_n_main active_low` (hoặc `active_high` theo RTL). Khai báo này chỉ hợp lệ với event-mask synthesis development profile và reset input một bit được RTL dùng thực sự. Nó giả định reset đang được assert tại frame 0; công cụ khởi tạo mức reset trước đó ở trạng thái deassert để transition đầu tiên mô phỏng sự kiện assert reset. Trạng thái RTL vẫn tự do tại frame 0; các property chức năng cần dùng `disable iff` hoặc kiểm tra sau reset theo đúng contract. Không có giả định reset nào được thêm tự động.

Manifest phiên bản 2 cũng hỗ trợ `initial STATE_SIGNAL VALUE` để ràng buộc rõ trạng thái tuần tự tại frame 0 cho các engine BMC, induction và PDR. Giá trị là số unsigned thập phân hoặc có tiền tố `0b`, `0o`, `0x`, và phải vừa độ rộng tín hiệu. Ví dụ `initial fifo_count 0x7` đặt thanh ghi đếm 3 bit bằng 7. Directive này chỉ ràng buộc trạng thái đầu, không thay đổi RTL và không tự suy ra reset. Tên tín hiệu phải là trạng thái tuần tự trong model; input, tín hiệu tổ hợp, tên không tồn tại, khai báo lặp và giá trị tràn độ rộng đều bị từ chối. Ràng buộc được ghi trong model identity và được kiểm tra lại khi mở bundle.

**Việt.** Trong profile Event Mask và Four-State Development, cả `always` và `always_ff` đều nhận `@(posedge clk, negedge rst_n)` và `@(posedge clk or negedge rst_n)`. Mỗi process có một cạnh clock và tối đa một cạnh reset bất đồng bộ. Chế độ chứng minh SVA lấy mẫu Four-State dùng một clock. Khi thiết kế dùng cả hai cạnh trên clock đó, trace lấy mẫu lần lượt theo cạnh lên và cạnh xuống. Nếu reset active-high, dùng `posedge rst` và điều kiện ngoài cùng `if (rst)`. Reset có thể cập nhật thanh ghi giữa hai mẫu clock. Dùng `dev-check-events` hoặc `dev-prove-events` với profile Event Mask. Với mô hình Four-State lấy mẫu tại cạnh clock, dùng `dev-prove-four-state --assume-binary-async-reset` để mô hình hóa reset nhị phân, kể cả xung reset giữa hai mẫu. Dùng lại `--assume-binary-async-reset` khi mở chứng chỉ bằng `dev-verify-four-state`.

**English.** In the Event Mask and Four-State development profiles, both `always` and `always_ff` accept `@(posedge clk, negedge rst_n)` and `@(posedge clk or negedge rst_n)`. Each process has one clock edge and at most one asynchronous reset edge. For active-high reset, use `posedge rst` with the outer guard `if (rst)`. Sampled Four-State SVA proofs use one clock. When the design uses both edges on that clock, traces alternate positive and negative edge samples. Reset can update registers between clock samples. Use `dev-check-events` or `dev-prove-events` for the Event Mask profile. In sampled Four-State, use `dev-prove-four-state --assume-binary-async-reset` to model binary resets, including pulses between clock samples. Use the same `--assume-binary-async-reset` option when reopening the certificate with `dev-verify-four-state`.

**Việt.** Với một assertion Event Mask, dùng `--invariant-signal NAME` để kiểm tra quy nạp một biểu thức Boolean được đặt tên bằng tín hiệu một bit trong mã nguồn. Công cụ kiểm tra khởi tạo, bảo toàn qua mỗi bước và hệ quả an toàn. Nếu một nghĩa vụ có nghiệm, kết quả là `INCONCLUSIVE` và không có chứng thư mới. Truyền cùng tên tín hiệu khi xác minh lại.

**English.** For an Event Mask assertion, use `--invariant-signal NAME` to certify a source-defined Boolean predicate represented by a one-bit signal. Q3AFORMAL checks initiation, consecution, and safety with separate DRAT obligations. A satisfiable obligation yields `INCONCLUSIVE` with the obligation name and no new certificate. Use the same signal name on revalidation.

```text
q3aformal-sourcecheck dev-prove-events project.q3a --property p_safe --output-dir proof --invariant-signal invariant_ok
q3aformal-sourcecheck dev-verify-event-proof project.q3a --property p_safe --evidence-dir proof --invariant-signal invariant_ok
```

**Việt.** Với assertion Event Mask kiểm tra trực tiếp một tín hiệu một bit đã đặt tên, tool có thể tự thử chứng minh tín hiệu đó là bất biến. Nếu ứng viên không đủ, tool tiếp tục tìm bất biến bằng PDR. Chứng chỉ tự động mở lại bằng `dev-verify-event-proof` với cùng manifest và tên assertion.

**English.** For an Event Mask assertion that directly checks a named one-bit signal, Q3AFORMAL can first try to prove that signal as an invariant. It continues with PDR search if the candidate is insufficient. Reopen an automatically generated certificate with `dev-verify-event-proof` using the same manifest and assertion name.

**Việt.** Với một số assertion Event Mask có `$past`, tool cũng thử chứng minh điều kiện giữ dữ liệu ở mỗi bước toàn cục rồi kiểm tra điều kiện đó có kéo theo assertion gốc. Các cạnh lấy mẫu và điều kiện reset của assertion gốc vẫn được dùng khi xác minh chứng chỉ.

**English.** For supported Event Mask assertions with `$past`, Q3AFORMAL can also try the lowered history predicate as an invariant at every global step. The certificate checks that it implies the original assertion with its sampling and reset guards.

For an asynchronous-reset design, a version 2 manifest may declare `initial_reset i_rst_n_main active_low` (or `active_high`, matching the RTL). This directive is limited to the event-mask synthesis development profile and a one-bit input actually used as an RTL asynchronous reset. It assumes reset is asserted at frame zero and initializes the previous reset level to deasserted so the first transition models reset assertion. RTL state remains unconstrained at frame zero; functional properties must disable during reset or check behavior after reset according to the approved contract. Q3AFORMAL never adds a reset assumption implicitly.

In Event Mask synthesis, a one-bit asynchronous control can use input bits, constants, aliases, NOT, AND, OR, XOR, XNOR and a one-bit conditional mux. It can also depend on bits from one clocked register when the process has one asynchronous control. An input-driven assertion can update the target with its clock held. A register-driven assertion is evaluated after the clocked update. Reset release alone holds the target state. A derived clock can be an input, an alias, a one-bit inversion, a supported low-transparent latch-and gate, or a mux of supported clocks. Mux selection must be independent of edge-triggered state. Clock edges use consecutive settled digital levels, including edges caused by a change in mux select.

Trong Event Mask synthesis, tín hiệu bất đồng bộ một bit có thể dùng bit đầu vào, hằng, alias, NOT, AND, OR, XOR, XNOR và mux một bit. Biểu thức cũng có thể dùng các bit của một thanh ghi cập nhật theo clock khi tiến trình có một tín hiệu điều khiển bất đồng bộ. Cạnh kích hoạt từ đầu vào có thể cập nhật thanh ghi đích khi clock đứng yên. Cạnh do thanh ghi nguồn tạo ra được xét sau lần cập nhật theo clock. Chỉ nhả reset thì thanh ghi đích giữ nguyên giá trị. Clock dẫn xuất có thể là đầu vào, alias, phép đảo một bit, cổng latch-and mức thấp được hỗ trợ, hoặc mux của các clock được hỗ trợ. Tín hiệu chọn mux phải độc lập với trạng thái kích theo cạnh. Công cụ lấy cạnh từ hai mức số đã ổn định liên tiếp, kể cả cạnh do tín hiệu chọn mux thay đổi.

A version 2 manifest can also constrain sequential state directly at frame zero with `initial STATE_SIGNAL VALUE`; this applies to bounded model checking, induction, and PDR. Use an unsigned decimal value or a `0b`, `0o`, or `0x` binary, octal, or hexadecimal value that fits the signal width, for example `initial fifo_count 0x7` for a 3-bit counter. This directive constrains only the initial state, preserves the RTL transition relation, and does not imply reset. The signal must be a sequential state variable in the lowered model. Inputs, combinational signals, unknown names, duplicate constraints, and out-of-range values are rejected. The value is included in model identity and source-backed bundle verification.

Với profile sản phẩm một clock, thêm `reset rst_n active_low cycles 2` vào manifest phiên bản 2 để bắt đầu chứng minh từ trạng thái sau hai cạnh reset. Có thể khai báo nhiều đầu vào reset, mỗi đầu vào giữ mức assert từ đầu trong 1 đến 32 cạnh. Reset có thời lượng ngắn hơn sẽ nhả trước khi chuỗi kết thúc. Cấu hình lượt chạy ghi lại các khai báo này.

For a single-clock product profile, add `reset rst_n active_low cycles 2` to a version 2 manifest to start the proof from the states reachable after two reset edges. Multiple reset inputs may have durations of 1 to 32 edges. All start asserted and shorter resets release during the remaining edges. Assertions and assumptions start at frame zero after the reset sequence. The run configuration records each reset declaration.

Với event-mask synthesis development profile, khai báo miền cho từng reset bằng `reset SIGNAL active_low|active_high cycles N clock DOMAIN`. Thêm một dòng `reset_step` cho mỗi bước khởi tạo. Liệt kê các miền trên cùng một dòng để tạo cạnh đồng thời, hoặc dùng `reset_step none` cho một bước không có cạnh clock. Dùng `DOMAIN:fall` cho cạnh xuống. Mỗi reset giữ mức assert đến hết số cạnh đã khai báo của miền tương ứng. Thuộc tính bắt đầu lấy mẫu ở frame 0 sau bước khởi tạo cuối cùng. Các khai báo này được ghi vào cấu hình lần chạy và không dùng chung với `initial_reset`.

In the event-mask synthesis development profile, use `reset SIGNAL active_low|active_high cycles N clock DOMAIN` to assign a clock domain to each reset. Add one `reset_step` line per startup step. List domains on the same line to schedule simultaneous edges, use `reset_step none` for a step without clock edges, and use `DOMAIN:fall` for a falling edge. Each reset stays asserted through its specified number of domain edges. Property sampling starts at frame zero after the last startup step. The run configuration records these directives, which cannot be combined with `initial_reset`.

Startup directives accept a known clock alias. The alias schedules the same physical edge as its canonical clock, with polarity reversed for an inverted alias. Listing an alias and its canonical edge on the same line counts that edge once.

Các khai báo khởi tạo chấp nhận bí danh clock đã được nhận diện. Bí danh dùng chung cạnh vật lý với clock gốc và đảo cực tính nếu tín hiệu clock bị đảo. Nếu cùng một dòng liệt kê cả bí danh lẫn cạnh gốc tương ứng, công cụ chỉ đếm cạnh đó một lần.

```text
reset src_rst_n active_low cycles 1 clock src_clk
reset dst_rst active_high cycles 2 clock dst_clk
reset_step src_clk dst_clk
reset_step none
reset_step dst_clk
```

Nếu lịch sự kiện dùng mức clock, cần một bước để clock xuống thấp giữa hai cạnh lên liên tiếp. Thêm `option startup_image sliced-v1` để chỉ dựng các biểu thức cần cho trạng thái sau reset và điều kiện lịch clock. Khi dùng cùng `--model cone`, công cụ thu gọn mô hình tại chỗ. Nếu tìm thấy witness, công cụ dựng lại mô hình đầy đủ để kiểm tra witness. Khi phát lại trace, dùng lại manifest đã tạo trace.

When the schedule derives events from clock levels, allow an intervening step for the clock to go low between rising edges. Add `option startup_image sliced-v1` to build only the expressions needed for the post-reset state and clock schedule constraints. With `--model cone`, Q3AFORMAL reduces the model in place. When search finds a witness, Q3AFORMAL rebuilds the full model to check it. Use the original manifest when replaying a trace.

Trong profile phát triển event-mask synthesis, thêm `input_domain i_ack clk_dst` vào manifest phiên bản 2 để giữ đầu vào dữ liệu `i_ack` ổn định giữa các cạnh của `clk_dst`. Trước cạnh đầu tiên, giá trị giữ là tự do. Tại bước có cạnh của miền đã khai báo, giá trị mới có thể được lấy mẫu bởi mọi miền cùng có cạnh. Clock, tín hiệu dùng để tạo clock và reset bất đồng bộ không dùng directive này.

In the event-mask synthesis development profile, add `input_domain i_ack clk_dst` to a version 2 manifest to hold data input `i_ack` between edges of `clk_dst`. Before the first edge, the held value is unconstrained. On a step with an edge in the declared domain, every domain with a simultaneous edge can sample the new value. Clock signals, clock dependencies, and asynchronous resets are ineligible.

Các lệnh `dev-*-events` hỗ trợ process RTL theo cạnh xuống, ví dụ `always_ff @(negedge clk or negedge rst_n)`. Có thể dùng dấu phẩy thay cho `or`. Khi mô hình có process cạnh xuống, các sự kiện clock được tính từ mức clock hiện tại và mức ở bước trước. Trace hiển thị cạnh xuống dưới tên miền `negedge clk`. Các assertion vẫn dùng `posedge` trong phạm vi này.

The event commands support falling-edge RTL processes such as `always_ff @(negedge clk or negedge rst_n)`. A comma can separate the two events. When the design contains a falling-edge process, Q3AFORMAL derives clock events from consecutive clock levels. The trace lists the falling edge under a domain name such as `negedge clk`. Assertion sampling remains rising-edge in this profile.

Với `dev-check-events`, công cụ tự chọn mã hóa XOR `compact-v7` cho 4 đến 7 bước và `compact-v8` từ 8 bước. Manifest có thể chọn rõ mã hóa bằng `option event_cnf compact-v7` hoặc `option event_cnf compact-v8`. Tốc độ phụ thuộc vào cấu trúc RTL và độ sâu. Kết quả `BOUNDED_INCOMPLETE` cho biết còn nghĩa vụ ở cuối cửa sổ.

With `dev-check-events`, Q3AFORMAL selects XOR encoding `compact-v7` for four through seven steps and `compact-v8` from eight steps. A manifest can select an encoding explicitly with `option event_cnf compact-v7` or `option event_cnf compact-v8`. Search cost depends on the RTL structure and bound. A `BOUNDED_INCOMPLETE` result means obligations remain open at the window boundary.

When available, the `boundary` object identifies the last global step and which obligations were open in one reachable assignment. It records whether the target was open and names the assumptions open in that assignment. The `window_sat` object gives separate counts of returned SAT queries, decisions, propagations, and conflicts by search stage. When a running SAT query stops at a command checkpoint, `interrupted_sat` reports its stage and partial counts.

Khi có trường `boundary`, kết quả cho biết bước toàn cục cuối, trạng thái chờ của thuộc tính đang kiểm tra và tên các giả định còn chờ trong một mẫu trạng thái biên. Trường `window_sat` ghi riêng số truy vấn SAT đã trả kết quả, số quyết định, số lan truyền và số xung đột theo từng pha tìm kiếm. Khi truy vấn SAT đang chạy bị dừng tại điểm kiểm tra tài nguyên, `interrupted_sat` ghi tên pha và các bộ đếm đến thời điểm dừng.

Để mở trace đa clock trong giao diện Windows, dùng bản build phát triển và chạy lệnh dưới đây với đúng manifest và tên thuộc tính của lần tạo trace. Giao diện kiểm tra trace trước khi mở và hiển thị bước toàn cục, mẫu riêng của từng clock hoặc trạng thái không có cạnh ở bước đang chọn.

```powershell
& $exe dev-gui-events project.q3a --property c_hit --evidence-dir event-witness
```

Trace gốc `witness.q3t` cũng lưu các thanh ghi của checker đã được đưa vào mô hình. Dùng tên phân cấp tính từ top, ví dụ `u.mon.m_d`, để đọc giá trị bằng lệnh sau.

The native `witness.q3t` trace includes checker registers present in the lowered model. Use the signal's hierarchical name relative to the top, such as `u.mon.m_d`, to read its values.

```powershell
& $exe trace window event-witness/witness.q3t --first 0 --last 0 --signal u.mon.m_d
```

Để xem bằng trình waveform khác, chạy lệnh dưới đây trong PowerShell 7. Lệnh xác minh lại witness từ source rồi xuất Value Change Dump (VCD) gồm các tín hiệu RTL và checker. Giữ `witness.q3t` và `witness.schedule` để xác minh lại bằng chứng formal.

Use the following command in PowerShell 7 to export a source-replayed event witness as a Value Change Dump (VCD) with both RTL and checker signals. Keep `witness.q3t` and `witness.schedule` for formal evidence revalidation.

```powershell
& $exe dev-export-event-vcd project.q3a --property c_hit --evidence-dir event-witness > event-witness.vcd
```

Đọc lại file bằng `trace import-vcd event-witness.vcd --q3a-roundtrip` để kiểm tra cấu trúc waveform. File VCD nhập lại dùng để hiển thị và có `formal_evidence: false`.

Use `trace import-vcd event-witness.vcd --q3a-roundtrip` to check the imported waveform structure. The imported VCD is for display and has `formal_evidence: false`.

## 4. Chuẩn bị project RTL

Các lệnh project nhận một manifest `.q3a`. Manifest xác định top module, parameter override tùy chọn và danh sách source theo thứ tự đọc.

Ví dụ thư mục project:

```text
my_design/
  project.q3a
  rtl/
    counter.sv
    top.sv
```

Nội dung `my_design/project.q3a`:

```text
Q3AFORMAL_PROJECT 1
top my_top
parameter WIDTH 8
source "rtl/counter.sv"
source "rtl/top.sv"
```

Quy tắc manifest:

- Dòng đầu tiên không trống hoặc comment phải là `Q3AFORMAL_PROJECT 1`.
- Khai báo đúng một `top IDENTIFIER`.
- Có thể khai báo `parameter NAME VALUE` nhiều lần để override parameter. Không được khai báo trùng tên.
- Cần ít nhất một dòng `source "relative/path.sv"`; thứ tự source được giữ nguyên.
- Dòng trống và dòng bắt đầu bằng `#` được bỏ qua.
- Source path tính từ thư mục chứa manifest. Không dùng đường dẫn tuyệt đối, thành phần `..`, file không tồn tại, hoặc đường dẫn trỏ ra ngoài thư mục project.
- Không liệt kê cùng một file nhiều lần.
- Input hiện tại là Verilog/SystemVerilog trong subset parser hỗ trợ. Manifest phiên bản 2 dùng được object-like macro và include với đường dẫn tương đối. VHDL và các cấu trúc SystemVerilog ngoài profile còn ngoài phạm vi.

Có thể dùng manifest mẫu trong repository: `prototype/counter4.q3a`.

### Nạp filelist RTL / Load an RTL filelist

Dùng manifest phiên bản 2 nếu dự án đã có danh sách nguồn `.f`. Trong ví dụ dưới đây, `rtl/files.f` nằm cạnh `rtl/top.sv` và thư mục `rtl/include`.

Use a version 2 manifest when the project already has a `.f` source list. In this example, `rtl/files.f` sits alongside `rtl/top.sv` and the `rtl/include` directory.

```text
Q3AFORMAL_PROJECT 2
top my_top
filelist "rtl/files.f"
```

```text
+incdir+include
+define+DATA_WIDTH="(8 + 8)"
top.sv
```

Filelist khai báo trực tiếp và filelist nạp qua `-F` tìm các mục theo thư mục chứa chính filelist. Với `-f`, các mục tính từ thư mục chứa manifest. Khai báo `source_root` trước `filelist` nếu nguồn nằm ở thư mục dùng chung. Thêm `-y ./lib` để tìm module theo tên tệp. Có thể chọn thứ tự hậu tố bằng `+libext+.sv+.v`. Tệp khai báo trực tiếp được ưu tiên. Khai báo package trực tiếp theo thứ tự biên dịch.

A directly declared filelist and a list loaded through `-F` resolve entries relative to their own directory. A list loaded through `-f` resolves entries from the manifest directory. Declare `source_root` before `filelist` for shared sources. Add `-y ./lib` for module lookup by filename. Use `+libext+.sv+.v` to set suffix order. Explicit source files take precedence. List packages explicitly in compilation order. [Filelist and manifest syntax](prototype/source/source_manager/README.md#manifest-format)

## 5. Các lệnh chạy

Trong PowerShell, đặt biến cho executable để các ví dụ ngắn hơn:

```powershell
$q3a = '.\prototype\bin\q3aformal-sourcecheck.exe'
```

### 5.1 Đọc manifest và tạo input identity

```powershell
& $q3a .\prototype\counter4.q3a
```

Output gồm profile, top module, parameter, SHA-256 của toàn bộ input và SHA-256 của từng source. Lệnh này chỉ xác nhận project input đã được đọc; nó không parse hoặc prove RTL.

### 5.2 Tokenize hoặc parse một source

```powershell
& $q3a --lex .\prototype\corpus\source-model-vectors\counter4_pass.sv
& $q3a --parse .\prototype\corpus\source-model-vectors\counter4_pass.sv
```

- `--lex` in token, loại token và vị trí trong source.
- `--parse` kiểm tra cú pháp subset parser và in module cùng số lượng construct nhận diện được.
- `Q3A_SYNTAX_OK` chỉ biểu thị parse thành công, không biểu thị elaboration hoặc proof thành công.

### 5.3 Parse toàn bộ source trong project

```powershell
& $q3a --parse-project .\prototype\supported-parse.q3a
```

Mỗi source được parse theo thứ tự trong manifest. Nếu một source lỗi, lệnh trả lỗi và dừng.

#### Truy vết macro

Đặt `$q3a` trỏ đến tệp thực thi đã build từ mã nguồn, rồi chạy lệnh với manifest phiên bản 2. Đầu ra JSON chứa các token đã tiền xử lý và nguồn gốc macro theo thứ tự tệp trong manifest. [Build trên Windows / Windows source build](#build-từ-mã-nguồn)

```powershell
& $q3a --preprocess-project .\prototype\pdr-pipeline.q3a > preprocess.json
```

Trường `source_set_sha256` khớp với lần chạy proof dùng cùng thiết lập manifest. Trong mỗi bản ghi mở rộng, `invocation` là nơi gọi macro ngoài cùng. `steps` liệt kê các định nghĩa đã dùng theo thứ tự xử lý. Khoảng token bắt đầu tại `output_begin` và kết thúc ngay trước `output_end`. Macro dùng làm tên tệp include hoặc sinh kết quả rỗng có hai chỉ số bằng nhau.

### 5.4 Elaborate project

```powershell
& $q3a --elaborate-project .\prototype\parameterized-hierarchy.q3a
```

Output báo top module, parameter/localparam đã resolve, port, signal, static generate scope và hierarchy instance/connection trong phạm vi hỗ trợ. Elaboration hiện là một phần, chưa bao gồm toàn bộ semantics của SystemVerilog.

### 5.5 Xuất T-IR một phần

```powershell
& $q3a --lower-project .\prototype\counter4.q3a
```

Lệnh in JSON T-IR ra standard output. Schema hiện tại là `Q3A-TIR-0.5`. T-IR lưu các giá trị bit được ràng buộc rõ tại frame 0, cùng guard khởi tạo `$past` riêng cho antecedent và consequent; nếu không có khai báo initial nào thì trạng thái RTL vẫn tự do. Bundle T-IR `0.3` và `0.4` vẫn được mở theo schema cũ. T-IR có thể chứa biểu thức tổ hợp, next-state equation, SVA sequence automata và `$past` history equations tùy subset của input. Hierarchy hiện hỗ trợ property inline/named trong child đến ba cấp đã có regression; output scalar của child, kể cả state output, có thể nối vào bit-select hằng của packed bus nếu toàn bộ bit được phủ chính xác. Mỗi state lane vẫn là state riêng; property được namespace theo instance và clock/port được ánh xạ qua wrapper.

Có thể chuyển output sang file bằng shell redirection:

```powershell
& $q3a --lower-project .\prototype\counter4.q3a > .\counter4.tir.json
```

Hiện không có tùy chọn `--output`. `--lower-project` không chạy SAT solver và không đưa ra kết quả PROVEN/FAIL cho property RTL.

### 5.6 Sinh transition relation CNF theo số bước hữu hạn

```powershell
& $q3a --transition-cnf .\prototype\lower-multi-process.q3a --frames 1 > .\transition.cnf
```

`N` là chỉ số frame cuối cùng: lệnh tạo frame `0` đến `N` và `N` transition giữa chúng. Mỗi frame có biến riêng cho mọi bit tín hiệu. T-IR combinational equations được áp dụng trong từng frame; mỗi next-state equation nối trạng thái frame `t` sang frame `t+1`. Trạng thái RTL ban đầu không bị ràng buộc, trừ các bit được khai báo rõ trong T-IR (ví dụ reset frame-zero ở event-mask profile). Các state validity do `$past` sinh ra được khởi tạo bằng 0 theo model contract.

Output gồm comment `c q3a_transition_cnf`, các dòng `c q3a_signal` ánh xạ frame/tín hiệu/bit sang biến SAT, rồi header và clauses DIMACS. Chạy SAT solver nội bộ trên file đó bằng `--sat-dimacs`. Ví dụ kiểm tra một chuyển trạng thái cụ thể bằng assumptions cần dùng số biến từ các dòng ánh xạ:

```powershell
& $q3a --sat-dimacs .\transition.cnf --assume <signed-literal> --assume <signed-literal>
```

Lệnh này chỉ sinh transition relation. Nó chưa thêm query từ `assert property`, assume môi trường, hoặc cover. Vì vậy SAT/UNSAT của file relation tự nó không phải kết quả formal verification cho property RTL. Hiện giới hạn transition depth là 10,000; bit-blaster có giới hạn packed width nội bộ 8.192 bit cho các toán tử, phép chọn và quy tắc sizing được hỗ trợ. Mảng bộ nhớ trong profile event-mask có giới hạn riêng là 64 phần tử và 4.096 bit. Profile cơ sở dùng một clock domain.

### 5.7 Chạy bounded check cho assertion

```powershell
& $q3a --bmc .\prototype\bmc-scalar.q3a --property p_can_fail --frames 3
```

Thêm `--vcd <file.vcd>` để lưu trace của counterexample hoặc cover witness đã replay thành công:

```powershell
& $q3a --bmc .\prototype\bmc-state-failure.q3a `
    --property p_q_tracks_a --frames 1 `
    --vcd .\q3aformal-witness.vcd --html .\q3aformal-witness.html
```

Lệnh tạo transition relation từ frame `0` đến `N`, áp các assumption được hỗ trợ, rồi tìm một violation của assertion trong bound. Query hỗ trợ assertion scalar, standalone linear sequence assertion, và implication tuyến tính `|->`/`|=>`; mỗi term có predicate một bit, delay hằng, finite range ##[m:n], và positive bounded consecutive repetition. Biểu thức được hỗ trợ gồm các phép toán được liệt kê ở mục 1 và static bit/part select trên packed vector có range xác định. Với standalone sequence assertion, mỗi complete property-start phải có ít nhất một match path; start không đủ maximum horizon được báo incomplete. Mỗi match end của antecedent tạo obligation riêng. Một obligation chỉ được kiểm tra khi toàn bộ horizon tối đa của consequent nằm trong bound; các obligation vượt quá frame cuối bị hoãn khỏi query hữu hạn. Scalar và linear sequence assumptions được áp cho các start có complete match trong bound; implication assumptions được áp cho từng antecedent match có consequent horizon hoàn chỉnh. `$past` chỉ hoạt động khi history guard đã valid.

Các trạng thái:

- `BOUNDED_FAIL`: tìm được counterexample trong giới hạn đã yêu cầu. Trước khi status này được in, Q3AFormal decode model SAT thành các giá trị tín hiệu theo frame rồi replay độc lập các phương trình T-IR, assumptions và assertion đang xét. Replay phải hợp lệ; nếu không, lệnh báo lỗi thay vì công bố counterexample. Output có candidate frame và các dòng `Q3A_BMC_TRACE_SIGNAL` cho từng tín hiệu/frame; đây là trace dạng text.
- `BOUNDED_PASS`: không tìm thấy violation trong bound. Đây không phải chứng minh unbounded.
- `INCONSISTENT_MODEL_OR_ASSUMPTIONS`: transition relation và assumptions không có model thỏa.
- `UNKNOWN`: SAT solver chạm giới hạn hoặc không kết luận. Với cover query không tìm thấy witness trong bound, status cũng là `UNKNOWN`; xem trường `Q3A_BMC_COVER_RESULT` để biết reason.
- `Q3A_BMC_WAVEFORM WRITTEN`: VCD đã lưu sau replay thành công; nếu query không tạo witness thì output là `NOT_WRITTEN` và không tạo file.

Lệnh sản phẩm `prove` tự lưu counterexample BMC đã replay thành công trong `q3aformal-results/witness-<id>` dưới thư mục làm việc hiện tại nếu không truyền `--bundle-dir`. Việc này chỉ tạo bundle khi có witness; lượt không có counterexample không tạo bundle mặc định. Lệnh legacy `--bmc` không tự chọn thư mục này.

VCD ánh xạ mẫu số `N` sang timestamp `N` với timescale `1ns`. File giữ bit clock theo witness và biểu diễn cạnh lấy mẫu bằng tín hiệu kiểu `event` trong scope riêng. Timestamp thể hiện bước lấy mẫu rời rạc. Trình xem HTML mở tại mẫu witness và có nút `Witness frame` để quay lại mẫu đó.

Thêm `--html <file.html>` để tạo waveform viewer dạng HTML độc lập từ cùng witness đã replay hợp lệ. Mở file HTML bằng trình duyệt để xem waveform tín hiệu một bit và bus vector, lọc tín hiệu theo tên, điều chỉnh frame cursor bằng thanh trượt hoặc bấm trực tiếp trên waveform; giá trị hiện tại được hiển thị bên cạnh mỗi tín hiệu. Viewer dùng JavaScript/SVG tích hợp trong file, không tải thư viện hay tài nguyên mạng. Clock vẫn được thể hiện ngầm qua chỉ số frame. Nếu query không tạo witness đã xác thực, cả VCD và HTML đều không được tạo. Dùng tùy chọn này cho debug ở mức frame; đây chưa phải giao diện xem FSDB, timing gate-level hoặc waveform của simulator.

Cover scalar property, linear finite sequence, và linear implication goal có thể chạy bằng cùng lệnh `--bmc`:

```powershell
& $q3a --bmc .\prototype\bmc-scalar-cover.q3a --property property_check_1 --frames 0
& $q3a --bmc .\prototype\bmc-cover-implication.q3a --property c_nonoverlapped --frames 1
```

- `COVERED` kèm `Q3A_BMC_COVER_RESULT WITNESS_FOUND`: tìm thấy witness không vacuous và replay độc lập xác nhận equations, assumptions, cùng cover goal.
- `UNKNOWN` kèm `Q3A_BMC_COVER_RESULT NOT_FOUND_WITHIN_BOUND`: không tìm thấy witness trong giới hạn tìm kiếm. Đây không phải `UNREACHABLE`.

Linear implication cover yêu cầu có antecedent match và consequent match hoàn chỉnh trong bound; vacuous success không tính là reachability witness. Non-linear sequence forms và các dạng temporal ngoài automaton tuyến tính được hỗ trợ sẽ bị từ chối. Sequence expansion bị giới hạn ở 4,096 đường và 1,000,000 lần đánh giá predicate/frame. Output `Q3A_BMC_BOUNDARY_OBLIGATIONS` cho biết các assertion obligation bị bỏ qua vì consequent chưa đủ horizon trong bound. `BOUNDED_PASS` chỉ áp dụng cho obligation đầy đủ trong bound; không xem nó là `PROVEN`.

### Bounded model checking tăng dần / Incremental bounded model checking

`bmc-sweep` kiểm tra lần lượt từ 0 đến `N` transition của một assertion hoặc cover trong profile `Q3A-P0-R0.9.1` hoặc `Q3A-P0-R0.10`. Lệnh dùng lại mô hình và các frame đã mã hóa bằng bộ giải tích hợp. Khi tìm thấy ứng viên đầu tiên, Q3AFORMAL kiểm tra lại bằng BMC chuẩn để replay và xuất bundle. Nếu project có assumption nhiều mẫu, dùng `prove --engine bmc`.

`bmc-sweep` checks one assertion or cover at each depth from zero through `N` transitions in the `Q3A-P0-R0.9.1` or `Q3A-P0-R0.10` profile. It extends the existing encoded frames using the built-in solver. The first candidate is checked again in canonical BMC for replay and optional bundle export. For temporal assumptions, use `prove --engine bmc`.

```powershell
& $q3a bmc-sweep .\project.q3a --property p_example --frames 12 --timeout-ms 60000 --memory-mib 1024 --bundle-dir .\witness
& $q3a --verify-bundle .\witness --require-source-model
```

`stdout` trả một đối tượng JSON trên mỗi dòng. `BOUNDED_PASS` và `BOUNDED_COVER_MISS` giới hạn trong độ sâu đã kiểm tra. `boundary_incomplete` báo các nghĩa vụ còn mở tại biên. Mã thoát 0 là đã replay kết quả `BOUNDED_FAIL` hoặc `COVERED`. Mã 1 là chưa có kết luận ngoài phạm vi hữu hạn hoặc đã chạm giới hạn chạy. Mã 2 là lỗi đầu vào và mã 3 là lỗi engine.

Standard output contains one JSON object per line. `BOUNDED_PASS` and `BOUNDED_COVER_MISS` apply to the reported depth. `boundary_incomplete` identifies unfinished boundary obligations. Exit code 0 means a replayed `BOUNDED_FAIL` or `COVERED`. Code 1 indicates a bounded-only or interrupted result. Codes 2 and 3 indicate input and engine errors respectively. An explicit `--bundle-dir` saves the witness for either property kind. Without it, a replayed counterexample follows the existing default bundle location.

Dùng `--model cone` với `bmc-sweep` hoặc `dev-check-events` để bật mô hình rút gọn theo thuộc tính. JSON có `cone_signal_bits` và `full_signal_bits` cho các lượt chạy rút gọn. Công cụ chạy lại trên mô hình đầy đủ trước khi xuất witness để giữ nguyên quy trình replay.

Use `--model cone` with `bmc-sweep` or `dev-check-events` to enable property-directed model reduction. Qualified records include `cone_signal_bits` and `full_signal_bits`. Q3AFORMAL reruns candidate hits against the full model before publishing replay evidence.

Kết quả `dev-check-events` có trường `phase_us`, ghi thời gian theo micro giây cho các bước đã chạy, gồm dựng mô hình, cắt mô hình, mã hóa, giải và replay. Với ca dừng sớm, xem thêm `stop_detail`.

`dev-check-events` reports elapsed time in microseconds in `phase_us` for the stages reached, including source-model construction, projection, encoding, search and witness replay. Interrupted runs also report `stop_detail`.

#### Ghép chuỗi hữu hạn trong Event Mask / Finite sequence composition in Event Mask

Trong profile `Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT`, `dev-check-events` hỗ trợ `or`, `and`, `intersect` và `first_match(sequence)` với một miền lấy mẫu cho mỗi assertion. `or` giữ các điểm kết thúc của hai nhánh. `and` kết thúc tại điểm muộn hơn của hai match cùng bắt đầu. `intersect` yêu cầu hai match có cùng điểm bắt đầu và kết thúc. `first_match` giữ các match kết thúc sớm nhất của lần kích hoạt hiện tại. Dùng các chuỗi hữu hạn với điều kiện một bit. Match item trong `first_match`, chuyển clock trong cùng assertion và cận vô hạn nằm ngoài phạm vi này.

In `Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT`, `dev-check-events` supports `or`, `and`, `intersect` and `first_match(sequence)` with one sampling domain per assertion. `or` keeps the endpoints of either operand. `and` ends at the later endpoint of two matches that start together. `intersect` requires the same start and end samples. `first_match` keeps the earliest-ending matches for the current attempt. Use finite sequences with one-bit predicates. Match items in `first_match`, cross-clock handoffs within an assertion and unbounded ranges are outside this scope.

~~~systemverilog
first_response: cover property (@(posedge clk) disable iff (!rst_n)
    first_match((req ##[1:3] ack) or (req ##[1:3] retry)) ##1 ready);
~~~

Trường `sequence_monitor_state_bits` đếm các bit trạng thái do monitor chuỗi tạo trong mô hình đầy đủ trước khi thu gọn theo cone. / `sequence_monitor_state_bits` counts generated sequence-monitor state bits in the full model before projection.

Trong cùng profile Event Mask, `guard throughout sequence` yêu cầu guard đúng ở mọi mẫu từ đầu đến cuối match, kể cả các mẫu nằm trong khoảng delay. `inner within outer` giữ điểm kết thúc của outer nếu có một match inner nằm trọn trong khoảng đó. Hai toán tử dùng chung clock lấy mẫu của assertion và hỗ trợ `disable iff`.

In the same Event Mask profile, `guard throughout sequence` requires the guard at every sample from the start through the end of the match, including delay gaps. `inner within outer` keeps an outer endpoint when an inner match fits entirely inside that outer match. Both operators use the assertion's sample clock and support `disable iff`.

**Clock và reset mặc định / Default clock and reset.** Event Mask hỗ trợ `default clocking` và `default disable iff` ở phạm vi module và khối `generate`. Assertion dùng clock hoặc điều kiện disable tường minh nếu có. Khối `generate` kế thừa mặc định của phạm vi cha và có thể ghi đè. Clock và điều kiện disable được liên kết tại phạm vi khai báo mặc định. Module con dùng phạm vi riêng.

Event Mask supports `default clocking` and `default disable iff` in modules and generate blocks. Explicit clocking and disable conditions take precedence. Generate blocks inherit defaults from their enclosing scope and can override them locally. Default expressions use the names visible at the declaration, even if an inner block shadows those names. Child modules have their own scope. Defaults may appear after the assertions they govern. The supported clocking blocks declare a single edge without clocking items or skews.

~~~systemverilog
clocking monitor_clock @(posedge clk); endclocking
default clocking monitor_clock;
default disable iff !rst_n;

request_response: cover property (req ##1 ack);
explicit_clock: cover property (@(posedge other_clk) req ##1 ack);
~~~

**Chuyển tiếp giữa các clock / Clock handoff.** Event Mask hỗ trợ `@(posedge src_clk) req |-> @(posedge dst_clk) ack` và dạng `|=>`. Dạng `|->` dùng cạnh đích đầu tiên tại hoặc sau mẫu khớp của vế trái. Dạng `|=>` dùng cạnh đích đầu tiên đến sau. Dùng `##0` hoặc `##1` để ghép các chặng trong vế trái, vế phải hoặc chuỗi độc lập. Mọi điểm kết thúc của vế trái đều khởi động nghĩa vụ riêng. Khi vế phải bỏ clock tường minh, clock được kế thừa theo phạm vi dấu ngoặc. Delay và `$past` mặc định dùng clock của từng chặng. Chuỗi đặt tên không có tham số và chuỗi tuyến tính trong dấu ngoặc có thể chuyển clock nội bộ. Khi chuỗi kết thúc, phần tiếp nối bên ngoài dùng clock của nơi gọi.

Event Mask supports explicit handoffs on either edge of named one-bit signals. Overlapped implication selects the first destination edge at or after the antecedent match. Nonoverlapped implication selects the first strictly later destination edge. Each segment's delays and inferred sampled history use its own clock. Use `##0` or `##1` to chain clocked segments in either implication operand or in a standalone assertion, assumption or cover. Every antecedent endpoint launches its own obligation. In `@(posedge a) req ##1 @(posedge b) grant |=> done`, an implicit consequent clock comes from `b`. Parenthesizing the whole antecedent sequence confines the inner clock, so in `@(posedge a) (req ##1 @(posedge b) grant) |=> done` the consequent uses `a`. A missing destination edge leaves the attempt pending in bounded checking. A witness that can fail in multiple segments reports the global step and retains the physical clock samples in the schedule. Parameterless named sequences and parenthesized linear subchains may change clocks internally. The continuation outside the subchain resumes on the calling scope's clock. [IEEE 1800, §16.13](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=449)

**Biến cục bộ của assertion / Assertion-local variables.** Profile Event Mask development hỗ trợ biến packed trong property và sequence đặt tên trên một clock. Dùng `(req, saved = data)` để lấy mẫu khi chuỗi khớp. Mỗi lần `req` giữ giá trị riêng, kể cả khi nhiều phản hồi đang chờ. Hai vế của implication có thể dùng khoảng hữu hạn và nhánh `or`. Với `first_match`, nếu nhiều nhánh cùng khớp sớm nhất, mỗi nhánh giữ giá trị riêng và có nghĩa vụ kiểm tra riêng khi nằm ở vế trái. Có thể gọi chuỗi đặt tên không có tham số bên trong một chuỗi ghép. Mỗi lời gọi khởi tạo biến cục bộ tại mẫu bắt đầu của lời gọi. Biến cùng tên ở nơi gọi giữ giá trị của nó. Assertion và cover có thể truyền giá trị capture từ vế trái lấy mẫu trên một clock sang vế phải có nhiều miền clock. Các đường khớp hữu hạn ở vế trái giữ giá trị riêng. Vế phải dùng `##0` hoặc `##1` khi đổi clock. Match item có thể cập nhật biến capture rồi đọc lại ở cùng mẫu hoặc ở cạnh sau. Giá trị mới cũng có thể chuyển qua clock tiếp theo trong `assert`, `cover` và `assume` khi mỗi chặng đích trung gian có một đường khớp cố định. Với `assume`, monitor kiểm tra mọi giá trị đang chờ. Profile này giới hạn mỗi chặng đích của `assume` ở 6 bit capture phân biệt cần theo dõi tại chặng đó. Có thể lấy bit hoặc lát cắt tĩnh từ biến rộng hơn. Các bit xuất hiện trong nhiều lát cắt chỉ được tính một lần.

The Event Mask development profile supports packed locals in named single-clock properties and sequences. Declaration initializers sample at attempt start. A whole-variable match item samples when its operand matches. This example checks each request against its own payload over a two-sample response window.

```systemverilog
property response_matches_request;
    logic [DATA_WIDTH-1:0] saved;
    @(posedge clk) disable iff (reset)
        (req, saved = data) |-> ##[1:2] (ack && result == saved);
endproperty
check_response: assert property (response_matches_request);
```

The supported subset includes finite paths on both sides of an implication, `or`, nested `first_match`, and whole-variable assignments. An assertion or assumption checks the consequent of every matching antecedent path. A cover needs one matching path. When multiple paths finish at the first endpoint, each keeps its own local values. Parameterless named sequences with locals can be called inside compound sequences on the same edge. Each call initializes its own locals at its start sample and keeps them private to the declaration. Local variable formal arguments remain open. An assertion or cover can pass captures from finite antecedent paths on one source edge to a consequent with explicitly named destination edges. Use `##0` or `##1` to change clocks within that consequent. Every retained antecedent match carries its own values, including ties from `first_match`. Cross-clock assumptions track all pending values of up to six distinct captured bits. Static bit and part selects can read these bits from a wider local. Overlapping selections count each bit once. When a reference uses the whole local, its entire width counts toward the limit. A match item can update a captured variable and pass the new value to later terms. Assertions, covers, and assumptions can carry an update through successive destination clocks when each intermediate stage has one fixed path. The six-bit assumption limit applies to the captured bits live at each stage for this case. An overlapped handoff can sample the update on a coincident edge. Clock changes within the antecedent and updates in branching intermediate stages remain open. [IEEE 1800-2017, §16.10](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=419)

**Ràng buộc formal / Formal restrictions.** Trong bản source build, khai báo `env: restrict property (@(posedge clk) legal_input);` để giới hạn các vết chạy của formal. Restrict áp dụng cùng ngữ nghĩa proof như `assume property` và hiển thị dưới loại `assume` trong danh sách property. Kết thúc bằng dấu chấm phẩy ngay sau dấu ngoặc đóng. Phạm vi construct được hỗ trợ theo profile đang dùng.

In the source build, declare `env: restrict property (@(posedge clk) legal_input);` to constrain formal traces. Restrictions use the same proof semantics as `assume property` and appear as `assume` in the property inventory. End the statement with a semicolon immediately after the closing parenthesis. The active profile determines which property expressions are accepted.

**Phủ định chuỗi / Sequence negation.** Event Mask hỗ trợ `not strong(sequence)` cho chuỗi hữu hạn trên một clock, ở cấp property hoặc ở vế sau của `|->` và `|=>`. Mỗi điểm khớp của vế trước khởi động một lần thử ở cùng mẫu với `|->` hoặc mẫu kế tiếp với `|=>`. Ví dụ `assert property (@(posedge clk) not strong(req ##[1:3] err));` báo vi phạm ngay khi chuỗi khớp. Với `cover property`, công cụ tìm vết chạy mà một lần thử đã hết khả năng khớp. Lần thử còn khả năng khớp tại biên tìm kiếm vẫn được theo dõi. `disable iff` hủy lần thử đang chờ.

Event Mask supports `not strong(sequence)` as a property or as the consequent of `|->` or `|=>` on a single clock. Every antecedent match launches an attempt on the same sample for `|->` or on the next sample for `|=>`. Implication cover requires an antecedent match. An assertion fails when an attempt reaches its first match. A cover finds an attempt with a conclusive miss. A still-viable attempt remains pending at the search boundary. `disable iff` cancels an active attempt. General property negation remains open. [IEEE 1800-2017, §16.12.3](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=426)

**Độ mạnh của chuỗi / Sequence strength.** Event Mask development hỗ trợ `strong(sequence)`, `weak(sequence)`, `not strong(sequence)` và `not weak(sequence)` với chuỗi hữu hạn trên một clock. Dùng ở cấp property, trong nhánh `if/else` hoặc ở vế sau của implication. Với chuỗi hữu hạn, một lần thử đã kết thúc cho cùng kết quả với `strong` và `weak`. Lần thử còn khả năng khớp ở cuối lượt BMC được giữ ở trạng thái đang chờ. `disable iff` có thể hủy lần thử giữa hai cạnh lấy mẫu. Toán hạng dùng lặp theo số lần xuất hiện `[->]`, `[=]`, cận vô hạn hoặc chuyển clock nằm ngoài phạm vi này.

The Event Mask development profile supports explicit `strong(sequence)`, `weak(sequence)`, `not strong(sequence)` and `not weak(sequence)` for finite, single-clock sequences. Use them as standalone properties, in `if/else` branches or as implication consequents. A completed finite attempt has the same outcome for strong and weak forms. An attempt that can still match at the BMC boundary remains pending. `disable iff` can cancel an attempt between clock edges. Occurrence-count repetitions, unbounded operands and clock handoffs are outside this scope. [IEEE 1800-2017 §16.12.2](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=425)

**Dừng đánh giá tại cạnh lấy mẫu / Synchronous abort.** Trong Event Mask development, dùng `req |-> sync_accept_on(flush) strong(1'b1 ##[1:3] ack)` để chấp nhận sớm các lần thử đang chờ khi `flush` đúng tại cạnh lấy mẫu. `sync_reject_on` làm lần thử thất bại. Điều kiện dừng được kiểm tra cả ở mẫu bắt đầu và mẫu kết thúc. Khi lồng toán tử, điều kiện ngoài cùng đang đúng có ưu tiên, và `disable iff` vẫn có thể vô hiệu hóa toàn bộ assertion. Lần dừng không tạo một cover hit. Có thể dùng toán tử ở đầu property, trong nhánh `if/else` hoặc ở vế sau của implication, với toán hạng là chuỗi hữu hạn một clock.

The Event Mask development profile supports `sync_accept_on` and `sync_reject_on` around a finite, single-clock sequence. The condition is sampled while the attempt is active, including on its start or completion sample. If several nested conditions hold at a sample, the outermost one takes precedence. The property-level `disable iff` can still disable the attempt. A vacuous acceptance does not count as a cover hit. Sampled-value functions in the abort condition and general property expressions as abort operands remain outside this profile. [IEEE 1800-2017 §16.12.14](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=438)

**Dừng đánh giá giữa hai cạnh / Asynchronous abort.** `accept_on` và `reject_on` kiểm tra điều kiện ở mỗi bước toàn cục trong khi lần thử đang hoạt động. Xung xảy ra giữa hai cạnh có thể kết thúc lần thử. Có thể lồng với dạng `sync_*`. Giữa hai cạnh, công cụ chỉ xét các điều kiện bất đồng bộ. Tại cạnh lấy mẫu, dạng đồng bộ và bất đồng bộ cùng tham gia theo thứ tự từ ngoài vào trong. Phản ví dụ của `reject_on` xuất hiện ở bước toàn cục, cùng lịch cạnh thực tế trong witness.

`accept_on` and `reject_on` also evaluate at global steps between property-clock edges while an attempt is active. Mixed nesting is supported. Only asynchronous conditions take effect between edges; sampled edges consider both kinds in lexical order. The witness for an asynchronous rejection uses the global step and keeps the clock-edge schedule. These operators wrap finite single-clock sequences and use the same remaining operand restrictions as the synchronous operators. [IEEE 1800-2017 §16.12.14](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=438)

**Chọn nhánh property / Conditional property.** Event Mask hỗ trợ `if (sel) property_expr else property_expr` trên một clock, ở cấp property hoặc ở vế sau của implication. Công cụ lấy mẫu `sel` khi lần thử bắt đầu và đánh giá nhánh đã chọn qua các mẫu tiếp theo. Khi bỏ `else` và điều kiện sai, assertion đạt theo trường hợp rỗng và cover không ghi nhận hit. Điều kiện chọn nhánh có thể dùng `$past` sâu, có gate hoặc clock lấy mẫu tường minh. Khi lịch sử chưa đủ, Event Mask chưa chọn nhánh và ghi nhận khoảng chưa kiểm theo chính sách khởi động của profile.

Event Mask supports single-clock `if (sel) property_expr else property_expr` as a property or an implication consequent. Each attempt selects a branch at its start sample. The selected branch can contain a sequence, implication, nested conditional, or supported `not strong(sequence)`. With no `else`, a false condition gives a vacuous assertion pass and creates no nonvacuous cover hit. Selectors may use deep, gated or explicitly clocked `$past`. A selector with unavailable history leaves an unchecked interval under the Event Mask startup policy. [IEEE 1800-2017, §16.12.6](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=426)

**Kéo theo logic / Logical implication.** Event Mask hỗ trợ `(a ##2 b) implies (c ##1 d)` với hai chuỗi hữu hạn trên cùng clock. Hai vế bắt đầu ở cùng mẫu. Assertion vi phạm khi vế trái khớp và vế phải đã hết khả năng khớp. Cover yêu cầu cả hai vế khớp trong cùng lần thử. Có thể dùng dạng này trong nhánh `if/else` hoặc vế sau của `|->` và `|=>`. Mỗi điểm khớp của vế trước tạo lần thử riêng. `req |=> a implies b` được hiểu là `req |=> (a implies b)`.

Event Mask supports `implies` between two finite sequences on one sampling clock. Both operands start at the same sample. An assertion fails after a left match and a definitive right miss. A cover requires a match of both operands from the same start. The same form is accepted in an `if/else` branch or as the consequent of `|->` or `|=>`, with a separate attempt for each antecedent endpoint. `req |=> a implies b` parses as `req |=> (a implies b)`. [IEEE 1800-2017, §16.12.8](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=430)

**Lặp theo số lần xuất hiện / Occurrence repetition.** Event Mask cho phép `event_expr[->m:n]` và `event_expr[=m:n]` trên biểu thức một bit, với `1 <= m <= n <= 128`. Dạng `->` kết thúc ở mẫu biểu thức đúng. Dạng `=` cũng có thể kết thúc ở các mẫu sai tiếp theo khi số lần xuất hiện vẫn trong khoảng. Giới hạn số lần xuất hiện không giới hạn số mẫu nằm giữa chúng. Bản development hỗ trợ cover, ghép chuỗi bằng `##` và `or`, và cả hai vế của implication. Với `req |-> (ack[->2] ##1 done)`, mỗi lần `req` kích hoạt có nghĩa vụ riêng. Nếu tới biên BMC mà lần kích hoạt vẫn có thể khớp, kết quả ghi nhận nghĩa vụ còn mở.

Event Mask accepts `event_expr[->m:n]` and `event_expr[=m:n]` on one-bit expressions with `1 <= m <= n <= 128`. A goto match ends at an occurrence. A nonconsecutive match may also end at subsequent nonmatching samples while the count remains in range. The repetition operator adds no limit on gaps. The BMC frame limit still applies. The development profile supports covers, sequence composition with `##` and `or`, and both sides of implication. In `req |-> (ack[->2] ##1 done)`, each trigger has its own obligation. A viable attempt at the BMC boundary remains pending. A safety proof excludes finite violations. Eventual completion requires a separate liveness property. Each monitor for correlated attempts accepts up to 256 distinct live state sets and 2,048 predicate decision nodes.

**Ghép chuỗi đếm / Counted sequence composition.** Với `and`, hai toán hạng bắt đầu cùng mẫu và chuỗi kết thúc ở điểm khớp muộn hơn. `intersect` yêu cầu cùng mẫu bắt đầu và kết thúc. `within` cho phép chuỗi trong bắt đầu muộn hơn và kết thúc trong khoảng của chuỗi ngoài. `throughout` yêu cầu điều kiện đúng trên mọi mẫu, kể cả khoảng giữa các lần xuất hiện.

On counted operands, `and` pairs matches from a common start and uses the later endpoint. `intersect` requires the same start and endpoint. `within` searches for an inner match inside the outer match interval and uses the outer endpoint. `throughout` checks its guard at every sample in the operand interval, including gaps between occurrences.

**`until` và `until_with` trong Event Mask.** Dùng `req |-> hold until ack` để yêu cầu `hold` đúng ở các mẫu trước `ack`. Dùng `until_with` nếu `hold` phải đúng cả ở mẫu có `ack`. Đây là hai dạng weak. Nếu `ack` không xuất hiện, lần thử có thể tiếp tục miễn là `hold` còn đúng. Cover cần quan sát mẫu kết thúc. Hai toán hạng là biểu thức Boolean lấy mẫu trên cùng clock. Có thể dùng tại cấp property, trong nhánh `if/else` hoặc ở vế sau của implication.

The Event Mask development profile supports weak `until` and `until_with` over same-clock Boolean operands. Only `until_with` requires the hold expression on the sample where the terminal expression first holds. A live attempt can continue indefinitely if the hold expression remains true. A cover hit requires a terminal sample. Use strong forms in the liveness profile. Temporal or sampled-history operands remain outside the Event Mask scope. [IEEE 1800-2017 §16.12.12](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=435)

**Điểm khớp đầu tiên / First match.** Dùng `req |-> (first_match(ack[=1] or retry[->2]) ##1 done)` để kiểm tra `done` ngay sau điểm khớp sớm nhất của mỗi lần kích hoạt. Event Mask hỗ trợ chuỗi đặt tên không có tham số khai báo ở cấp module và dùng trong thuộc tính cùng module.

Use `req |-> (first_match(ack[=1] or retry[->2]) ##1 done)` to evaluate `done` one sample after the earliest endpoint of each attempt. The earliest endpoint is selected independently for overlapping triggers. Event Mask supports parameterless sequences declared at module scope and referenced by properties in that module. Finite `first_match` operands can assign locals and retain distinct values on tied earliest matches. Capture inside occurrence repetition and repetition of a compound counted sequence remain outside this profile.

### Named sequences and endpoints / Sequence đặt tên và điểm kết thúc

Trong profile Event Mask Development, dùng `s.triggered` hoặc `s().triggered` để kiểm tra sequence `s` có kết thúc ngay tại cạnh lấy mẫu hay không. Clock kết thúc của sequence phải trùng với clock của biểu thức gọi. `s.matched` chuyển kết quả đến cạnh lấy mẫu đầu tiên của clock đích xảy ra sau lần khớp. Nếu hai cạnh trùng nhau, lần khớp mới được chuyển đến cạnh đích sau đó. Sequence khai báo ở module có thể nhận tham số số nguyên packed. Truyền đối số theo vị trí, theo tên hoặc dùng giá trị mặc định. Đối số được chuyển kiểu và lấy mẫu tại những cạnh nguồn mà thân sequence sử dụng. Có thể gọi sequence trực tiếp trong biểu thức SVA. Nếu toàn bộ biểu thức là một lời gọi sequence, công cụ có thể dùng clock khai báo trong sequence. Sequence không khai báo clock kế thừa clock từ ngữ cảnh gọi. Trong `generate`, đối số tường minh được phân giải trong từng instance. Tín hiệu, clock, cận delay và giá trị mặc định viết trong khai báo sequence giữ scope của module khai báo. [IEEE 1800-2017 §16.13.5](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=452)

In the Event Mask development profile, use `s.triggered` or `s().triggered` to test whether the named sequence has an endpoint at the current sample. Its endpoint clock must match the consuming clock. Use `s.matched` to observe a source endpoint at the first strictly later destination sample. Multiple source endpoints before that destination sample yield one Boolean result. The current subset covers finite, module-local source sequences with one sampling clock and optional packed integral formals. Supply actuals positionally, by name, or through defaults. Each actual is converted to the declared width and signedness and evaluated when the sequence uses it on the source clock. A direct call can also serve as a sequence operand. A complete named sequence call can use the declared leading edge, and an unclocked sequence inherits the sampling edge of its calling context. Finite single-clock calls can be used in `first_match`, Boolean sequence composition, and bounded repetition. Cross-clock concatenation uses `##0` or `##1` between sequence calls. Direct calls and endpoint methods can be used from elaborated `generate` instances. Explicit actuals bind in the caller. Module clocks, bounds, signals and defaults in the sequence declaration retain their declaring scope. Local captures on parameterized calls and use of a method inside the `disable iff` expression remain open. [IEEE 1800-2017 §16.13.5](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=452)

Hàm `$sampled` đọc giá trị `s.triggered` tại cạnh hiện tại. Dùng `$past(s.triggered)` hoặc các hàm so sánh thay đổi `$rose`, `$fell`, `$stable`, `$changed` để kiểm tra các mẫu liên tiếp. Trước mẫu đầu tiên, giá trị lịch sử của `s.triggered` trực tiếp là 0. Với `$past`, clock lấy mẫu có thể được chỉ định tường minh và phải trùng cạnh của sequence nguồn. IEEE 1800 cấm dùng `.matched` trong hàm lấy mẫu. [IEEE 1800-2017 §§16.5.1, 16.9.3 và 16.13.6](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=453)

`$sampled` reads `s.triggered` at the current clock tick. Use `$past(s.triggered)` or the value-change functions `$rose`, `$fell`, `$stable`, and `$changed` to inspect its sampled history. The default historical value of a direct `s.triggered` operand is zero before the first sample. An explicit event in `$past` must match the source sequence sampling edge. IEEE 1800 prohibits `.matched` in sampled-value functions. [IEEE 1800-2017 §§16.5.1, 16.9.3, and 16.13.6](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=453)

Sequence nguồn một clock có thể dùng `$past` và các hàm lấy mẫu ngay trong thân sequence, chẳng hạn `@(posedge src_clk) ($past(req) && ready) ##1 $rose(ack)`. Lịch sử được lấy trên clock nguồn, kể cả khi `.matched` chuyển kết quả sang miền đích. Sequence không có clock riêng kế thừa clock của ngữ cảnh sử dụng. Với dữ liệu thông thường, một nhánh cần mẫu quá khứ chỉ có thể khớp khi mẫu đó đã có. Tùy chọn gate của `$past` chỉ đếm các cạnh thỏa gate.

A single-clock source sequence can use `$past` and value-change functions inside its body, such as `@(posedge src_clk) ($past(req) && ready) ##1 $rose(ack)`. History belongs to the source clock when `.matched` transfers an endpoint to another domain. Unclocked sequences inherit the calling clock. For ordinary signal data, a path requiring past samples becomes eligible after those samples exist. Gated `$past` counts only samples on qualifying edges.

Trong thân sequence, `$past(data, 2, gate, @(negedge hist_clk))` đọc mẫu thứ hai trước đó tại cạnh xuống của `hist_clk` mà `gate` đúng. Cạnh trùng thời điểm đánh giá hiện tại chưa được tính vào lịch sử. Sequence tiếp tục tiến triển trên clock đã khai báo hoặc kế thừa.

Inside a sequence body, `$past(data, 2, gate, @(negedge hist_clk))` reads the second prior falling-edge sample at which `gate` was true. A coincident edge is excluded from the history at the current evaluation. The sequence still advances on its declared or inherited clock.

```systemverilog
sequence transfer(logic req, logic rsp = response);
    @(posedge src_clk) req ##[1:2] rsp;
endsequence

c_sequence: cover property (transfer(request));
c_source: cover property (@(posedge src_clk) transfer(request).triggered);
c_destination: cover property (@(posedge dst_clk) transfer(.req(request)).matched && ready);

for (genvar i = 0; i < 2; i++) begin : lane
    c_transfer: cover property (transfer(request_by_lane[i]));
end
```

### Sequence-typed arguments / Đối số kiểu sequence

Event Mask Development hỗ trợ khai báo tham số kiểu `sequence` trong sequence và property. Có thể truyền một chuỗi hữu hạn viết trực tiếp hoặc tên sequence. Đối số tường minh dùng scope của nơi gọi và giá trị mặc định dùng scope của nơi khai báo. Có thể ghép thêm bước, dùng `.triggered` tại clock nguồn hoặc dùng `.matched` để nhận kết quả ở clock đích. [IEEE 1800-2017 §16.8.1](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=387)

A sequence-typed formal accepts a finite inline sequence or a named sequence instance. Use it as a sequence operand or as the operand of `.triggered` and `.matched`. Endpoint methods in this subset require a single-clock source. Explicit actuals resolve in the caller and defaults resolve in the declaration. [IEEE 1800-2017 §16.8.1](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=387)

```systemverilog
sequence with_tail(sequence prefix, logic ready);
    prefix ##1 ready;
endsequence

property arrived(sequence source_seq);
    @(posedge dst_clk) source_seq.matched |-> accept;
endproperty

c_tail: cover property (@(posedge src_clk)
    with_tail(request ##[1:2] response, ready));

a_arrived: assert property (arrived(@(posedge src_clk) request ##1 response));
```

### Event-typed arguments / Đối số kiểu event

Trong Event Mask Development, tham số kiểu `event` nhận một cạnh `posedge` hoặc `negedge` của clock một bit. Dùng `@(sample_on)` khi tham số là `sample_on`. Có thể truyền tham số này sang một sequence khác, hoặc kết hợp clock nguồn và clock đích trong một phép chuyển miền. Đối số tường minh dùng scope của nơi gọi và giá trị mặc định dùng scope của nơi khai báo. [IEEE 1800-2017 §16.8.1](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=387)

An event-typed argument carries one positive or negative edge of a named one-bit clock. It can supply a leading event, a later handoff event, or a forwarded argument. In a generated instance, explicit actuals can select a lane-local clock and defaults retain their declaration bindings. Event lists, qualified edges, and named procedural events remain outside this subset. [IEEE 1800-2017 §16.8.1](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=387)

```systemverilog
property handoff(event source_edge, destination_edge, logic req, ack);
    @(source_edge) req |=> @(destination_edge) ack;
endproperty

a_handoff: assert property (handoff(negedge src_clk, posedge dst_clk, request, acknowledge));
```

### Inferred clock defaults / Clock mặc định suy ra từ nơi gọi

Event Mask Development hỗ trợ `$inferred_clock` làm toàn bộ giá trị mặc định của tham số kiểu `event` hoặc `untyped`. Khi bỏ đối số, tool dùng cạnh lấy mẫu tại nơi gọi. Cạnh ghi trực tiếp trong assertion ưu tiên hơn clock mặc định của scope. Trong `generate`, clock mặc định giữ liên kết với tín hiệu tại scope khai báo. Có thể ghi cạnh trực tiếp làm đối số để thay giá trị suy ra. Hai clock xung đột tại cùng điểm bắt đầu sẽ báo lỗi.

Event Mask Development accepts `$inferred_clock` as the entire default for an `event` or `untyped` formal. An omitted actual uses the sampling edge at the call site. An explicit leading assertion edge takes precedence over the scope default, and a generated scope default keeps its declaration binding. An explicit actual overrides the inferred default. Conflicting edges at the same starting point are diagnosed. [IEEE 1800-2017 §16.14.7](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=470)

```systemverilog
property next_ack(logic req, ack, event sample_on = $inferred_clock);
    @(sample_on) req |=> ack;
endproperty

a_next_ack: assert property (@(posedge bus_clk) next_ack(request, acknowledge));
```

Phạm vi đã kiểm chứng gồm lời gọi trực tiếp và qua sequence hoặc property trung gian, với cạnh clock một bit và chuỗi hữu hạn. Tool báo lỗi nếu không có cạnh lấy mẫu tại nơi gọi. Suy clock từ khối thủ tục và các biểu thức sự kiện nhiều cạnh chưa được hỗ trợ.

The qualified scope covers direct calls and calls through sequence or property wrappers, using named one-bit edges and finite sequences. A call with no sampling edge is rejected. Procedural clock inference and compound event expressions remain open.

### Property-typed arguments / Đối số kiểu property

Event Mask Development hỗ trợ tham số kiểu `property` cho property hữu hạn dùng chung một clock. Có thể truyền biểu thức trực tiếp hoặc lời gọi đến property đặt tên có tham số, rồi dùng làm toàn bộ thân property, vế kết luận của implication hoặc một nhánh `if/else`. Các lời gọi lồng nhau giữ scope của từng đối số và phải tương thích về clock. Nếu điều kiện của implication bên trong không khớp, assertion có thể đúng theo ngữ nghĩa vacuity và cover sẽ không ghi hit cho lần đánh giá đó. [IEEE 1800-2017 §16.12.18](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=444)

A property-typed actual can be an inline finite property, a finite sequence, a Boolean expression, or a named property instance with typed arguments. Named calls and defaults can be forwarded through multiple declarations. The subset covers a complete property operand, an implication consequent, and `if/else` branches on one sampling clock. Explicit actuals resolve in the caller and defaults resolve in their declaring scope. Recursive named property dependencies, local variables in named actuals, nested `disable iff`, and cross-clock property arguments remain open. [IEEE 1800-2017 §16.12.18](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=444)

```systemverilog
property next_response(logic request, acknowledge);
    @(posedge clk) request |=> acknowledge;
endproperty

property when_enabled(logic enabled, property rule);
    @(posedge clk) enabled |-> rule;
endproperty

a_response: assert property (when_enabled(active, next_response(request, acknowledge)));
```

### Untyped arguments / Đối số không khai báo kiểu

Trong Event Mask Development, tham số có thể dùng từ khóa `untyped` hoặc bỏ kiểu ở đầu danh sách tham số. Công cụ thay biểu thức tại vị trí sử dụng để bảo toàn thứ tự ưu tiên và scope. Có thể dùng hằng số elaboration cho cận delay và số lần lặp, truyền sequence hoặc property hữu hạn, hoặc truyền cạnh của một clock được đặt tên.

Untyped formals preserve the caller's expression and its grouping. Finite delay and repetition bounds require elaboration-time constants. Finite sequences, supported property expressions, and single named clock edges can be passed in their corresponding contexts. Passing the unbounded marker `$` remains open. [IEEE 1800-2017 §16.8](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=386)

```systemverilog
sequence wait_for_ack(req, ack, untyped max_cycles = 3);
    req ##[1:max_cycles] ack;
endsequence

c_response: cover property (@(posedge clk) wait_for_ack(request, acknowledge, LATENCY + 1));
```

### Packed property arguments / Đối số packed của property

Event Mask hỗ trợ lời gọi trực tiếp đến property khai báo ở module với đối số kiểu số nguyên packed, truyền theo vị trí hoặc theo tên. Công cụ chuyển mỗi đối số về độ rộng và dấu của tham số hình thức tại mẫu mà property dùng đối số đó. Có thể dùng tham số trong điều kiện, chọn bit, `disable iff` và biểu thức `$past` trong thân property. Có thể bỏ qua đối số nếu tham số đã khai báo giá trị mặc định. Biểu thức mặc định được phân giải trong module khai báo property. Trong khối `generate`, đối số tường minh dùng scope của từng instance được elaborate. Thân property và biểu thức mặc định giữ scope khai báo. Khi chuyển giữa các clock trong chuỗi hữu hạn, tên clock và cận thời gian cũng được phân giải tại nơi khai báo property. Tham số dùng làm clock hoặc có kiểu sequence/property vẫn nằm ngoài phạm vi này.

Event Mask accepts direct calls to module-scoped properties with positional or named packed integral arguments. Each actual is converted to the corresponding formal width and signedness and evaluated at the sample where it is used. The scope includes bit selections, Boolean conditions, local `disable iff` guards, and sampled history in the property body. A default packed expression is resolved in the declaring module. Use an omitted argument, an empty positional slot, or `.formal()` to select the declared default. Positional arguments may precede named associations. A call in a generate block resolves explicit actuals in the elaborated caller scope and retains declaration scope for the property body, declared clock, and defaults. Finite clock handoffs use the property declaration’s clock names and compile-time bounds, including when a generated lane declares a name that shadows a module clock or parameter. Formal clocks, defaults that depend on another formal, untyped and temporal formals, sampled-value actuals, and parameterized properties with local variables remain outside this subset. [IEEE 1800-2017 §16.12.18](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=444)

```systemverilog
property data_matches(logic [7:0] actual, expected, logic enable);
    @(posedge clk) disable iff (!enable) actual == expected;
endproperty
a_data_matches: assert property (data_matches(.enable(reset_done), .actual(bus_data), .expected(reference_data)));
```

**Lịch sử lấy mẫu có điều kiện / Gated sampled history.** Trong Event Mask, `$past(value, N, gate)` lấy giá trị từ mẫu thứ `N` trước đó trong số các cạnh lấy mẫu có `gate` đúng. Event Mask hỗ trợ `1 <= N <= 128`. Với kiểm tra một mẫu, assertion và assumption chưa áp nghĩa vụ khi thiếu lịch sử, và cover chưa thể khớp. `disable iff` hủy đánh giá thuộc tính trong lúc có hiệu lực. Lịch sử vẫn lấy mẫu khi gate đúng.

In Event Mask, `$past(value, N, gate)` retrieves the `N`th preceding sample among assertion clock edges with a true gate. Event Mask supports `1 <= N <= 128`. A single-sample assertion or assumption imposes no obligation before history is ready, and a cover cannot match. `disable iff` cancels property evaluation while gated sampling continues. An expression may use sampled history in its value or gate.

**Lịch sử lồng nhau / Nested history.** Với `$past($past(data, 1, inner_valid), 2, outer_valid)`, mỗi cạnh outer đủ điều kiện tiêu thụ đúng một vị trí, kể cả khi dữ liệu inner chưa sẵn sàng ở cạnh đó. Nếu outer gate đọc lịch sử chưa có, monitor chỉ dùng lại lịch sử outer sau khi đủ số cạnh có gate đúng đã xác định. Mỗi lời gọi dùng clock tường minh của nó hoặc clock thuộc tính nếu bỏ qua clock.

In `$past($past(data, 1, inner_valid), 2, outer_valid)`, each eligible outer edge consumes one slot. A slot records whether the inner sample was ready at capture. An unavailable value in the outer gate makes previous positions uncertain until enough known eligible edges refill the history. Each call uses its explicit event or the property-inferred clock. Coincident events use the histories available before any pipeline update.

**Lịch sử trong chuỗi theo thời gian / History in temporal sequences.** Với `req |-> ##2 ($past(data, 2, valid) == expected)`, monitor kiểm tra đủ lịch sử tại mẫu cách `req` hai cạnh. Theo quy tắc khởi tạo có điều kiện của Event Mask, nếu một toán hạng đang được đánh giá thiếu lịch sử, lần thử đó bị hủy và BMC ghi phần chưa kiểm tra. Reset của thuộc tính có thể xóa trạng thái này, còn pipeline lấy mẫu vẫn chạy. Chứng minh an toàn áp dụng cho các lần thử đủ lịch sử.

In `req |-> ##2 ($past(data, 2, valid) == expected)`, the monitor tests readiness at the delayed sample. Under the Event Mask guarded startup policy, an active attempt that reads unavailable history is canceled and records an unchecked interval for bounded model checking. The check reports `BOUNDED_INCOMPLETE` if an unchecked interval remains reachable at the boundary and no violation was found. A cover relying on an unresolved assumption can carry `WITNESS_PENDING_ASSUMPTION`. An assertion disable condition clears its attempt state and unchecked interval while sampling continues. An unbounded safety proof applies to the guarded property. IEEE SystemVerilog specifies a default sampled value when the requested history is unavailable. [IEEE 1800, §16.9.3](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=398)

**Clock lấy mẫu riêng / Explicit sampling clock.** Dùng `$past(data, 2, valid, @(posedge sample_clk))` để lấy lịch sử theo `sample_clk` và đánh giá theo clock của thuộc tính. Có thể dùng `negedge` trên tín hiệu một bit, bỏ trống gate để nhận mọi cạnh hoặc bỏ trống độ trễ để dùng một mẫu. Khi hai clock có cạnh cùng bước, thuộc tính chỉ thấy các mẫu trước bước đó.

Use `$past(data, 2, valid, @(posedge sample_clk))` to sample on `sample_clk` and evaluate on the property clock. A named one-bit sampling signal supports either edge. An empty gate admits every sampling edge, and an empty delay defaults to one. Coincident edges read the history available before either edge updates it. The same readiness rule applies.

**Điều kiện vô hiệu hóa lấy mẫu / Sampled disable condition.** Trong Event Mask, `disable iff ($sampled(reset_q) || abort_i)` đọc `reset_q` từ trạng thái trước cập nhật của bước hiện tại và đọc `abort_i` theo giá trị quan sát. Điều kiện vẫn có thể hủy chuỗi đang chờ giữa các cạnh clock. Cú pháp này cũng dùng được trong `default disable iff`.

In Event Mask, `disable iff ($sampled(reset_q) || abort_i)` uses pre-update state for `reset_q` and the observed input for `abort_i`. It can still abort an active attempt between assertion clock edges. `default disable iff` accepts the same expression. In a sequence predicate, `$sampled(expr)` returns the same sampled value as `expr`.

#### Biểu thức let / Let expressions

The Event Mask synthesis development profile accepts `let` declared in a module, generate block, package, automatic function or task, or a procedural block. Code in a consuming module can use package templates through `pkg::name`, an explicit import or an unambiguous wildcard import. List the package source before its consumer in the manifest. Free names in package templates bind within the declaring package. Use it in concurrent assertions, continuous assignments, and supported procedural expressions, including calls inside package functions. A procedural template reads its captured formals and locals at the call site, after any intervening blocking assignments. A generate-local definition is visible in its block and descendants. It captures the declaring instance's signals, local constants, and genvars. Declare the template before calling it. Positional and named arguments, defaults, untyped formals, and packed integral formals are supported. The template's free names bind in its declaring scope. Actual arguments bind where the call appears. A sampled expression such as `$past(data)` uses the assertion's sampling clock. Procedural and continuous assignment calls can use the assignment patterns already supported by this profile, including named, positional, default, nested, and indexed packed-struct-array forms. A template can produce a pattern for a typed destination. Static checker bodies also accept let declarations. Captures of generate-local subprograms remain outside this profile. [IEEE 1800-2017 §11.12](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=294)

Profile phát triển Event Mask synthesis nhận khai báo `let` ở cấp module, trong generate, package, function hoặc task kiểu automatic, và khối thủ tục. Module sử dụng mẫu từ package bằng `pkg::name`, import theo tên hoặc wildcard import không mơ hồ. Đặt tệp nguồn package trước tệp sử dụng trong manifest. Tên tự do trong mẫu thuộc package được tra cứu tại package khai báo. Có thể gọi trong assertion đồng thời, phép gán liên tục và biểu thức thủ tục được hỗ trợ, kể cả từ function của package. Mẫu trong khối thủ tục đọc tham số và biến cục bộ tại thời điểm gọi, sau các phép gán blocking đã thực hiện. Khai báo trong generate chỉ có hiệu lực trong khối và các khối con. Mỗi instance dùng đúng tín hiệu, hằng cục bộ và genvar của nơi khai báo. Khai báo mẫu trước khi gọi. Có thể truyền đối số theo vị trí hoặc theo tên, dùng giá trị mặc định, tham số không định kiểu hoặc tham số packed integral. Tên tự do trong mẫu được tra cứu tại phạm vi khai báo. Đối số được tra cứu tại nơi gọi. Biểu thức lấy mẫu như `$past(data)` dùng clock của assertion. Phép gán thủ tục và phép gán liên tục có thể dùng `let` trong các assignment pattern được profile hỗ trợ, gồm trường theo tên, theo vị trí, trường mặc định, pattern lồng nhau và mảng packed struct có khóa chỉ số. Mẫu `let` cũng có thể trả về một pattern cho đích có kiểu. Thân checker tĩnh cũng nhận khai báo let. Phạm vi hiện tại chưa gồm tham chiếu chương trình con cục bộ trong generate từ thân mẫu.

```systemverilog
let payload_ok(logic [3:0] payload, expected = 4'h0) = payload == expected;
a_payload: assert property (@(posedge clk) valid |-> payload_ok(data, .expected(4'hA)));
```

#### Checker tĩnh / Static checkers

Profile phát triển Event Mask synthesis nhận `checker/endchecker` ở cấp đơn vị biên dịch. Khởi tạo checker trong module hoặc gắn bằng `bind`. Đầu vào `logic` packed phải đúng độ rộng. Đầu vào `event` nhận một cạnh trên tín hiệu một bit, ví dụ `.sample(posedge clk)` hoặc `.sample(negedge clk)`. Dùng `@sample` hoặc `@(sample)` làm sự kiện lấy mẫu ở đầu assertion, property hoặc trong `default clocking`. Nếu cổng có mặc định `$inferred_clock` và đối số được bỏ trống, checker dùng `default clocking` tại nơi khởi tạo tĩnh, kể cả trong generate hoặc tại đích `bind`. Nếu phạm vi đó thiếu clock mặc định, bước dựng mô hình báo lỗi. Tương tự, `$inferred_disable` lấy biểu thức `default disable iff` tại nơi khởi tạo. Nếu thiếu điều kiện mặc định, giá trị là `1'b0`. Khi dùng biểu thức đó trong `disable iff`, điều kiện có thể hủy một lần kiểm tra đang chờ giữa hai cạnh. Thân checker hỗ trợ `default disable iff`, `let`, `localparam`, khai báo sequence/property và kiểm tra property đồng thời. Tham số không định kiểu, danh sách sự kiện và checker thủ tục vẫn nằm ngoài phạm vi.

The Event Mask synthesis development profile supports compilation-unit `checker/endchecker` declarations. Instantiate a checker inside a module or attach it with `bind`. Packed `logic` inputs require matching widths. An `event` input accepts one edge on a scalar clock, such as `.sample(posedge clk)` or `.sample(negedge clk)`. Use `@sample` or `@(sample)` as a leading assertion or property event or in `default clocking`. With a `$inferred_clock` default and an omitted actual, the checker uses the effective `default clocking` at the static instance, including in generate scopes or at a `bind` target. Elaboration reports a missing default clocking. The `$inferred_disable` default uses the corresponding scope's `default disable iff` expression, or `1'b0` when absent. When used in `disable iff`, it can cancel a pending check between sampling edges. The checker body supports `default disable iff`, `let`, `localparam`, named sequences and properties, and concurrent property checks. Untyped formals, event lists, and procedural checkers remain outside this profile.

```systemverilog
checker payload_check(event sample = $inferred_clock, logic disabled = $inferred_disable, logic valid,
                      logic [7:0] data, expected);
    default clocking @sample;
    endclocking
    default disable iff disabled;
    a_payload: assert property (valid |-> data == expected);
endchecker

module link(input logic clk, reset_n, valid, input logic [7:0] data, expected);
    default clocking @(posedge clk);
    endclocking
    default disable iff !reset_n;
    payload_check monitor(.valid(valid), .data(data), .expected(expected));
endmodule
```

#### Incremental BMC cho Event Mask / Incremental BMC for Event Mask

Thêm `--search incremental` vào `dev-check-events` để mở rộng từng transition trong cùng một phiên. Chế độ thử nghiệm dùng toàn bộ mô hình với lịch tự do. Các kiểm tra prefix được giới hạn tài nguyên. Một mục tiêu chỉ được loại khi truy vấn SAT chứng minh mục tiêu đó không đạt được trong prefix. Kết quả cuối xét giả định và nghĩa vụ còn mở tại bound yêu cầu. Witness được replay trên mô hình đầy đủ. Chạy lại lệnh với cùng tùy chọn khi so sánh; mặc định vẫn dùng BMC chuẩn.

Add `--search incremental` to `check-events` or `dev-check-events` to append transitions in one session. Resource-bounded prefix queries retire only goals proved unreachable in the prefix. Final feasibility and pending obligations are evaluated at the requested bound, and witnesses are replayed on the full model. JSON exposes `incremental_bmc` counters for encoded transitions, prefix queries, closed goals and reused base clauses.

Manifest v2 accepts `option profile Q3A-EVENT-MASK-R18` in the standard build. The public commands are `check-events`, `prove-events`, `verify-events` and `verify-event-proof`. Use `prove-events --engine induction --k N` for event k-induction or `--engine portfolio` for one shared deadline across bounded search, induction and PDR. Use `--seed-invariant DIR` with incremental assertion BMC or PDR to reuse an earlier PDR certificate directory. The candidate is checked against the current model. Use `--exit-codes distinct` to receive code 4 for a successful bounded assertion check.

```powershell
& $q3a dev-check-events .\project.q3a --property p_rooted --frames 16 --memory-mib 192 --timeout-ms 240000 --search incremental --output-dir .\fifo-evidence
```

#### Clock muxes and memory abstractions / Clock mux và trừu tượng hóa bộ nhớ

The Event Mask synthesis profiles can inspect a project with `--parse-project`, `--elaborate-project` and `--lower-project`. Each accepts `--json`. Use `properties` to list the goals after lowering.

A clock selected by `sel ? clk_test : clk_func` uses the previous and current settled multiplexer output. Changing `sel` can generate a clock edge even if both clock inputs hold. The select must be independent of edge-triggered state. The model operates on settled digital samples and does not resolve sub-step glitches or analog pulse widths.

To check a fixed mode, add `constant test_en 0` or `constant test_en 1` to a version 2 Event Mask manifest. It fixes a one-bit top-level input for every sample. Select one value per manifest. The constant appears in the result and evidence, and replay requires the original setting.

The Event Mask synthesis profiles use packed storage up to 32,768 bits per array. Larger top-level two-state RAMs with unconstrained initial contents and clocked whole-element writes can use symbolic addresses. Bounded search and event k-induction constrain reads against earlier accesses, including when two symbolic addresses are equal. Witness replay checks the values with a sparse memory snapshot. The encoding size depends on the number of accesses and the verification bound. Symbolic RAM currently requires logical clock edges and the full model. Search with PDR and the property-cone option require packed storage.

For an opt-in control-only abstraction, add `abstract_memory mem` to name a top-level unpacked memory. Each indexed element read gets an independently unconstrained value at each sample, and clocked nonblocking writes do not allocate memory storage. A safety proof over this model also holds for the concrete design under the same assumptions. An abstract counterexample or cover is a candidate and may be spurious. The result reports `ABSTRACT_COUNTEREXAMPLE` or `ABSTRACT_COVER`, with the memory names and `may_be_spurious` in the output. Witness replay validates the abstract model. Use exact storage to confirm a concrete witness.

Các profile Event Mask synthesis hỗ trợ `--parse-project`, `--elaborate-project`, `--lower-project` và tùy chọn `--json`. Dùng `properties` để liệt kê thuộc tính sau khi dựng mô hình.

Clock mux tạo cạnh theo mức đầu ra đã ổn định ở bước trước và bước hiện tại. Đổi tín hiệu chọn có thể tạo cạnh khi cả hai clock đầu vào giữ nguyên. Tín hiệu chọn không được phụ thuộc vào trạng thái cập nhật theo cạnh. Có thể dùng `constant test_en 0` hoặc `constant test_en 1` trong manifest phiên bản 2 để cố định chế độ. Replay phải dùng đúng giá trị đã ghi trong bằng chứng.

Event Mask dùng biểu diễn packed cho mỗi mảng tới 32.768 bit. RAM hai trạng thái lớn hơn ở mô-đun top có thể dùng địa chỉ tượng trưng khi khởi tạo tự do và ghi nguyên phần tử theo clock. BMC và k-induction kiểm tra giá trị đọc theo các lượt truy cập trước, kể cả khi hai địa chỉ tượng trưng trùng nhau. Replay kiểm tra lại các giá trị bằng bảng thưa. Mô hình này dùng cạnh clock logic và cần mô hình đầy đủ. PDR và tùy chọn thu gọn theo thuộc tính dùng biểu diễn packed.

Để chủ động dùng trừu tượng hóa, thêm `abstract_memory mem` để kiểm chứng thuộc tính điều khiển trên mô hình cho phép mỗi lần đọc phần tử nhận một giá trị tự do. Chứng minh an toàn vẫn áp dụng cho RAM thật với cùng giả định. Tool đánh dấu witness trừu tượng bằng `may_be_spurious`. Cần dùng mô hình chính xác để xác nhận witness trên RTL thật.

**Reopening archived Event Mask evidence.** Retain the executable version with each archived witness. When `dev-verify-events` reports a model-identity or signal-count mismatch for an unchanged project, reopen the archive with the build that produced it. To obtain evidence for the current build, rerun the original property, assumptions and bound into a fresh directory, then verify that result. Record both verdicts and sample locations. A new valid witness may reach the property at a different sample.

**Mở lại bằng chứng Event Mask lưu trữ.** Lưu phiên bản chương trình cùng mỗi witness. Nếu `dev-verify-events` báo lệch định danh mô hình hoặc số tín hiệu dù dự án giữ nguyên, hãy mở lại bằng bản build đã tạo witness. Để lấy bằng chứng cho bản hiện tại, chạy lại cùng thuộc tính, giả định và giới hạn vào thư mục mới rồi xác minh kết quả. Ghi cả hai kết quả và vị trí mẫu. Witness mới hợp lệ có thể đạt thuộc tính ở mẫu khác.

### 5.8 Giải file SAT theo DIMACS CNF

Tạo ví dụ file `example.cnf`:

```powershell
@'
c (x1 OR x2) AND (NOT x1 OR x2)
p cnf 2 2
1 2 0
-1 2 0
'@ | Set-Content -Encoding Ascii .\example.cnf
```

Chạy solver:

```powershell
& $q3a --sat-dimacs .\example.cnf
```

Output có dạng:

```text
Q3A_SAT_STATUS SAT
Q3A_SAT_STATS variables=<count> clauses=<count> assumptions=<count> decisions=<count> propagations=<count> conflicts=<count> learned=<count> backjumps=<count> nonchrono_backjumps=<count>
Q3A_SAT_MODEL v <signed literals> 0
```

Các giá trị trong dòng thống kê thay đổi theo input. `clauses` đếm clause được solver giữ sau chuẩn hóa; tautology bị loại bỏ.

`SAT`/`UNSAT` chỉ là kết quả cho CNF file đã nhập. Đây không phải kết quả formal verification cho RTL.

### 5.9 Tạo và kiểm tra CNF proof artifact (thử nghiệm riêng)

Build tiện ích tách biệt:

```powershell
.\prototype\checker\build.ps1
```

Tạo DRAT artifact cho một file DIMACS CNF không thỏa được:

```powershell
$modelHash = '<64 hexadecimal digits for the exact model identity>'
& .\prototype\bin\q3aformal-proofcheck.exe `
    --create-drat .\obligation.cnf .\obligation.q3adrat `
    --model-sha256 $modelHash --query-kind induction-base
```

Kiểm tra lại artifact với cùng CNF và metadata mong đợi:

```powershell
& .\prototype\bin\q3aformal-proofcheck.exe `
    --check-drat .\obligation.cnf .\obligation.q3adrat `
    --model-sha256 $modelHash --query-kind induction-base
```

Proof search DPLL giản lược chỉ xử lý CNF độc lập; `--query-kind` và `--model-sha256` do caller cung cấp, còn query hash được tính từ đúng bytes của file CNF. Lệnh chưa xác nhận CNF được sinh từ model hoặc từ induction obligation đã chỉ định. Vì vậy kết quả `Q3A_PROOF_CHECK ACCEPTED` chỉ có nghĩa là DRAT chứng minh đúng CNF cụ thể không thỏa được và metadata trùng giá trị caller yêu cầu; không phải `PROVEN` cho RTL. Xem [giới hạn và schema artifact](prototype/checker/README.md).

### 5.10 Chứng minh scalar, sequence và implication bằng k-induction

Lệnh này tự tạo riêng obligation base và induction step từ project RTL đã lower thành T-IR:

```powershell
New-Item -ItemType Directory -Force .\evidence\trial | Out-Null
& $q3a --prove-inductive .\prototype\known-pass-combinational.q3a `
    --property p_y_implies_a --output-prefix .\evidence\trial\p_y_implies_a
```

Với SVA implication `|->` cùng sample, có thể chạy vector kiểm chứng sau:

```powershell
& $q3a --prove-inductive .\prototype\sva-induction-overlapped.q3a `
    --property p_y_implies_a --output-prefix .\evidence\trial\sva_y_implies_a
```

Induction nhận predicate scalar hoặc chuỗi gồm các predicate một bit nối bằng `##0`. Với `|->`, cả hai vế được lấy ở cùng sample. Chuỗi `(a ##0 b) |-> (c ##0 d)` được mã hóa thành `(!a || !b || c) && (!a || !b || d)`.

Assertion `|=>` được hỗ trợ khi hai vế đều là chuỗi cùng sample, không có delay/repetition khác `##0`, và property không cần guarded `$past`. Consequent được lấy ở sample tiếp theo: `(a ##0 b) |=> (c ##0 d)` tạo các mệnh đề `(!a[t] || !b[t] || c[t+1]) && (!a[t] || !b[t] || d[t+1])`. Có thể chạy vector:

```powershell
& $q3a --prove-inductive .\prototype\sva-induction-nonoverlapped.q3a `
    --property p_pair_implies_next_q --output-prefix .\evidence\trial\sva_pair_next_q
```

Các assumption trong induction nhận scalar và chuỗi tuyến tính một bit có fixed delay, positive bounded repetition, `|->`, hoặc `|=>`. Sequence-only assumptions cần ít nhất một match path ở mỗi start có toàn bộ horizon trong proof window. Với implication assumptions, mỗi antecedent match path tạo một consequent obligation; `|=>` bắt đầu consequent ở sample kế tiếp endpoint. Assumption start ở phần đuôi không đủ maximum horizon được bỏ qua giống nhau trong encoder và independent replay. Delayed assumptions có guarded `$past` bị từ chối; implication assumption `|=>` có guarded `$past` cũng bị từ chối vì history-valid guard hiện được gắn với property start, không phải sample dịch của operand.

Không truyền `--k` thì dùng `k=1`. Có thể chọn depth lớn hơn, ví dụ:

```powershell
& $q3a --prove-inductive .\prototype\known-pass-combinational.q3a `
    --property p_y_implies_a --k 2 `
    --output-prefix .\evidence\trial\p_y_implies_a_k2
```

Với depth `k`, base obligation xét property-start frame `0..k-1`; step giả định property tại các start frame `0..k-1` rồi kiểm tra start frame `k`. Với `|->`, base/step dùng lần lượt `k`/`k+1` sample frame. Với `|=>`, mỗi start cần successor: base dùng sample frame `0..k`, step dùng `0..k+1`; cả `|=>` và các sequence trễ đều phải thỏa `k + target_horizon <= 10000`. Assumptions được áp dụng tại các complete property-start trong proof window; temporal start có full horizon vượt ngoài trace không tạo ràng buộc. Base áp dụng trạng thái khởi tạo của history-valid guard; step để trạng thái frame 0 tự do, kể cả history-valid, như yêu cầu của phép quy nạp. SAT assignment được replay độc lập với phương trình T-IR, assumption và điều kiện base/step trước khi lưu witness. `Q3A_INDUCTION_BASE_FRAMES` và `Q3A_INDUCTION_STEP_FRAMES` là property-start frame ranges. Checker query kind là `induction-base`/`induction-step` khi `k=1`, và `induction-k<k>-base`/`induction-k<k>-step` khi `k>1`.

Kết quả được lưu thành `.base.cnf`, `.step.cnf` và, nếu obligation tương ứng UNSAT, `.base.q3adrat`, `.step.q3adrat`. Nếu obligation SAT, lệnh lưu `.base.witness.txt` hoặc `.step.witness.txt` sau khi replay thành công. Base SAT được báo `Q3A_INDUCTION_STATUS FAIL` và ghi frame lỗi vì đó là trace reachable từ initial state. Step SAT được báo `NOT_<k>_INDUCTIVE`; witness có thể không reachable và không đủ để kết luận thiết kế FAIL. Nếu replay từ chối SAT model, kết quả là `UNKNOWN`. Lệnh không ghi đè file có sẵn. `Q3A_INDUCTION_STATUS PROVEN` chỉ xuất hiện nếu cả base và step đều UNSAT và artifact của cả hai được checker kiểm tra độc lập; output ghi rõ scope `GENERATED_TIR_MODEL`. CNF query hash dùng đúng bytes được lưu; model hash là SHA-256 của serialized T-IR.

Subset hiện tại nhận scalar assertion hoặc chuỗi một-bit cùng sample gồm các term nối bằng `##0`; với property không implication, sequence phải match ở mọi start frame. Standalone scalar assertion sequence còn hỗ trợ fixed delay, finite bounded delay range ##[m:n], và positive bounded repetition (`[*m:n]`, với `m > 0`) nếu automaton là một đường tuyến tính, số tổ hợp repetition không quá 4096, và tổng horizon thỏa `k + horizon <= 10000`. Ví dụ `a[*2] ##2 b[*2]` yêu cầu `a` đúng ở hai sample liên tiếp rồi `b` đúng ở hai sample bắt đầu sau hai chu kỳ. Với bounded repetition, sequence thành công nếu ít nhất một lựa chọn độ dài match; encoder biểu diễn OR giữa các match path và replay kiểm tra độc lập. Delayed scalar assertions không được dùng guarded `$past`. Assertion implication `|->` và `|=>` còn hỗ trợ antecedent/consequent là chuỗi tuyến tính có fixed delay, finite bounded delay range ##[m:n], và positive bounded repetition. Mỗi antecedent match path tạo một obligation riêng cho consequent; với `|=>`, consequent bắt đầu ở sample ngay sau endpoint của antecedent, còn `|->` bắt đầu tại endpoint. Tổng horizon gồm horizon lớn nhất của antecedent, độ dịch implication và horizon lớn nhất của consequent; tổng này cộng `k` không vượt 10000 transition. Ví dụ `(a ##1 b) |-> (c ##2 d)` so khớp `a,b` trước, rồi yêu cầu một match của `c,d` bắt đầu tại endpoint `b`. Nếu operand implication có temporal offset khác 0, guarded `$past` bị từ chối; các implication cùng sample `|->` vẫn giữ guard ở property start. Finite bounded delay range ##[m:n] được hỗ trợ bằng existential endpoint matching; unbounded delay range bị từ chối. Assumption cũng nhận fixed-delay hoặc finite bounded-delay-range sequence và implication với positive bounded repetition. Sequence assumptions cần match ít nhất một path ở mỗi complete start; implication assumptions yêu cầu consequent cho từng antecedent match path. Chỉ các start có toàn bộ maximum horizon trong proof window mới được áp dụng, và các start ở phần đuôi không đủ horizon bị bỏ qua. Delayed assumptions có guarded `$past` bị từ chối. Trạng thái RTL ban đầu không ràng buộc, theo Phase 0 contract. `NOT_<k>_INDUCTIVE` nghĩa là base không tìm thấy lỗi trong prefix và step có model SAT; step witness có thể unreachable. `UNKNOWN` nghĩa là proof search chạm giới hạn hoặc SAT witness không replay được. `PROVEN` là kết quả cho property trong T-IR đã tạo, không xác nhận correctness của source-to-T-IR translation.

Trong implication, consequent có thể bắt đầu trực tiếp bằng delay, ví dụ `req |-> ##2 ack` hoặc `req |-> ##[1:4] ack`. Delay tính từ mẫu kết thúc của antecedent đối với `|->`, và từ mẫu kế tiếp đối với `|=>`; giới hạn horizon, repetition và replay vẫn áp dụng như mô tả ở trên.

Có thể tùy chọn cache các proof DRAT đã kiểm tra cho base/step để tránh chạy lại SAT solver khi toàn bộ identity khớp:

```powershell
& $q3a --prove-inductive .\prototype\known-pass-combinational.q3a `
    --property p_y_implies_a `
    --output-prefix .\evidence\trial\p_y_implies_a_cached `
    --cache-dir .\evidence\proof-cache
```

Lần đầu sẽ báo `STORED`; lần sau có thể báo `HIT`. Trước khi báo HIT, Q3AFormal tạo lại đúng model/CNF và dùng DRAT checker hiện tại kiểm tra proof đã lưu. Thay đổi source/model, profile, query, build, checker, property, depth hoặc cấu hình solver sẽ tạo cache miss. Cache không lưu witness SAT, kết quả `UNKNOWN`, BMC, hoặc trạng thái tìm kiếm. Nếu cache không dùng được, solver vẫn chạy mới; cache không làm thay đổi cách phân loại kết quả. Xem [chi tiết proof cache](prototype/source/cache/README.md).

### 5.11 Lưu run bundle có định danh và hash

Lệnh sản phẩm `prove` tự lưu phản ví dụ assertion đã qua phát lại độc lập vào thư mục con mới của `q3aformal-results` trong thư mục làm việc. Trường JSON `bundle_dir` chứa đường dẫn tuyệt đối để mở lại bằng `--verify-bundle`. Cơ chế này áp dụng cho BMC, phản ví dụ khả đạt từ bước cơ sở của k-induction, và phản ví dụ PDR. Dùng `--bundle-dir` để chọn vị trí khác. Nếu không thể ghi bundle bắt buộc, `prove` trả `ENGINE_ERROR` với mã thoát `3`. Các lệnh Phase 0 `--bmc` và `--prove-inductive` tiếp tục yêu cầu tùy chọn rõ ràng để lưu bundle.

Thêm `--bundle-dir` để lưu project snapshot, RTL, T-IR, query CNF, kết quả property, checker/build identity và SHA-256 vào một thư mục bundle mới:

```powershell
& $q3a --bmc .\prototype\bmc-state-failure.q3a `
    --property p_q_tracks_a --frames 1 `
    --bundle-dir .\evidence\trial\bmc-run

& $q3a --prove-inductive .\prototype\known-pass-combinational.q3a `
    --property p_y_implies_a `
    --output-prefix .\prototype\bin\trial-induction `
    --bundle-dir .\evidence\trial\induction-run
```

Bundle output path phải chưa tồn tại; Q3AFormal không ghi đè evidence cũ. `manifest.json` liệt kê schema, status, profile, source/model/query/build/checker identity, assumption names, reset/initial-state policy, giới hạn tài nguyên, và role/size/hash của từng artifact. Giá trị limit bằng `0` có nghĩa là không giới hạn. `manifest.sha256` là hash của chính manifest. Các artifact nằm dưới những thư mục `source-snapshot/`, `model/`, `queries/`, `properties/` và, nếu yêu cầu `--vcd` cùng `--bundle-dir`, `trace/`. BMC trace JSON chỉ được lưu sau khi replay độc lập thành công; induction bundle lưu hai CNF, DRAT đã kiểm tra, và witness đã replay nếu có.

Khi dùng `--bundle-dir`, tool công bố kết quả truy vấn sau khi ghi xong bundle. Nếu không thể ghi bundle, tool trả mã thoát `1` và báo lỗi xuất kết quả.

### Bộ nhớ khi chạy formal

Lệnh `--bmc` chỉ tuần tự hóa mô hình và ghi truy vấn khi yêu cầu `--bundle-dir`. Bundle ghi truy vấn và trace JSON trực tiếp vào thư mục tạm, sao chép waveform theo từng khối 64 KiB rồi công bố thư mục hoàn chỉnh. Kiểm tra xem điều kiện kích hoạt của property có thể xảy ra dùng chung truy vấn gốc và một clause tạm. Phép quy nạp chuyển quyền sở hữu bản ghi chứng minh sang bước kiểm tra để tránh tạo thêm một bản sao.

Trên Windows, `--bmc` và `--prove-inductive` đọc RAM còn khả dụng khi bắt đầu. Ngân sách mặc định cho bộ nhớ riêng của tiến trình bằng mức đang dùng cộng một nửa lượng RAM khả dụng lúc đó. Tool cũng kiểm tra định kỳ lượng RAM khả dụng còn lại, với mức dự phòng bằng một phần tư lượng ban đầu và tối đa 512 MiB. MiB là mebibyte, tương đương 1.048.576 byte.

Trên Linux, RAM khả dụng là mức thấp hơn giữa `MemAvailable` của host và phần còn lại trong các quota hữu hạn của cgroup v2 (`memory.max - memory.current`) từ cgroup hiện tại đến mount root. `search_available_memory_source` trong `run_configuration` hoặc `resource_limits` ghi rõ `linux-host-and-cgroup-v2` hay `linux-host`; Windows và macOS ghi nguồn host tương ứng. Khi không đọc được cgroup metadata, công cụ dùng phép đo host thay vì xem quota không xác định là giới hạn vô hạn.

Mỗi kết quả formal có thêm `process_peak_resident_memory_bytes` và `process_peak_resident_memory_measured` trong `run_configuration` (hoặc `resource_limits` của lệnh phát triển). Trường này ghi high-water mark bộ nhớ resident của toàn bộ tiến trình: Windows dùng `PeakWorkingSetSize`; Linux và macOS dùng `ru_maxrss`. Đây là RAM resident, không phải private commit, và gồm cả thời gian nạp nguồn trước khi chạy engine. Nếu cờ measured là `false`, số byte bằng 0 nghĩa là hệ điều hành không cung cấp phép đo; không có nghĩa tiến trình không dùng RAM. Chỉ so sánh các lượt chạy dùng cùng hệ điều hành và cùng workload. / Each formal result also reports `process_peak_resident_memory_bytes` and `process_peak_resident_memory_measured` in `run_configuration` (or development `resource_limits`). This is the resident-memory high-water mark for the entire process: Windows uses `PeakWorkingSetSize`; Linux and macOS use `ru_maxrss`. It is resident memory, not private commit, and includes source loading before the engine runs. If the measured flag is `false`, zero bytes means the OS did not provide the metric; it does not mean the process used no RAM. Compare runs only on the same operating system and workload.

Bộ giải lưu các mệnh đề gốc trong một vùng bộ nhớ liền mạch để giảm chi phí cấp phát cho từng mệnh đề. Trước khi mở rộng vùng này, tool kiểm tra ngân sách cho vùng mới trong lúc vùng cũ vẫn còn tồn tại.

Ví dụ dưới đây đặt trần 2.048 MiB, yêu cầu chừa 1.536 MiB RAM khả dụng cho Windows và các ứng dụng, và dùng thư mục tạm trên ổ đĩa bạn chọn. Tạo thư mục tạm một lần trước khi chạy.

```powershell
$env:Q3A_MEMORY_LIMIT_MIB = '2048'
$env:Q3A_MEMORY_RESERVE_MIB = '1536'
$env:Q3A_SCRATCH_DIR = (New-Item -ItemType Directory -Force .\q3a-scratch).FullName
# Chạy lệnh --bmc hoặc --prove-inductive như bình thường.
Remove-Item Env:Q3A_MEMORY_LIMIT_MIB, Env:Q3A_MEMORY_RESERVE_MIB, Env:Q3A_SCRATCH_DIR
```

Khi chạm giới hạn bộ nhớ, lệnh sản phẩm `prove` trả `RESOURCE_LIMIT`, mã thoát `1` và trường JSON `resource_limit: memory`. Nếu chạm giới hạn trong engine, lệnh Phase 0 `--bmc` hoặc `--prove-inductive` vẫn trả `UNKNOWN`, mã thoát `3` và chẩn đoán `Q3A_RESOURCE_LIMIT MEMORY`. Các điểm kiểm tra nằm quanh giai đoạn xây mô hình, mã hóa và giải truy vấn. Trước khi tạo transition frame, encoder ước lượng bằng phép nhân có kiểm tra tràn cho số lượng signal × số frame và hỏi memory guard trước khi cấp phát các slot giá trị. Tiến trình vẫn có thể tăng bộ nhớ giữa hai lần kiểm tra. Trần này đo bộ nhớ riêng được cam kết của tiến trình. Benchmark Phase 0 ghi working set đỉnh, tức số trang của tiến trình đang nằm trong RAM.

Khi mở lại bundle, trình xác minh băm tệp theo khối 64 KiB. Các tệp phụ như waveform và bản sao nguồn chỉ cần kiểm tra kích thước và mã băm. Dữ liệu dùng để replay hoặc kiểm chứng được nạp lại theo từng phép kiểm tra. Mô hình, cơ sở mệnh đề SAT và trạng thái tìm kiếm vẫn dùng RAM.

Lệnh `q3aformal-proofcheck --check-drat` đọc chứng thư từ đĩa theo từng dòng. Luồng quy nạp ghi cả hai truy vấn CNF và bản ghi chứng minh vào đĩa tạm. Mặc định vị trí tạm nằm cạnh đường dẫn `--output-prefix`. Đặt `Q3A_SCRATCH_DIR` để chọn một thư mục đã tồn tại trên ổ khác. Thư mục đầu ra và thư mục tạm cần đủ dung lượng. Q3AFormal dọn tệp tạm khi thoát theo luồng bình thường, kể cả khi chạm giới hạn RAM. Checker đọc trực tiếp từ tệp tạm và chứng thư chỉ được công bố sau khi checker chấp nhận. Cache cũng đọc truy vấn và chứng thư theo luồng từ đĩa.

`Q3A_MEMORY_LIMIT_MIB` và `Q3A_MEMORY_RESERVE_MIB` cũng áp dụng khi kiểm tra chứng thư, kiểm tra lại cache và mở bundle. Checker độc lập trả `RESOURCE_LIMIT` nếu chạm ngân sách. Lệnh xác minh bundle giữ mã thoát `3` cho trường hợp không thể kết luận do giới hạn tài nguyên. Cache giữ mục đang có để lần chạy với ngân sách lớn hơn có thể kiểm tra lại.

Kết quả mâu thuẫn giữa assumptions được lưu cùng feasibility CNF và status `INCONSISTENT_MODEL_OR_ASSUMPTIONS`, không được coi là pass/fail chức năng. Dùng `--verify-bundle` trong mục 5.12 để kiểm tra lại một bundle đã lưu. Proof cache hỗ trợ các truy vấn k-induction được chấp nhận; bundle vẫn lưu source/model/query/evidence đầy đủ. Xem [tài liệu bundle](prototype/source/bundle/README.md).

Khóa proof cache bao gồm mã băm của chính tệp project manifest. Đổi nội dung manifest sẽ tạo khóa mới dù mô hình và truy vấn vẫn giống nhau. Hai bản sao manifest giống nhau từng byte có thể dùng lại proof khi các định danh còn lại trùng khớp.

### 5.12 Mở bundle và kiểm tra lại evidence

`--verify-bundle` chỉ đọc thư mục bundle. Lệnh xác minh hash manifest, snapshot source/RTL, T-IR, query CNF, và toàn bộ artifact được manifest liệt kê. Nếu có DRAT proof và checker ID/schema/source fingerprint tương thích, Q3AFormal kiểm tra lại từng cặp proof/CNF theo đúng model/query hash:

```powershell
& $q3a --verify-bundle .\evidence\known-pass\run-bundle-2026-11-16-v2
& $q3a --verify-bundle .\evidence\known-fail\run-bundle-2026-11-16-v2
```

Kết quả known-pass có thể báo `Q3A_BUNDLE_STATUS REVALIDATED` vì có base/step DRAT artifact tương thích. Với bundle BMC có witness, verifier dựng lại subset T-IR được hỗ trợ từ JSON, rồi replay độc lập trace qua phương trình, assumptions và property. Output gồm `Q3A_BUNDLE_TRACE_REPLAY VALIDATED` và scope `REPLAYED_BMC_WITNESS_FOR_SERIALIZED_TIR`. Với assertion `BOUNDED_PASS` không có witness và cover miss `UNKNOWN`, verifier có thể tái tạo CNF từ T-IR đã lưu, yêu cầu CNF khớp từng byte, xác nhận model/assumptions khả thi và chạy lại truy vấn UNSAT khi fingerprint SAT bit-blaster tương thích. Cover miss vẫn là `NOT_FOUND_WITHIN_BOUND`, không phải `UNREACHABLE`. Những kết quả này chỉ xác nhận truy vấn trên T-IR đã lưu; không xác nhận RTL được dịch đúng sang T-IR. Nếu không có bằng chứng revalidation tương thích, bundle giữ trạng thái `HISTORIC`. Hash, CNF tái tạo hoặc DRAT không khớp sẽ gây lỗi và lệnh trả exit code khác 0. Proof cache của lệnh k-induction không cache bundle.

`Q3A_BUNDLE_VCD VERIFIED` xác nhận VCD trong bundle BMC khớp với danh sách tín hiệu, chỉ số mẫu và giá trị từ witness đã phát lại. Khi mô hình được dựng lại từ RTL, công cụ cũng đối chiếu khai báo dải bit với RTL. VCD lịch sử có thể biểu diễn xung lấy mẫu bằng các mốc thời gian và lược bỏ tín hiệu clock. VCD nhập riêng bằng `trace import-vcd` chỉ dùng để xem waveform.

Dùng chế độ yêu cầu nguồn để đối chiếu bằng chứng với trình biên dịch Q3AFORMAL hiện tại.

```powershell
& $q3a --verify-bundle .\run-bundle --require-source-model
```

Lệnh biên dịch lại các tệp RTL/SVA đã lưu trong bundle, kể cả khi fingerprint của trình biên dịch cũ khác bản đang chạy. Mã thoát 0 yêu cầu mô hình tái tạo khớp và bằng chứng được xác minh lại. Kết quả thành công có cả `Q3A_BUNDLE_SOURCE_MODEL VERIFIED` và `Q3A_BUNDLE_STATUS REVALIDATED`. Mô hình khác, bằng chứng chỉ còn trạng thái lịch sử hoặc tệp record của lượt chạy bị gián đoạn trả mã 1. Chế độ này cũng tái tạo truy vấn Boolean dạng Conjunctive Normal Form (CNF) khi fingerprint của bộ mã hóa SAT cũ khác bản hiện tại. Hash của CNF tái tạo phải khớp bản lưu trước khi kiểm tra proof, phát lại witness hoặc chạy lại truy vấn có giới hạn. Trình kiểm tra DRAT hiện tại có thể kiểm tra lại proof từ bản có fingerprint khác nếu định dạng và ID checker của artefact còn được hỗ trợ. Kiểm tra này xác nhận khả năng tái tạo bằng trình biên dịch hiện tại. [Phạm vi xác minh bundle](prototype/source/bundle/README.md)

### Phạm vi kiểm tra giả định

Kết quả của từng thuộc tính có thể chứa `environment_feasibility` sau khi công cụ thử kiểm tra tính khả thi. Trạng thái `SAT` xác nhận có tiền tố hợp lệ đến mẫu `bound`, còn `UNSAT` xác nhận không có tiền tố hợp lệ trong truy vấn đó. `INITIAL_SAMPLE` áp dụng cho mẫu 0. `FINITE_PREFIX` áp dụng cho tiền tố nhiều mẫu. `UNKNOWN` nghĩa là truy vấn chưa quyết định được. Mốc `bound` mô tả phạm vi truy vấn và có thể nằm sau mẫu mâu thuẫn đầu tiên.

Với PDR, trường này ghi lần kiểm tra tiền tố đã hoàn thành, bao gồm lần kiểm tra khi phát lại witness nếu có. Nếu ngân sách dừng lần kiểm tra kế tiếp, kết quả có thể vẫn ghi tiền tố ngắn hơn đã xác nhận. Trạng thái proof của thuộc tính nằm ở trường `status` riêng.

Để yêu cầu PDR kiểm tra tính khả thi sâu hơn, thêm `--feasibility-frames N` vào tùy chọn của engine. `N` nằm trong khoảng 0 đến 128 và đếm số chuyển trạng thái kể từ mẫu 0. Ví dụ, `--max-depth 1 --feasibility-frames 3` giữ giới hạn tìm kiếm PDR ở độ sâu 1 và kiểm tra giả định đến hết mẫu 3. Truy vấn này dùng chung ngân sách `--max-queries`, thời gian và bộ nhớ của lượt chạy. Job PDR trong kế hoạch batch phiên bản 2 dùng `feasibility_frames N`.

Khi BMC, k-induction hoặc PDR xác nhận giả định mâu thuẫn, `--bundle-dir` lưu truy vấn khả thi cùng mã nguồn và mô hình. Kiểm tra lại bằng `--verify-bundle <dir> --require-source-model`. Bundle này ghi kết quả `INCONSISTENT_MODEL_OR_ASSUMPTIONS` và chỉ chứa bằng chứng về tiền tố đã kiểm tra. Trình xác minh dựng lại và chạy truy vấn đó một lần nữa.

### 5.13 Đo functional coverage tĩnh / Measure static functional coverage

Trong bản build từ mã nguồn, chọn profile hai trạng thái `Q3A-P0-R0.10` trong manifest. Khai báo `covergroup @(posedge clk)` ở module top và tạo từng instance bằng `new`. Mỗi coverpoint dùng bin giá trị hoặc khoảng hằng, có thể đặt `iff` trên coverpoint, bin thường, bin illegal và cross. Cross tự sinh tuple từ các bin thường theo thứ tự khai báo trục. Nếu một trục ghi trực tiếp tên tín hiệu packed, Q3AFORMAL tạo một coverpoint tự động cùng tên và dùng lại coverpoint đó trong các cross khác của cùng covergroup. Danh sách `properties` hiển thị tên gốc để chạy từng mục tiêu bằng `prove`.

In a source build, select the two-state `Q3A-P0-R0.10` profile in the manifest. Declare the covergroup in the selected top module and construct each instance using `new`. The sampling event uses the proof model's single positive-edge clock. Use explicit constant values and inclusive ranges in the bins. Give a coverpoint an explicit label when sampling an expression. A labeled cross accepts 2 to 64 distinct coverpoints or packed integral signal names in the same covergroup, with at most 4096 eligible tuples. A bare signal name creates one implicit coverpoint with automatic bins. Every cross in the same covergroup reuses that point. [IEEE 1800-2017, Clauses 19.5 and 19.6](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=559)

```systemverilog
covergroup request_groups @(posedge clk);
  op: coverpoint opcode iff (valid) {
    bins read_or_write = {[0:3]};
    ignore_bins reserved = {2};
    illegal_bins bad_opcode = {3};
  }
  response: coverpoint accepted {
    bins no = {0};
    bins yes = {1};
  }
  op_response: cross op, response;
endgroup
request_groups requests = new();
```

```powershell
& $q3a properties .\project.q3a --json
& $q3a coverage .\project.q3a --engine bmc --frames 12 --output-dir .\coverage-bmc |
    Set-Content -Encoding utf8 coverage-bmc.json
& $q3a coverage .\project.q3a --engine pdr --max-depth 32 --output-dir .\coverage-pdr |
    Set-Content -Encoding utf8 coverage-pdr.json
```

Mỗi lượt tạo một thư mục bằng chứng mới và xuất báo cáo JSON. `HIT` có witness đã replay, `UNREACHED_WITHIN_BOUND` là chưa đạt trong số transition đã kiểm, `UNREACHABLE_PROVEN` có chứng chỉ đã kiểm tra, `EXCLUDED` là bin bị loại, và `UNKNOWN` là chưa có kết luận. Giá trị ignored và illegal bị loại khỏi bin thường dù chúng chồng lấn. Witness của bin illegal được tính riêng. Dùng đường dẫn trong `proof.bundle_dir` với `--verify-bundle` hoặc `gui`.

Each run creates a new evidence directory and prints a JSON report. The formal hit fraction uses normal bins and cross tuples as the denominator. Ignored and fully excluded normal bins are reported separately. Reached illegal bins are flagged and have their own witness bundles. The default per-target timeout is 10,000 ms. Exit `1` flags a reached illegal bin or an unknown result. Exit `2` denotes a setup error. The report measures reachability and does not calculate a simulation score based on hit counts or weights.

#### Covergroup trong Event Mask / Covergroups in Event Mask

Profile phát triển `Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT` hỗ trợ covergroup tĩnh ở module top. Có thể chọn một cạnh lên của tín hiệu clock đầu vào riêng cho mỗi covergroup. Transition bin chỉ cập nhật lịch sử tại cạnh của đúng miền clock và khi `iff` của coverpoint đúng. Dùng `properties --json` để lấy tên bin và miền lấy mẫu, rồi kiểm từng mục tiêu bằng `dev-check-events` hoặc `dev-prove-events`. Dùng `coverage` để chạy toàn bộ bin và nhận báo cáo theo miền clock. Báo cáo phân loại riêng kết quả trong giới hạn, chứng minh không thể đạt và ca chưa kết luận. Lệnh `coverage-sim` cũng nhận waveform mô phỏng có tín hiệu clock gốc với profile Event Mask.

The `Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT` profile supports static covergroups in the selected top module. Different groups can use different positive edges of one-bit input clocks. A transition bin advances on its own clock and only on samples qualified by the coverpoint's `iff`. Use the property inventory to find the generated target and sampling domain. Use `dev-check-events` or `dev-prove-events` per target. Use `coverage` to report all event targets together. With BMC, choose `--search canonical` or `--search incremental`. PDR uses `--max-depth`. Both accept per-target `--timeout-ms` and `--memory-mib`. Each target shows its sampling domain and the path to any witness or certificate. Use `coverage-sim` on a simulator VCD with the original clock signals for either supported profile.

```powershell
& $q3a properties .\project.q3a --json
& $q3a coverage .\project.q3a --engine bmc --frames 16 --search incremental --memory-mib 192 --output-dir .\coverage-events
& $q3a dev-check-events .\project.q3a --property '__q3a_coverage.hit.requests.op.read_or_write' --frames 16 --search incremental --output-dir .\read-witness
& $q3a dev-verify-events .\project.q3a --property '__q3a_coverage.hit.requests.op.read_or_write' --evidence-dir .\read-witness
```

Với witness của cross, JSON ghi `cross_attribution` gồm thứ tự các trục và từng tuple bin khớp tại mẫu witness. `dev-verify-events` dựng lại tuple từ mã nguồn và so với bản ghi trong `witness.schedule`. Với schedule cũ chưa lưu tuple, tool dựng lại chúng khi xác minh.

A cross witness reports `cross_attribution` with the axis order and every matching bin tuple at the witness sample. `dev-verify-events` regenerates the attribution from source and compares it with the record in `witness.schedule`. It also computes the attribution when reopening a legacy schedule that predates this record.

#### BMC chia sẻ lượt tìm kiếm / Shared BMC search

Bật `--search shared` khi cần kiểm nhiều bin trong cùng project và cùng độ sâu. Một nghiệm SAT có thể cung cấp witness cho nhiều bin. Mỗi bin đạt vẫn có bundle riêng để mở trong GUI hoặc xác minh bằng `--verify-bundle`. Các bin chưa đạt trong bound có kết quả trong JSON. Dùng chế độ mặc định `--search canonical` khi cần cả bundle cho các truy vấn chưa tìm thấy witness.

```powershell
& $q3a coverage .\project.q3a --engine bmc --frames 16 --search shared `
    --memory-mib 192 --output-dir .\coverage-shared
```

Shared search reuses the transition encoding and checks environmental feasibility once. It queries disjunctions of pending bins in groups of up to 64. An unsatisfiable query rules out the remaining group within the selected bound. Every hit is replayed before writing a standard bounded witness bundle. The shared report gives counts for feasibility and goal queries, satisfying assignments and replayed bundles. In shared mode, `--timeout-ms` applies to each encoding, solve or witness archive operation. `--memory-mib` sets the search memory budget. Unfinished targets retain `UNKNOWN` with the relevant proof status. Property Directed Reachability (PDR) continues to check each target separately.

#### Bin chuyển trạng thái / Transition bins

Dùng dạng `(0 => 1 => 2)`, nhóm giá trị như `([0:2], 4 => 5)`, hoặc phép lặp liên tiếp hữu hạn `(1[*2:4] => 2)`. Các mẫu có `iff` của coverpoint sai được bỏ qua. Điều kiện `iff` của bin được kiểm tại mẫu kết thúc. Một bin chuyển trạng thái và một bin giá trị có thể bắt cặp trong cross khi cả hai cùng khớp ở mẫu kết thúc.

Use `(0 => 1 => 2)`, value sets such as `([0:2], 4 => 5)`, or bounded consecutive repetition such as `(1[*2:4] => 2)`. Each alternative of a transition bin is enclosed in parentheses. Coverpoint `iff` determines which samples enter the shared history. Bin `iff` gates the completion sample. Ignored or illegal transition patterns remove matching contiguous subpaths from normal transition bins. State-bin exclusions affect state bins only. [IEEE 1800-2017, Clauses 19.5.2 and 19.5.5–19.5.6](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=564) · [Questa SIM User's Manual, transition-bin enable semantics](https://ww1.microchip.com/downloads/aemDocuments/documents/FPGA/swdocs/questasim/questa_sim_user_2024_2.pdf#page=1238)

#### Bin ký tự đại diện / Wildcard bins

Thêm `wildcard` trước `bins`, `ignore_bins` hoặc `illegal_bins`. Các bit `X`, `Z` và `?` trong mẫu có thể khớp với 0 hoặc 1. Ví dụ, ``wildcard bins opcode = {4'b1?0?};`` khớp 8, 9, 12 và 13. Có thể dùng mẫu trong từng bước của transition bin. Giá trị bị loại khỏi bin thường vẫn có thể xuất hiện trong transition bin.

Use sized binary, octal or hexadecimal literal patterns, or an ``'x`` or ``'z`` fill. Pattern widths up to 63 bits are supported. The effective coverpoint width determines which bits are compared. Extension of an unknown sign bit keeps the extended bits correlated. A range with wildcard endpoints begins at the least possible lower endpoint and ends at the greatest possible upper endpoint under the coverpoint's signedness. Value sets are represented as masks without enumerating each matching integer. An operation exceeding 4096 distinct symbolic masks in a set returns a source diagnostic. [IEEE 1800-2017, Clauses 19.5.4 and 19.5.7](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=568)

#### Chọn bin của cross / Cross-bin selection

Dùng `binsof(cp)` hoặc `binsof(cp.bin)` trong phần thân của cross. `intersect` chọn cả bin nếu tập giá trị của bin có giao với giá trị hay khoảng đã khai báo. Với transition bin, công cụ xét tập giá trị ở cuối chuỗi khi chọn bin, rồi kiểm tra cả chuỗi khi tìm witness. Có thể kết hợp các điều kiện bằng `!`, `&&`, `||` và dấu ngoặc.

Use a labeled cross, for example `transactions: cross op, route, status;`. The axes may mix declared coverpoints and implicit points created from bare signal names. Select tuples with `binsof(point)`, `binsof(point.bin)` and optional value, closed range, or open range lists such as `intersect {[$:1], [3:$]}`. A selected tuple retains its original predicates. A named `bins` declaration counts as one formal target even if it groups multiple tuples. Unguarded `ignore_bins` and `illegal_bins` remove matching tuples from normal cross coverage at elaboration. Illegal cross bins retain their witness query when they overlap an ignore selector. [IEEE 1800-2017, Clauses 19.6.1–19.6.3](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=574)

```systemverilog
request_status: cross op, response {
  bins accepted_read = binsof(op) intersect {0} && binsof(response.yes);
  ignore_bins rejected_read = binsof(op) intersect {0} && binsof(response.no);
}
```

Có thể thêm `iff (guard)` vào `ignore_bins` hoặc `illegal_bins` của coverpoint và cross. Điều kiện chỉ chặn lần lấy mẫu hoặc tuple đang xét. Bin thường vẫn nằm trong mẫu số nếu tập giá trị của nó còn phần hợp lệ về cấu trúc. Bin illegal vẫn ghi nhận vi phạm khi điều kiện của nó đúng, kể cả khi một bin ignore cũng khớp. Với transition bin, điều kiện được lấy tại mẫu kết thúc của đoạn chuyển bị loại, kể cả khi đoạn đó nằm trong một transition dài hơn.

Guarded `ignore_bins` and `illegal_bins` apply only when their `iff` expression holds at the relevant sample. A guarded exclusion can suppress one tuple in a grouped cross while another matching tuple still contributes a hit. Witness tuples reflect those guards. A guarded exclusion alone leaves the ordinary bin in the scoring denominator. An enabled illegal bin still reports the violation when an ignore bin also matches. For a transition exclusion, the guard is evaluated at the end of the excluded segment. [IEEE 1800-2017 §§19.5–19.6](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=559)

Dùng `with (expression)` để chọn tuple bin theo giá trị của các coverpoint đã khai báo trong cross. Mặc định chỉ cần một bộ giá trị thỏa điều kiện. `matches N` yêu cầu ít nhất `N` bộ giá trị phân biệt và `matches ($)` yêu cầu tất cả. Khi đã chọn một tuple bin, bộ đếm và formal witness dùng điều kiện lấy mẫu của toàn bộ tuple đó. Dùng `iff` khi cần lọc tại thời điểm lấy mẫu.

Use `with (expression)` on a cross selector to test its candidate bin tuples at elaboration. The predicate sees abstract coverpoint values. The default is one satisfying value tuple. `matches N` requires at least `N` distinct value tuples, while `matches ($)` requires all of them. A selected bin tuple retains its original sampling predicates. Use `iff` for a runtime sample guard. The two-state profile accepts positive constant counts up to 4096. If the symbolic query exceeds its limits, elaboration reports the filter and rejects it. [IEEE 1800-2017 §19.6.1.2](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=575)

```systemverilog
transactions: cross op, response {
  bins adjacent = transactions with (int'(op) + 1 == int'(response));
  bins fixed_read = binsof(op.read) with (op == 0) matches ($);
}
```

Có thể cung cấp trực tiếp tập value tuple bằng assignment pattern. Thứ tự các giá trị trong tuple phải theo thứ tự coverpoint của cross, hoặc dùng tên coverpoint cho từng trường. Tool đếm các tuple phân biệt sau khi chuyển kiểu theo coverpoint. `matches ($)` yêu cầu danh sách chứa mọi tổ hợp giá trị trong từng bin tuple được chọn.

A cross set can use a literal queue of constant tuples. Provide positional values in cross declaration order, or name each field after its coverpoint. The tool counts distinct tuples after converting the fields to their coverpoint types. The literal may contain up to 1024 entries. The empty queue `{}` selects no bins. Queue-building functions and runtime queue expressions remain outside this static profile. [IEEE 1800-2017 §19.6.1.3–19.6.1.4](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=577)

```systemverilog
transactions: cross op, response {
  bins selected_pairs = '{ '{0, 1}, '{response: 3, op: 2} };
  ignore_bins reserved_pair = '{ '{3, 0} };
}
```

By default, tuples unclaimed by named declarations remain as individual targets. Set `option.cross_retain_auto_bins = 0;` inside a cross with named bins to suppress the remaining automatic tuples. A cross with no named bin declarations still creates automatic tuples. [IEEE 1800-2023 coverage option](https://standards.ieee.org/ieee/1800/7743/)

**Tuple trong witness / Witness tuple.** Khi `coverage` hoặc `prove` tìm được witness cho một cross bin, trường `cross_witness` trong JSON chỉ đến tệp `cross-witness.json` trong bundle. Tệp ghi các coverpoint theo thứ tự khai báo của cross, mẫu kết thúc và tất cả tuple bin khớp tại mẫu đó. `--verify-bundle` đọc lại mã nguồn của bundle và tính lại danh sách tuple từ trace đã replay.

When `coverage` or `prove` saves a cross witness bundle, the `cross_witness` field links to `cross-witness.json`. The file records the coverpoints in cross declaration order, the witness sample, and every selected tuple of bins that matches at that sample. This works with canonical and shared bounded model checking and with Property Directed Reachability (PDR) hits. The bundle verifier regenerates the cross selection from the source snapshot and compares the recorded tuples with the replayed trace.

#### Điểm coverage từ waveform mô phỏng / Simulation waveform coverage

Dùng `coverage-sim` để đếm hit trong Value Change Dump (VCD) số từ trình mô phỏng. Với mỗi cạnh lên, công cụ đọc giá trị đã ổn định trước timestamp của cạnh. `--scope` chọn đường dẫn DUT trong VCD, mặc định là tên module top. VCD cần chứa clock và các tín hiệu trạng thái hoặc đầu vào được bin sử dụng. Tín hiệu tổ hợp chưa dump có thể được tính từ các tín hiệu đã ghi.

```powershell
& $q3a coverage-sim .\project.q3a .\simulation.vcd --scope tb.dut
```

The JSON report has metric `SIMULATION_TRACE_COVERAGE`, a waveform SHA-256 digest, the sample count, and per-bin hit counts for each instance. `option.at_least` sets a positive hit threshold at group, coverpoint or cross scope. A point or cross can override the group's default. A group weight controls its contribution to `instance_weighted_percent`. Point and cross weights control their contributions to the enclosing instance. The `per_instance` declaration is reported alongside each instance, and the trace report always shows each instance separately. Excluded and illegal bins stay outside the score denominator. An empty scoring denominator produces JSON `null`. Illegal occurrences produce exit `1`. [IEEE 1800-2017 §19.7 and §19.11](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=587)

`option.goal` đặt mục tiêu từ 0 đến 100 cho covergroup, coverpoint hoặc cross. Mặc định là 100 ở mỗi cấp. `coverage-sim` báo `goal_percent` và `goal_met` mà giữ nguyên điểm thực đo. Nếu mẫu số trống, `goal_met` là `null`. Bật `option.detect_overlap = 1` ở covergroup hoặc coverpoint để báo các cặp bin giá trị hoặc chuỗi hữu hạn có khai báo chồng lấn. Coverpoint có thể ghi đè tùy chọn của nhóm.

Set `option.goal` from 0 to 100 on a covergroup, coverpoint, or cross. Each scope defaults to 100. `coverage-sim` reports `goal_percent` and `goal_met` alongside the measured score. An empty scoring denominator produces `null` for `goal_met`. Set `option.detect_overlap = 1` on a group or point to diagnose overlapping ordinary bin declarations. The point can override the group setting. For transitions, the diagnostic compares finite paths of equal length, step by step. Both coverage commands show the pairs and source locations. Overlap warnings leave hit counts, scores and formal verdicts unchanged. [IEEE 1800-2017 §19.7](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=580)

This mode supports continuously dumped digital VCD for static two-state and Event Mask synthesis covergroups. A missing or unknown sampled value fails the run, as do ambiguous transitions on the clock or a dump pause. The trace must have stable data between timestamps because a VCD timestamp cannot distinguish simulator scheduling regions. Formal `coverage` still reports witnessed reachability and proofs separately. Simulation coverage uses observed trace values and the coverage predicates.

Với Event Mask, `clock_samples` ghi số cạnh lên của từng miền, còn `samples` ghi số timestamp có ít nhất một cạnh. Các miền có cạnh cùng timestamp đọc cùng dữ liệu trước timestamp đó. Lịch sử transition bin chỉ cập nhật ở miền sở hữu và khi coverpoint được lấy mẫu theo `iff`. Cần khai báo và dump mọi clock dùng cho covergroup. Miền có clock được dump nhưng không có cạnh lên báo 0 mẫu. Dùng VCD từ mô phỏng với các tín hiệu clock gốc.

For Event Mask, `clock_samples` counts rising edges by domain. The top-level `samples` counts distinct timestamps containing a rising edge. Coincident domains share the same pre-timestamp input values. Transition history advances only on its own clock and eligible `iff` samples. Dump every covergroup clock. A dumped clock that stays inactive reports zero samples. The scorer uses the simulator's signal levels and cannot recover event-region ordering that VCD does not record. [IEEE 1800-2017 §19.3](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=556)

Với VCD tạo bằng `dev-export-event-vcd`, thêm `--event-vcd` để chấm các frame trực tiếp theo mặt nạ của từng miền. Báo cáo ghi riêng số frame toàn cục và số mẫu của mỗi miền. Kết quả mô tả độ bao phủ trên trace hữu hạn. Dùng `dev-verify-events` khi cần xác minh bằng chứng formal từ mã nguồn.

For a VCD produced by `dev-export-event-vcd`, add `--event-vcd` to score the recorded values at each domain's event-mask samples. The report gives global frames and per-domain samples separately and labels the result `EVENT_WITNESS_TRACE_COVERAGE`. It measures the supplied finite trace. Use `dev-verify-events` for source-backed verification of the original evidence.

```powershell
& $q3a coverage-sim .\project.q3a .\event-witness.vcd --event-vcd
```

#### Điểm theo covergroup type / Covergroup type scores

`coverage-sim` báo cả điểm của từng instance và của từng covergroup type. Khi `type_option.merge_instances = 1`, công cụ gộp bin theo tên trong cùng coverpoint hoặc cross rồi cộng hit. Ngưỡng của type lấy giá trị `option.at_least` cao nhất trong các instance của mục đó. `type_option.weight` và `type_option.goal` áp dụng cho điểm theo type. Mặc định `merge_instances = 0`, điểm type là trung bình có trọng số của các instance.

The `types` array reports each covergroup type. With `type_option.merge_instances = 1`, the tool adds hit counts for matching bin names within each coverpoint or cross. A merged bin reaches coverage at the greatest `option.at_least` of that item across the type's instances. Merged items contribute to the type score using `type_option.weight`. With merging disabled, the tool uses the instance scores and their `option.weight` values. The project-level `type_weighted_percent` uses covergroup type weights. Existing `instances` and `instance_weighted_percent` report instance results. [IEEE 1800-2017 §19.7 and §19.11.3](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=590)

Hàm khởi tạo tĩnh `new(...)` nhận đối số hằng theo vị trí và giá trị mặc định ở cuối danh sách. Tham số `int`, `logic` hoặc `bit` được truyền theo giá trị. Đối số có thể điều khiển tùy chọn instance, tập giá trị bin hoặc điều kiện lấy mẫu. Tùy chọn type dùng hằng của module. Lệnh formal `coverage` vẫn báo kết quả theo từng instance.

Static `new(...)` accepts positional constant arguments and trailing defaults for by-value `int`, `logic` or `bit` constructor inputs. Use arguments to set instance options, bin definitions or sample guards. Type options use module constants. Formal `coverage` still reports the reachability of each instance target.

```systemverilog
covergroup packet_coverage(input logic port_id, input int minimum_hits = 2) @(posedge clk);
    type_option.merge_instances = 1;
    option.at_least = minimum_hits;
    opcode: coverpoint command iff (port_select == port_id);
endgroup
packet_coverage port0 = new (0);
packet_coverage port1 = new (1, 3);
```

The current subset supports packed integral coverpoint values up to 63 bits, transition paths of 2 to 64 qualified samples, and at most 4096 expanded symbolic paths per transition bin and 4096 eligible tuples per cross. Positive bounded consecutive repetition is supported. Goto and nonconsecutive repetition, transition-bin arrays, computed cross queue expressions, constructor reference arguments, procedural type options, and class-based or procedural instantiation are outside this subset.

Dùng `bins other = default iff (enable)` để quan sát giá trị nằm ngoài các bin giá trị đã khai báo. Bin thường vẫn giữ tập giá trị của nó khi điều kiện `iff` tắt. `coverage` báo khả năng đạt tới bin mặc định, còn `coverage-sim` báo số lần gặp giá trị đó. Bin mặc định không góp vào mẫu số hoặc tạo cross tuple. Dùng `illegal_bins other = default` khi giá trị ngoài danh sách cần được báo là vi phạm. Mỗi coverpoint hỗ trợ một bin giá trị mặc định.

Use `bins other = default iff (enable)` to observe values outside the explicitly defined value bins. An explicit bin keeps its assigned values while its `iff` guard is false. `coverage` reports the fallback target's reachability, while `coverage-sim` reports its sample count. Default bins are excluded from coverage scores and cross tuples. Use `illegal_bins other = default` to flag unclassified values as violations. Each coverpoint supports one scalar value default. [IEEE 1800-2017 §19.5](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=562)

Dùng `bins other_transition = default sequence` để quan sát các bước chuyển chưa được phân loại. Từ mẫu hợp lệ thứ hai, bin này ghi nhận những mẫu không hoàn tất chuỗi hữu hạn đã khai báo và không tiếp tục chuỗi nào bắt đầu trước đó. Điều kiện `iff` của coverpoint quyết định mẫu nào đi vào lịch sử. Có thể khai báo một bin mặc định cho giá trị và một bin mặc định cho chuỗi trên cùng coverpoint. Dùng `illegal_bins unexpected = default sequence` khi bước chuyển chưa phân loại cần được báo là vi phạm.

Use `bins other_transition = default sequence` to observe unclassified transitions. Starting with the second qualified sample, this bin can hit if no explicit finite transition completes and no earlier attempt remains active. A coverpoint's `iff` determines which samples advance the history. A coverpoint may declare one default value bin and one default sequence bin. Both stay outside coverage scores and cross tuples. Use `illegal_bins unexpected = default sequence` to flag an unclassified transition as a violation. [IEEE 1800-2017 §19.5.2](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=567)

Coverpoint dạng `p: coverpoint data;` tự sinh bin. Với kiểu số nguyên packed, `option.auto_bin_max` mặc định là 64 và có thể đặt ở covergroup hoặc coverpoint. Coverpoint ưu tiên giá trị khai báo riêng. Nếu miền giá trị không chia hết, bin cuối nhận phần dư. Với enum, mỗi hằng khai báo có một bin. Các bin tự sinh dùng được với cross và cả hai lệnh `coverage`, `coverage-sim`.

A declaration such as `p: coverpoint data;` creates automatic bins. For packed integral coverpoints, `option.auto_bin_max` defaults to 64 and accepts 1–4096. Set it on the covergroup or override it on a coverpoint. The last range receives any remainder. Enum coverpoints get one bin per named enumerator independently of this option. Explicit normal or default bins suppress automatic generation. Explicit ignored and illegal values are removed from automatic bins, and empty bins do not contribute to the score or to crosses. Reports retain names such as `auto[0:1]`. Bundle paths encode the colon as `%3A` for platform compatibility. [IEEE 1800-2017 §19.5.3](https://rfsoc.mit.edu/6S965/_static/F25/documentation/1800-2017.pdf#page=568)

## 7. Tùy chọn của `--sat-dimacs`

| Tùy chọn | Ý nghĩa |
|---|---|
| `--decision-limit N` | Giới hạn số nhánh quyết định. `0` nghĩa là không giới hạn. |
| `--propagation-limit N` | Giới hạn số phép propagation. `0` nghĩa là không giới hạn. |
| `--assume LIT` | Thêm một literal tạm thời làm assumption cho lần giải hiện tại. Dùng nhiều lần nếu cần. Literal dương yêu cầu biến đúng; literal âm yêu cầu biến sai; `0` không hợp lệ. |

Ví dụ:

```powershell
& $q3a --sat-dimacs .\example.cnf --decision-limit 100000 --propagation-limit 2000000
& $q3a --sat-dimacs .\example.cnf --assume 1 --assume -2
```

Assumptions chỉ có hiệu lực trong một lần gọi. Solver chưa giữ learned clause hoặc trạng thái tìm kiếm giữa các lần gọi.

Định dạng DIMACS được chấp nhận:

- Header `p cnf <variable_count> <clause_count>`.
- Literal là số nguyên có dấu, kết thúc mỗi clause bằng `0`.
- Clause có thể trải qua nhiều dòng; dòng comment bắt đầu bằng `c`.
- Số biến/literal và số clause phải khớp header; literal phải nằm trong phạm vi khai báo.

## 8. Output và exit code

Các lệnh ghi kết quả thông thường ra standard output và diagnostic ra standard error. Dùng `q3aformal-sourcecheck.exe --help` để tra các lệnh sản phẩm và `q3aformal-sourcecheck.exe --version` để lấy JSON gồm mã build, bộ biên dịch, cờ build và định danh bộ kiểm tra DRAT. `version` lấy từ tag đúng tại commit khi có, hoặc là `development`. `source_commit` ghi commit lúc build và `source_dirty` cho biết checkout có thay đổi nguồn hay không. Khi build từ bản lưu mã nguồn không có Git, hai trường nguồn có thể là `null`.

The `--version` command also reports `version`, `source_commit`, and `source_dirty`. The version comes from an exact checkout tag when available and otherwise reads `development`. The source fields identify the build checkout and whether it contained source changes. They can be `null` for a build from an exported source archive.

In current source builds, the `--version` JSON field `proof_artifact_schema` reports the standalone Deletion Resolution Asymmetric Tautology (DRAT) record format. `pdr_invariant_schema` reports the current property-cone invariant format used by Property Directed Reachability (PDR). The formats have separate version numbers, currently 2 and 3 respectively.

Với bản build từ mã nguồn hiện tại, trong JSON của `--version`, `proof_artifact_schema` là phiên bản định dạng bản ghi DRAT độc lập, hiện là 2. `pdr_invariant_schema` là phiên bản định dạng invariant theo cone của PDR, hiện là 3.

Các lệnh sản phẩm `prove` và `prove-batch` dùng mã thoát ổn định:

| Exit code | Ý nghĩa |
|---:|---|
| `0` | Có kết luận hoặc witness đã được kiểm tra độc lập. |
| `1` | Chưa kết luận, hết thời gian/tài nguyên, bị hủy; với BMC không tìm thấy lỗi trong bound (`BOUNDED_PASS`) cũng là chưa kết luận unbounded. |
| `2` | Đầu vào, cú pháp, cấu hình hoặc feature ngoài profile không hợp lệ/không được hỗ trợ. Xem JSON `status` và `diagnostics` để phân biệt. |
| `3` | Lỗi engine, checker hoặc ghi evidence. |

Các lệnh kiểm tra dự án có chế độ JSON dùng cho CI. Thêm `--json` ở cuối lệnh để nhận một đối tượng có `status` và `exit_code`. Lỗi RTL giữ vị trí tệp, dòng và cột nếu có.

Project inspection supports a JSON mode for automation. Append `--json` to request one result with `status` and `exit_code`. RTL diagnostics carry a source file, line, and column when available.

```text
q3aformal-sourcecheck --parse-project project.q3a --json
q3aformal-sourcecheck --elaborate-project project.q3a --json
q3aformal-sourcecheck properties project.q3a --json
```

Các trạng thái thành công là `PARSED`, `ELABORATED` và `PROPERTIES`, với mã thoát `0`. CI dùng mã `2` để nhận biết lỗi đầu vào, rồi đọc `SETUP_ERROR`, `UNSUPPORTED` hoặc `ELABORATION_ERROR` để xác định nguyên nhân.

Successful inspection returns `PARSED`, `ELABORATED`, or `PROPERTIES` with exit code `0`. Exit code `2` identifies an input problem. Read `SETUP_ERROR`, `UNSUPPORTED`, or `ELABORATION_ERROR` to distinguish the cause.

Các lệnh legacy như `--parse-project`, `--elaborate-project`, `properties`, `--bmc` và `--prove-inductive` giữ mã thoát lịch sử riêng theo từng lệnh khi gọi theo cú pháp cũ. Ví dụ, lỗi parse từ `--parse-project`/`--elaborate-project` có thể trả `1`, trong khi lỗi `properties` trả `2`. Không dùng các mã legacy để suy ra trạng thái của `prove`; với CI, ưu tiên `prove` và đọc cả `status` lẫn `exit_code` trong JSON. `BOUNDED_PASS` trả `1` có chủ đích vì chỉ loại trừ lỗi trong bound, không phải proof không giới hạn.

Trường JSON `status` chi tiết hơn mã thoát và có thể là trạng thái theo operation/engine, gồm `BOUNDED_FAIL`, `BOUNDED_COVER_MISS`, `INCONSISTENT_MODEL_OR_ASSUMPTIONS`, `NOT_<k>_INDUCTIVE`, `ACTIVATION_REACHED` và `ACTIVATION_UNREACHABLE`. Các trạng thái activation mô tả khả năng kích hoạt property, không thay cho kết quả an toàn của property. Đọc cùng `properties[]`, `certificate`, `bundle_dir` và phạm vi/bound trước khi phân loại kết quả.

## 9. Giới hạn cần biết

- Q3AFormal chứng minh được thuộc tính RTL xuyên suốt từ mã nguồn đến chứng chỉ DRAT trong phạm vi một clock và mô hình hai giá trị đã công bố. [Phạm vi Phase 1](specs/003-phase1-block-mvp/plan.md#supported-phase-1-language-profile).
- Parser, elaborator và lowerer chỉ hỗ trợ các subset được mô tả trong [conformance matrix](prototype/corpus/conformance-matrix.csv) và [lowering guide](prototype/source/lowering/README.md). `logic`/`bit` declarations không khởi tạo trong active scoped static generate blocks có hỗ trợ tập trung ở SM-036; generated local parameters, declaration initializers, declarations ngoài scoped generate blocks, dynamic/indexed child output selects và expression-valued output actuals chưa được hỗ trợ. Constant direction-matched child output part-selects có exact width và complete parent-bus coverage được hỗ trợ: SM-037 kiểm tra output tuần tự, SM-038 kiểm tra output tổ hợp qua hierarchy trực tiếp và qua wrapper.
- Transition CNF chỉ bao gồm các phương trình của T-IR đã lower thành công; BMC hỗ trợ scalar properties, standalone linear sequence assertions, linear implication automata và bounded scalar/sequence/implication cover goals. Có thể dùng phép lặp liên tiếp với số lần dương hoặc khoảng dương trên chuỗi nhiều bước thuộc profile, ví dụ `(a ##1 b)[*2:3]`. Từng engine áp dụng giới hạn mở rộng chuỗi riêng. Replay độc lập chỉ bao phủ cùng expression/property subset; đây chưa phải implementation đầy đủ semantics SVA.
- T-IR bit-blaster có giới hạn packed width nội bộ 8.192 bit trong operator subset tại [SAT core README](prototype/source/sat/README.md). Giới hạn kích thước nội bộ không bảo đảm mọi RTL expression có độ rộng đó đều được hỗ trợ. Với các toán tử đã triển khai, toán hạng khác độ rộng được mở rộng đến độ rộng kết quả; chỉ sign-extend khi cả hai toán hạng signed, ngược lại zero-extend. Đây là hỗ trợ có giới hạn, chưa phải tuân thủ đầy đủ quy tắc sizing của IEEE 1800.
- Hằng 64 bit không dấu giữ nguyên toàn bộ mẫu bit khi xuất mô hình, giải bài toán và phát lại phản ví dụ. Mô hình JSON ghi giá trị theo dấu của khai báo, nên `64'hffff_ffff_ffff_ffff` được ghi là `18446744073709551615` khi không dấu và `-1` khi có dấu.
- BMC dùng lại một tập giới hạn các mệnh đề SAT đã học từ truy vấn khả thi khi thêm mục tiêu thuộc tính. Bộ giải dựng lại watch và trail cho từng lượt. PDR có thể tự tìm invariant và kiểm tra ba nghĩa vụ DRAT trong phạm vi SVA hữu hạn. Cam kết bao phủ toàn bộ RTL/SVA cần thêm bằng chứng. K-induction lưu proof log từ CDCL và xác nhận bằng DRAT checker độc lập; phạm vi induction hiện có scalar predicates, same-sample sequences, standalone scalar assertion sequence và assertion implication sequence với fixed delay, finite bounded delay range, cùng positive bounded repetition. Assumptions được hỗ trợ với finite bounded delay range tại complete proof-window starts; Khoảng trễ vô hạn nằm ngoài phạm vi hiện tại. DRAT checker kiểm tra các nghĩa vụ CNF được tạo cho mô hình RTL/SVA đã hỗ trợ. VCD chỉ biểu diễn bounded T-IR sample frames; replay hiện có chỉ kiểm tra bounded scalar, linear implication và scalar/sequence/nonvacuous implication-cover subset; full vacuity coverage counters are not represented.
- Không diễn giải `Q3A_SYNTAX_OK`, `Q3A_ELABORATED`, JSON T-IR hợp lệ hoặc `SAT` của file DIMACS riêng lẻ thành bằng chứng thiết kế RTL đúng.

## 10. Tài liệu liên quan

- [Release R18 Preview (mới nhất)](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18-preview)
- [README của repo](../README.md)
- [Product specification / Đặc tả sản phẩm](docs/Q3AFORMAL_SPECIFICATION.md)
- [Review and optimization record / Hồ sơ review và tối ưu](docs/Q3AFORMAL_REVIEW_AND_OPTIMIZATION.md)
- [Hướng dẫn build Linux](docs/linux.md)
- [Source manager, manifest và build](prototype/source/source_manager/README.md)
- [Frontend subset](prototype/source/frontend/README.md)
- [Lowering và T-IR](prototype/source/lowering/README.md)
- [SAT core và bit-blaster](prototype/source/sat/README.md)
- [CNF proof artifact prototype](prototype/checker/README.md)
- [Versioned run bundles and reopen/revalidation](prototype/source/bundle/README.md)
- [T019 proof artifact progress](prototype/corpus/results/t019-drat-artifact-progress.md)
- [Phase 0 model contract](docs/phase0/model-contract.md)
