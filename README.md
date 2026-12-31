<p align="center">
  <img src="q3aformal/docs/images/q3aformal-logo-vlsit.png" alt="Q3AFORMAL logo" width="560">
</p>

<h1 align="center">Q3AFORMAL</h1>

<h3 align="center">Formal verification for SystemVerilog ASIC designs</h3>

<p align="center">
  Kiểm chứng hình thức cho thiết kế ASIC viết bằng SystemVerilog
</p>

---

Q3AFORMAL verifies application-specific integrated circuit (ASIC) register-transfer level (RTL) designs written in SystemVerilog. It checks properties from the supported SystemVerilog Assertions (SVA) profiles, produces independently checkable proofs, and replays counterexamples and cover witnesses from source.

Q3AFORMAL là công cụ formal verification cho thiết kế RTL ASIC viết bằng SystemVerilog. Tool kiểm tra các thuộc tính SystemVerilog Assertions (SVA) trong profile được hỗ trợ, tạo chứng minh có thể kiểm tra độc lập, và phát lại counterexample/cover witness từ source.

| | |
| --- | --- |
| **Authors / Tác giả** | Nguyễn Đắc Tâm và Nguyễn Quân |
| **Latest release / Bản mới nhất** | [**R18.8**](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18.8) |
| **Platforms / Nền tảng** | [Windows, Ubuntu, macOS](#platforms-and-downloads--nền-tảng-và-gói-tải) |
| **License / Giấy phép** | [Apache License 2.0](LICENSE) |

## Contents / Mục lục

1. [Native Windows GUI / Giao diện Windows](#native-windows-gui--giao-diện-windows)
2. [Version and documentation / Phiên bản và tài liệu](#version-and-documentation--phiên-bản-và-tài-liệu)
3. [Platforms and downloads / Nền tảng và gói tải](#platforms-and-downloads--nền-tảng-và-gói-tải)
4. [Capabilities / Chức năng](#capabilities--chức-năng)
5. [Install / Cài đặt](#install--cài-đặt) · [Quick start / Chạy thử nhanh](#quick-start--chạy-thử-nhanh)
6. [AXI2TLUL example / Ví dụ AXI2TLUL](#axi2tlul-bridge-example--ví-dụ-bridge-axi2tlul)
7. [Repository layout / Cấu trúc repository](#repository-layout--cấu-trúc-repository)
8. [Release qualification / Nghiệm thu bản phát hành](#release-qualification--nghiệm-thu-bản-phát-hành)

[User Guide / Hướng dẫn sử dụng](q3aformal/USER_GUIDE.md)

---

## Native Windows GUI / Giao diện Windows

<p align="center">
  <img src="q3aformal/docs/images/native-debug-gui-vlsit.png" alt="Q3AFORMAL native Windows debugger showing the purple toolbar, expanded project tree, startup-reset waveform and linked RTL source">
</p>

<p align="center"><em>
  The current Windows source build displaying a startup-reset counterexample at transition 8. / Bản Windows build từ mã nguồn hiện tại đang hiển thị phản ví dụ startup reset tại transition 8.
</em></p>

Run `q3aformal-sourcecheck.exe gui` to start the debugger. Select **Open bundle** to load a verified witness, or **Project folder** to browse project files in a read-only preview. The toolbar has two rows of eight controls. Drag the dividers to resize the panels and use `F11` for full screen.

Chạy `q3aformal-sourcecheck.exe gui` để mở GUI. Chọn **Open bundle** để nạp witness đã xác minh, hoặc **Project folder** để duyệt và xem tệp ở chế độ chỉ đọc. Thanh công cụ có hai hàng, mỗi hàng tám nút. Kéo vạch chia để đổi kích thước các khung và nhấn `F11` để mở toàn màn hình. [Hướng dẫn debug / Debug instructions](q3aformal/USER_GUIDE.md#mở-giao-diện-debug-native)

## Version and documentation / Phiên bản và tài liệu

**R18.8** is the current stable release for Windows x64, Ubuntu 24.04 x86-64 and macOS 15 on Apple silicon and Intel. / **R18.8** là bản ổn định mới nhất cho Windows x64, Ubuntu 24.04 x86-64 và macOS 15 trên Apple silicon và Intel.

| Version / Phiên bản | Status / Trạng thái |
| --- | --- |
| [**R18.8**](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18.8) | **Current stable release. / Bản ổn định mới nhất.** |
| [R18.7](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18.7) | Earlier stable release. / Bản ổn định trước đó. |
| [R18.6](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18.6) | Earlier stable release. / Bản ổn định trước đó. |
| [R18.5](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18.5) | Earlier stable release. / Bản ổn định trước đó. |
| [R18.4](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18.4) | Earlier stable release. / Bản ổn định trước đó. |
| [R18.3](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18.3) | Earlier stable release. / Bản ổn định trước đó. |
| [R18.2](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18.2) | Earlier stable release. / Bản ổn định trước đó. |
| [R18.1](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18.1) | Earlier stable release. / Bản ổn định trước đó. |
| [R18 Preview](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18-preview) | Earlier preview, including a macOS Apple silicon archive. / Bản preview trước đó, có gói macOS Apple silicon. |
| [R17 Preview](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r17-preview) | Older release. Its package README names example files that are missing from the package. / Bản cũ. README trong gói nhắc tới các tệp ví dụ không có trong gói. |
| [R16](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r16) | Older Windows release with the same missing examples. Kept for its qualification record. / Bản Windows cũ, cũng thiếu các tệp ví dụ. Giữ lại làm hồ sơ nghiệm thu. |

Labels such as **R151** in the User Guide and review records name internal source builds. They are separate from the release numbers above and have no download. / Các nhãn như **R151** trong User Guide và hồ sơ review là tên bản build nội bộ. Chúng tách biệt với số phiên bản phát hành ở trên và không có gói tải. [R151 build provenance / Nguồn build R151](q3aformal/USER_GUIDE.md#r151-windows-source-provenance--nguồn-build-r151-trên-windows)

- **User Guide / Hướng dẫn sử dụng** covers installation, source builds, command options, proof and witness revalidation, waveform debugging, and result interpretation. / Hướng dẫn gồm cài đặt, build từ mã nguồn, tùy chọn lệnh, xác minh lại proof và witness, debug waveform và đọc kết quả. [User Guide / Hướng dẫn sử dụng](q3aformal/USER_GUIDE.md)

### R18.8 · Windows regression in GitHub Actions / Hồi quy Windows trên GitHub Actions

**EN:** A clean checkout includes the historical test fixtures. GitHub Actions installs UCRT64 GCC and runs all 120 Windows suites.

**VI:** Bản clone sạch có sẵn dữ liệu kiểm thử lịch sử. GitHub Actions cài GCC UCRT64 và chạy đủ 120 bộ kiểm thử Windows.

### R18.7 · Compound indices in `$bits()` / Biểu thức chỉ số phức hợp trong `$bits()`

**EN:** Both Q3A-EVENT-MASK-R18 and Q3A-P0-R0.10 accept `$bits(w_arr[idx - 1])` and `$bits(w_arr[1 + 0])`. For a fixed-size unpacked array, both queries return the declared element width without evaluating the index value.

**VI:** Cả Q3A-EVENT-MASK-R18 và Q3A-P0-R0.10 đều hỗ trợ `$bits(w_arr[idx - 1])` và `$bits(w_arr[1 + 0])`. Với mảng unpacked có kích thước cố định, cả hai biểu thức trả về độ rộng đã khai báo của phần tử mà không cần tính giá trị chỉ số.

### R18.6 · Fixed unpacked arrays / Mảng unpacked có kích thước cố định

**EN:** `$bits()` now returns the total width of an unpacked array or the width of the dimensions left after indexing. For `logic [4:0] matrix [3:2][0:2]`, `$bits(matrix)` returns 30, `$bits(matrix[2])` returns 15 and `$bits(matrix[2][1])` returns 5.

**VI:** `$bits()` tính tổng độ rộng của mảng unpacked hoặc độ rộng của các chiều còn lại sau khi chọn chỉ số. Với `logic [4:0] matrix [3:2][0:2]`, `$bits(matrix)` trả về 30, `$bits(matrix[2])` trả về 15 và `$bits(matrix[2][1])` trả về 5.

[Permanent regression for report 3012 / Hồi quy thường trực cho báo cáo 3012](q3aformal/prototype/tests/report_3012.py)

### R18.5 · Report 3012 / Báo cáo 3012

**EN:** Event Mask now uses the declared element type to evaluate `$bits(words[idx])` for unpacked arrays. For example, if `words` is declared as `logic [4:0] words [0:3]`, the expression returns 5. Width casts using a loop index or a `genvar` now elaborate correctly. [Fix and regression test](https://github.com/nguyenquanicd/Q3AFORMAL/commit/39faf3a107745426fc1d46b7638654a7ed9051f7)

**VI:** Event Mask dùng kiểu dữ liệu đã khai báo của phần tử mảng unpacked để tính `$bits(words[idx])`. Ví dụ, với khai báo `logic [4:0] words [0:3]`, biểu thức trả về 5. Công cụ đã xử lý đúng phép ép độ rộng dùng chỉ số vòng lặp hoặc `genvar` khi elaboration. [Bản sửa và kiểm thử hồi quy](https://github.com/nguyenquanicd/Q3AFORMAL/commit/39faf3a107745426fc1d46b7638654a7ed9051f7)

### R18.4 Event Mask reset and clock mux fixes / Bản sửa reset và clock mux trong R18.4

One-bit asynchronous resets can use input-only muxes and Boolean expressions that combine inputs with bits from one clocked register. The model handles reset assertions both before and after the clocked update. A derived clock mux can select an inverted clock input. Edges come from consecutive settled digital levels, including edges caused by changing the mux select. [Supported reset and clock forms](q3aformal/USER_GUIDE.md)

Reset bất đồng bộ một bit hỗ trợ mux dùng đầu vào và biểu thức Boolean kết hợp đầu vào với các bit của một thanh ghi cập nhật theo clock. Mô hình xử lý cạnh kích hoạt reset cả trước và sau lần cập nhật theo clock. Mux clock dẫn xuất có thể chọn đầu vào clock bị đảo. Công cụ xác định cạnh từ các mức số đã ổn định liên tiếp, kể cả khi đổi tín hiệu chọn mux. [Hướng dẫn sử dụng](q3aformal/USER_GUIDE.md)

### R18.3 and report 2412 issue #4 / R18.3 và issue #4 của báo cáo 2412

In bounded model checking (BMC) and event k-induction, the Event Mask profile now uses exact symbolic addresses for supported top-level two-state RAMs larger than 32,768 bits per array. The model uses unconstrained initial contents and clocked writes to whole elements. Reads at the same valid address see the latest prior enabled write, or the same initial word if no write has occurred. The four-step read-after-write reproducer now completes in both one-shot and incremental BMC. The regression also covers signed address ranges, write priority and replay of out-of-range reads.

Trong BMC và event k-induction, profile Event Mask dùng địa chỉ tượng trưng để mô hình hóa chính xác RAM hai trạng thái được hỗ trợ ở mô-đun top, với mỗi mảng lớn hơn 32.768 bit. Mô hình dùng nội dung ban đầu không ràng buộc và ghi nguyên phần tử theo clock. Các lần đọc cùng địa chỉ hợp lệ nhận dữ liệu từ lần ghi hợp lệ gần nhất trước đó, hoặc cùng một từ dữ liệu ban đầu nếu chưa có lần ghi nào. Ca đọc sau ghi 4 bước đã chạy xong ở cả hai chế độ BMC one-shot và incremental. Bộ hồi quy còn kiểm tra miền địa chỉ có dấu, thứ tự ưu tiên ghi và phát lại các lần đọc ngoài phạm vi.

## Platforms and downloads / Nền tảng và gói tải

| Platform / Hệ điều hành | Distribution / Gói | Waveform viewer / Xem waveform |
| --- | --- | --- |
| Windows x64 | [R18.8 Windows ZIP](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18.8/q3aformal-windows-x64.zip) | Native viewer or offline Hypertext Markup Language (HTML) / GUI native hoặc HTML ngoại tuyến |
| Ubuntu 24.04 x86-64 | [R18.8 Linux archive](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18.8/q3aformal-linux-x64.tar.gz) | Offline HTML / HTML ngoại tuyến |
| macOS 15, Apple silicon (arm64) | [R18.8 macOS Apple silicon archive](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18.8/q3aformal-macos-arm64.tar.gz) | Offline HTML / HTML ngoại tuyến |
| macOS 15, Intel (x86-64) | [R18.8 macOS Intel archive](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18.8/q3aformal-macos-x64.tar.gz) | Offline HTML / HTML ngoại tuyến |

[R18.8 release page / Trang phát hành R18.8](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18.8) · [Specification](q3aformal/docs/Q3AFORMAL_SPECIFICATION.md) · [User Guide / Hướng dẫn sử dụng (English and Vietnamese)](q3aformal/USER_GUIDE.md) · [Review and optimization record / Hồ sơ review và tối ưu](q3aformal/docs/Q3AFORMAL_REVIEW_AND_OPTIMIZATION.md)

R18.2 includes the Event Mask profile with incremental bounded model checking (BMC), event k-induction, Property Directed Reachability (PDR) and a portfolio that shares one timeout across these engines. A saved PDR invariant is revalidated against the current model before it can be reused. Register declaration initializers such as `cnt = '0` are supported in the top module and submodules.

R18.2 có profile Event Mask với BMC incremental, event k-induction, PDR và chế độ portfolio dùng chung một giới hạn thời gian. Tool kiểm tra lại bất biến PDR đã lưu trên mô hình hiện tại trước khi tái sử dụng. Có thể khởi tạo thanh ghi tại khai báo, chẳng hạn `cnt = '0`, trong module trên cùng và module con.

R18.2 also adds selects on concatenations and function results, clock muxes, async set/reset, and optional memory abstraction for safety proofs on large RAMs. Project inspection accepts Event Mask manifests. / R18.2 bổ sung chọn bit trên phép nối và kết quả hàm, clock mux, async set/reset và trừu tượng hóa tùy chọn cho chứng minh an toàn trên RAM lớn. Các lệnh kiểm tra dự án hỗ trợ manifest Event Mask.

### macOS source compatibility / Tương thích mã nguồn trên macOS

Q3AFORMAL targets macOS 15 on Apple silicon and Intel. It builds command-line proof and replay tools and exports offline HTML waveforms. Build for one architecture per archive. CPack names the archive from the CMake target architecture, and the installer selects it using the architecture of the running Python process. The [macOS workflow](https://github.com/nguyenquanicd/Q3AFORMAL/actions/workflows/macos-cli.yml) builds and tests both architectures. [macOS build and installation guide](q3aformal/docs/macos.md)

Q3AFORMAL hỗ trợ build cho macOS 15 trên Apple silicon và Intel. Bản build cung cấp công cụ dòng lệnh để chứng minh và phát lại, đồng thời xuất waveform HTML ngoại tuyến. Mỗi gói dành cho một kiến trúc. CPack đặt tên gói theo kiến trúc đích của CMake, còn trình cài đặt chọn gói theo kiến trúc của tiến trình Python. [Workflow macOS](https://github.com/nguyenquanicd/Q3AFORMAL/actions/workflows/macos-cli.yml) build và kiểm thử cả hai kiến trúc. [Hướng dẫn build và cài đặt macOS](q3aformal/docs/macos.md)

### Package size and host resources / Dung lượng gói và tài nguyên máy

R18.8 download sizes are 4.66 MiB for Windows x64, 3.62 MiB for Ubuntu x86-64, 3.39 MiB for macOS Intel and 3.27 MiB for macOS Apple silicon. / Dung lượng tải R18.8 là 4,66 MiB cho Windows x64, 3,62 MiB cho Ubuntu x86-64, 3,39 MiB cho macOS Intel và 3,27 MiB cho macOS Apple silicon.

The figures below describe the R18 Preview packages, the older R16 package and small qualification workloads. Proof memory depends on the elaborated design, property, proof depth and solver search; the small-run readings are examples, not a guaranteed memory ceiling or a minimum-RAM specification.

Bảng dùng số liệu các gói R18 Preview, gói R16 cũ và các bài nghiệm thu nhỏ. RAM thực tế phụ thuộc vào mô hình RTL sau elaboration, thuộc tính, độ sâu và quá trình tìm kiếm của bộ giải.

| Platform / Hệ điều hành | Download size / Kích thước tải | Installed files / Dung lượng cài | Archive + install kept / Giữ gói và bản cài | RAM evidence / Số đo RAM |
| --- | ---: | ---: | ---: | --- |
| Windows x64, R18 Preview | 4.85 MiB | 14.67 MiB | 19.52 MiB | No separate RAM benchmark / Chưa có benchmark RAM riêng |
| Windows x64, older R16 / bản R16 cũ | 2.92 MiB | 9.87 MiB | 12.79 MiB | 55.62 MiB maximum in the recorded R16 qualification / Đỉnh 55.62 MiB trong nghiệm thu R16 đã ghi nhận |
| Ubuntu 24.04 x86-64, R18 Preview | 3.25 MiB | 8.08 MiB | 11.33 MiB | Per-run readings are in the [R18 Linux verdict](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18-preview/linux-x86-64-verdict.json). / Số đo từng lượt nằm trong kết quả Linux của R18. |
| macOS 15, R18 Preview | arm64 2.90 MiB, x64 3.04 MiB | arm64 7.01 MiB, x64 7.69 MiB | arm64 9.91 MiB, x64 10.73 MiB | No RAM benchmark / Chưa có benchmark RAM |

The archive-plus-install figures are a storage floor for keeping both the downloaded package and installed files; they exclude generated evidence, source snapshots, witness bundles and waveforms. Q3AFORMAL has no single RAM minimum that applies to every RTL design. The executable package is small, but formal proof workloads can require much more memory than the bundled examples. For large blocks such as Secure Ibex, qualification runs have used a 4 GiB per-property search budget; this is a configured limit, not a claim that every run consumes 4 GiB. For larger proofs, run fewer properties concurrently and keep sufficient free memory for the model and proof search. The tool can report resource-limited outcomes when a configured budget is reached.

Dung lượng “tải gói + cài đặt” là mức sàn nếu giữ lại cả archive và thư mục đã cài; chưa tính chứng cứ, source snapshot, witness bundle và waveform. Q3AFORMAL không có một mức RAM tối thiểu áp dụng cho mọi thiết kế RTL. Gói thực thi nhỏ, nhưng các proof lớn có thể cần nhiều bộ nhớ hơn các ví dụ đi kèm. Qualification trên Secure Ibex từng dùng ngân sách tìm kiếm 4 GiB cho mỗi thuộc tính; đây là giới hạn cấu hình, không có nghĩa mỗi lượt dùng hết 4 GiB. Với proof lớn, hãy giảm số thuộc tính chạy song song và dành đủ RAM trống cho mô hình cùng quá trình tìm kiếm. Tool báo trạng thái giới hạn tài nguyên nếu chạm ngân sách đã cấu hình.

## Capabilities / Chức năng

| Area / Hạng mục | What the tool supports / Chức năng |
| --- | --- |
| Frontend | Versioned project manifests, ordered source files, include paths, macros, parameters, and property bindings within the published profiles. / Manifest dự án có phiên bản, thứ tự tệp nguồn, đường dẫn include, macro, tham số và gắn thuộc tính theo profile hỗ trợ. |
| Formal engines | Bounded Model Checking (BMC), cover search, k-induction, and Property Directed Reachability (PDR) with the built-in Boolean satisfiability (SAT) solver. / Kiểm tra mô hình hữu hạn (BMC), tìm cover, quy nạp k bước và PDR bằng bộ giải SAT tích hợp. |
| Proof and replay | Standalone Deletion Resolution Asymmetric Tautology (DRAT) checking, source-backed bundle revalidation, and checked counterexample and cover replay. / Kiểm tra DRAT bằng công cụ độc lập, xác minh lại bundle từ nguồn và phát lại phản ví dụ hoặc cover. |
| Subsystem verification | Proof composition, exact synchronous memories with read-old collision semantics, explicit multi-clock event masks, checkpointed batches, and sequential equivalence. / Chứng minh hợp thành, bộ nhớ đồng bộ đọc giá trị cũ khi trùng địa chỉ, mô hình sự kiện nhiều clock, batch có checkpoint và kiểm tra tương đương tuần tự. |
| Extended profiles | Four-state logic, finite temporal sequences, sampled-value functions, single-clock liveness with explicit fairness, parameter sweeps, and example Advanced eXtensible Interface 4 Lite (AXI4-Lite) checks. / Logic bốn trạng thái, chuỗi thời gian hữu hạn, hàm lấy mẫu, liveness một clock với điều kiện fairness tường minh, quét tham số và ví dụ AXI4-Lite. |
| Debug | Indexed traces, Value Change Dump (VCD) import and export, offline waveform viewing, and a native Windows viewer with source navigation and session persistence. / Trace có chỉ mục, nhập/xuất VCD, xem waveform ngoại tuyến và GUI native trên Windows có điều hướng mã nguồn, lưu phiên debug. |

A bounded pass applies to the checked bound. An unbounded proof requires a checked certificate under the recorded assumptions. Start with the [baseline profile](q3aformal/specs/003-phase1-block-mvp/plan.md#supported-phase-1-language-profile) and consult the [extended conformance matrix](q3aformal/specs/005-phase3-profile-expansion/conformance-matrix.md) for accepted syntax and limits. The opt-in two-state product profile `Q3A-P0-R0.10` adds packed multiplication, unary reductions, two-state `===`/`!==`, arithmetic right shift, and integral size casts while preserving exact-width port checks. The original `Q3A-P0-R0.9.1` profile remains available unchanged.

The product proof profile already qualifies packed `typedef`/`enum`/`struct`, package packed types, automatic functions/tasks, finite procedural `for`, and selected generic `always` forms; see the per-construct matrix. Development profiles add separate support for fixed/unpacked arrays, memory, asynchronous-reset event schedules, and four-state values, each through its own commands and limits. The opt-in profile also supports untagged packed unions with equal-width members within its packed selection and assignment rules. Interface and modport support remains outside this profile. [Conformance matrix](q3aformal/prototype/corpus/conformance-matrix.csv) · [Development frontend profile](q3aformal/prototype/source/frontend/README.md) · [SystemVerilog compatibility review and real-design results](q3aformal/docs/Q3AFORMAL_REVIEW_AND_OPTIMIZATION.md#systemverilog-compatibility-and-real-design-qualification)

Kết quả hữu hạn áp dụng đến độ sâu đã kiểm tra. Proof không giới hạn cần chứng chỉ đã xác minh với các giả định được ghi nhận. Profile sản phẩm hai trạng thái hỗ trợ các cấu trúc packed và một số phép toán, hàm hoặc tiến trình theo ma trận tương thích. Các profile phát triển có lệnh riêng cho bộ nhớ, reset bất đồng bộ và giá trị bốn trạng thái. [Ma trận tương thích](q3aformal/prototype/corpus/conformance-matrix.csv) · [Profile phát triển](q3aformal/prototype/source/frontend/README.md)

The Windows and Ubuntu development builds check Four-State replay and bounded exact-output properties for separate binary clocks, including the original 1,024 × 32 SRAM. Coincident read and write edges share the same pre-edge state. Finite assertions can use separate clock domains, with one fixed sampling clock per property. [User Guide](q3aformal/USER_GUIDE.md#phát-lại-nhiều-clock--explicit-clock-replay)

Bản phát triển Windows và Ubuntu hỗ trợ phát lại Four-State và kiểm tra hữu hạn giá trị đầu ra với các clock nhị phân độc lập, gồm SRAM gốc 1.024 × 32. Khi cạnh đọc và ghi trùng nhau, cả hai cùng dùng trạng thái trước cạnh. Các assertion hữu hạn có thể dùng các miền clock khác nhau, với một clock lấy mẫu cố định cho mỗi thuộc tính. [Hướng dẫn sử dụng](q3aformal/USER_GUIDE.md#phát-lại-nhiều-clock--explicit-clock-replay)

### Event Mask scan loops / Vòng lặp quét trong Event Mask

Event Mask now reuses the expansion budget charge for repeated terms in straight-line bitwise loops. Windows and Ubuntu 24.04 x86-64 source builds passed all seven issue 1312 fixtures, including the 64-slot scans with 8-bit and 32-bit words. The separate 128-request early-exit regression uses `option event_cnf compact-v6`. On Windows, the proof and all three independent certificate checks passed, and the final-slot cover witness replayed. All 12 selected Windows regressions passed. macOS builds use the same frontend source. The current macOS update is available as source for Apple silicon and Intel. [macOS build guide](q3aformal/docs/macos.md)

Event Mask tái sử dụng chi phí ngân sách mở rộng của các biểu thức lặp lại trong vòng lặp bitwise. Bản build Windows và Ubuntu 24.04 x86-64 đã đạt cả bảy ca issue 1312, gồm bộ quét 64 slot với từ dữ liệu 8 bit và 32 bit. Ca hồi quy riêng kiểm tra thoát sớm trên 128 yêu cầu dùng `option event_cnf compact-v6`. Trên Windows, chứng minh và cả ba lượt kiểm tra chứng chỉ độc lập đều đạt, đồng thời phát lại được cover ở slot cuối. Cả 12 ca hồi quy Windows được chọn đều đạt. macOS dùng chung mã nguồn frontend. Bản cập nhật macOS hiện ở dạng mã nguồn cho Apple silicon và Intel. [Hướng dẫn build macOS](q3aformal/docs/macos.md)

## Install / Cài đặt

1. Download the R18.8 archive for your platform from the table above, together with [install.py](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18.8/install.py) and [INSTALL_SHA256SUMS](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18.8/INSTALL_SHA256SUMS). Save all three files in the same directory. Use files from one release only.
2. On macOS, use Python 3 running natively on your Mac. The installer selects the archive for the architecture of the Python process. [macOS guide](q3aformal/docs/macos.md)
3. From the directory containing these files, run `python install.py` on Windows or `python3 install.py` on Ubuntu and macOS. On Windows, `py -3 install.py` works with the Python launcher. The installer chooses the archive for the current operating system and processor architecture, checks its SHA-256 checksum and extracts it.

The default installation directory is `%LOCALAPPDATA%\Q3AFORMAL` on Windows and `~/.local/opt/q3aformal` on Ubuntu and macOS. Use `--prefix PATH` to choose a new destination or `--assets-dir PATH` to locate the downloads elsewhere. For manual installation, verify the archive against `INSTALL_SHA256SUMS` and extract it to a writable directory. [Installation details](q3aformal/USER_GUIDE.md#3-cài-đặt-và-build)

**Tiếng Việt.** Tải gói R18.8 đúng nền tảng trong bảng trên cùng `install.py` và `INSTALL_SHA256SUMS` của R18.8, rồi đặt cả ba tệp trong một thư mục. Trên macOS, dùng Python 3 chạy native. Chạy `python install.py` trên Windows hoặc `python3 install.py` trên Ubuntu và macOS. Trình cài tự nhận hệ điều hành và kiến trúc, xác minh SHA-256 rồi giải nén.

Thư mục mặc định là `%LOCALAPPDATA%\Q3AFORMAL` trên Windows và `~/.local/opt/q3aformal` trên Ubuntu/macOS. Dùng `--prefix PATH` để đổi nơi cài hoặc `--assets-dir PATH` để chỉ định nơi tải gói. Khi cài thủ công, kiểm tra SHA-256 với `INSTALL_SHA256SUMS` trước khi giải nén. [Hướng dẫn cài đặt](q3aformal/USER_GUIDE.md#3-cài-đặt-và-build)

R16 and R17 are older releases kept for reference. To reproduce an earlier qualification, download every file from that release page into its own folder and use the installer from the same release. R16 has no installer, so check its ZIP against `SHA256SUMS` and extract it: [R16](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r16) · [R17 Preview](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r17-preview). The R16 and R17 packages do not include the four example projects used in their README. Use R18 to run those examples.

R16 và R17 là bản cũ, giữ lại để tham khảo. Để tái tạo kết quả nghiệm thu cũ, tải mọi tệp từ đúng trang phát hành đó vào một thư mục riêng và dùng trình cài của cùng bản. R16 không có trình cài, nên kiểm tra ZIP với `SHA256SUMS` rồi giải nén: [R16](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r16) · [R17 Preview](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r17-preview). Gói R16 và R17 thiếu bốn project ví dụ được nhắc trong README đi kèm. Dùng R18 để chạy các ví dụ đó.

**Verify Windows R18.8 / Xác minh Windows R18.8.** Run from the download folder and choose a fresh installation directory. / Chạy trong thư mục tải về và chọn một thư mục cài mới.

~~~powershell
$prefix = Join-Path $env:LOCALAPPDATA 'Q3AFORMAL-R18.8'
python install.py --prefix $prefix
$q3a = Join-Path $prefix 'prototype\bin\q3aformal-sourcecheck.exe'
& $q3a --version
& $q3a gui
~~~

Check that `version` is `r18.8` and that **Help → About Q3AFORMAL** lists **Nguyễn Đắc Tâm** and **Nguyễn Quân**. / Kiểm tra `version` là `r18.8` và **Help → About Q3AFORMAL** hiển thị **Nguyễn Đắc Tâm** và **Nguyễn Quân**.

## Quick start / Chạy thử nhanh

Use the default installation directory below, or substitute the path selected with `--prefix` or manual extraction. Choose new output directories when rerunning the examples. `prove` reports `PROVEN` for the safety property and `COVERED` for the cover example. `--verify-bundle` verifies the archived source and witness and reports `Q3A_BUNDLE_STATUS REVALIDATED`.

Dùng thư mục cài mặc định bên dưới hoặc đường dẫn đã chọn khi cài. Khi chạy lại, chọn thư mục đầu ra mới. Ca an toàn trả `PROVEN`, ca cover trả `COVERED` và xác minh bundle thành công trả `Q3A_BUNDLE_STATUS REVALIDATED`.

### Windows PowerShell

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

To open the standalone GUI without loading a bundle first, run `& $q3a gui` and select **Open bundle** in the window. / Để mở GUI độc lập trước khi có bundle, chạy `& $q3a gui` rồi chọn **Open bundle** trong cửa sổ.

To save an offline waveform page, run `& $q3a debug cover-witness > cover-witness.html` in PowerShell 7.4 or later and open the HTML file in a browser. / Dùng lệnh này trong PowerShell 7.4 trở lên để xuất waveform và mở tệp HTML bằng trình duyệt.

### Ubuntu and macOS shell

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

Open `cover-witness.html` in a browser. On macOS, run `open cover-witness.html`. On a headless machine, copy the file to your workstation. On all three platforms, use `trace view-vcd input.vcd` with the same executable and redirect its output to HTML to view a standalone VCD file.

Mở `cover-witness.html` bằng trình duyệt. Trên macOS có thể chạy `open cover-witness.html`. Nếu chạy trên máy chủ không có giao diện, chép tệp HTML về máy làm việc. Trên cả ba nền tảng, dùng `trace view-vcd input.vcd` và chuyển đầu ra sang HTML để xem tệp VCD riêng.

## AXI2TLUL bridge example / Ví dụ bridge AXI2TLUL

The Advanced eXtensible Interface 4 (AXI4) to TileLink Uncached Lightweight (TL-UL) example runs against the original ten RTL files with separate SystemVerilog Assertions (SVA), reference monitors and project manifests. Use the Event Mask development build for the bridge's asynchronous reset. The example documents the proof, certificate revalidation, cover replay and waveform workflow. Its results apply to the recorded configurations and assumptions.

Ví dụ kiểm chứng bridge AXI4 sang TL-UL trên 10 tệp RTL gốc. Mã SVA, mô hình tham chiếu và manifest dự án được lưu riêng. Ví dụ dùng bản build development có Event Mask để mô hình hóa reset bất đồng bộ và cung cấp đầy đủ lệnh chạy proof, xác minh chứng chỉ, phát lại cover và xem waveform.

| Evidence / Bằng chứng | Result / Kết quả |
| --- | --- |
| SVA declarations / Khai báo SVA | 167 assertions, 22 assumptions, 123 covers |
| Revalidated assertion passes / Ca assertion đạt và đã xác minh lại | 187 unbounded proof cases spanning 84 assertion labels, plus 11 bounded four-state proof cases / 187 ca chứng minh không giới hạn thuộc 84 tên assertion và 11 ca chứng minh bốn trạng thái hữu hạn |
| Replayed covers / Cover đã phát lại | 185 |
| Replayed counterexamples / Phản ví dụ đã phát lại | 5. One reset-storage discrepancy under the literal erasure requirement, three out-of-contract read reorder buffer (ROB) cases, and one superseded DREADY checker failure. / Một sai khác nếu hiểu reset phải xóa cả dữ liệu lưu, ba ca ngoài hợp đồng của ROB đọc và một ca checker DREADY cũ đã sửa. |

**Overall status / Kết quả tổng thể.** Verification is partial. The plan records 8 proved items, 7 covered, 19 partial and 1 environment-assumption item. Open scope includes end-to-end read/write accounting under arbitrary interleavings, context lifecycle, longer four-state X/Z checks, general latency and throughput, and sign-off on the refreshed live inputs. The proof-case counts include multiple configurations or models for a property.

Kế hoạch đạt một phần với 8 mục đã chứng minh, 7 mục đạt cover, 19 mục đạt một phần và 1 mục giả định môi trường. Phần còn mở gồm đối soát giao dịch đọc/ghi đầu-cuối khi luồng xen kẽ tùy ý, vòng đời context, kiểm tra X/Z ở độ sâu lớn hơn, độ trễ và thông lượng tổng quát, cùng sign-off cho bộ đầu vào live đã cập nhật. Một thuộc tính có thể có nhiều ca proof trên các cấu hình khác nhau.

[AXI2TLUL example and current status / Ví dụ AXI2TLUL và trạng thái hiện tại](example/README.md) · [Curated three-case demo / Demo ba ca đã tuyển chọn](example/axi2tlul-three-case-demo/README.md)

The source repository retains the [G0-approved archive](example/archive/g0-approved-20261129/) for historical audit and provenance. It is not the current verdict and is not included in the installer or the curated demo ZIP. Raw per-run outputs under `example/results/runs/` are git-ignored.

Repo mã nguồn giữ [archive đã duyệt G0](example/archive/g0-approved-20261129/) để truy vết và kiểm toán lịch sử. Archive không phải verdict hiện tại và không nằm trong bộ cài hay ZIP demo đã tuyển chọn. Dữ liệu chạy thô trong `example/results/runs/` được Git bỏ qua.

## Projects and results / Dự án và kết quả

A minimal version 2 project manifest declares the top module, ordered SystemVerilog sources, profile, and property. Source paths are relative to the manifest.

~~~text
Q3AFORMAL_PROJECT 2
top pdr_example
source systemverilog "corpus/source-model-vectors/pdr_pipeline.sv"
option profile Q3A-P0-R0.9.1
option engine pdr
option depth 12
option property p_safe
~~~

The product proof command reports machine-readable outcomes and diagnostics separately. Evidence directories can contain query clauses, DRAT proofs and model identities. Witness bundles also contain the archived source, replay values and indexed trace. Recording a source snapshot makes it possible to reopen the exact model behind a result.

The User Guide covers the manifest, command options, development profiles and waveform examples. / Xem User Guide về manifest, tùy chọn lệnh, profile phát triển và ví dụ waveform. [Project setup / Chuẩn bị dự án](q3aformal/USER_GUIDE.md#4-chuẩn-bị-project-rtl)

Manifest phiên bản 2 khai báo module top, thứ tự tệp SystemVerilog, profile và thuộc tính. Đường dẫn tệp tính từ vị trí manifest. Công cụ xuất kết quả máy đọc được và chẩn đoán riêng. Thư mục bằng chứng có thể chứa mệnh đề truy vấn, chứng chỉ DRAT và định danh mô hình. Bundle giữ snapshot mã nguồn và trace để dựng lại đúng mô hình đã chạy.

## Windows build from source / Build mã nguồn trên Windows

The User Guide includes the baseline build and the switches for development features. / User Guide có lệnh build cơ bản và các cờ bật tính năng phát triển. [Source build instructions / Hướng dẫn build từ mã nguồn](q3aformal/USER_GUIDE.md#build-từ-mã-nguồn)

## Ubuntu and macOS builds from source / Build mã nguồn trên Ubuntu và macOS

See the platform prerequisites and build links in the User Guide. / Xem các yêu cầu môi trường và quy trình build theo nền tảng trong User Guide. [Source build instructions / Hướng dẫn build từ mã nguồn](q3aformal/USER_GUIDE.md#build-từ-mã-nguồn)

## Re-run qualification on GitHub Actions / Chạy lại kiểm thử trên GitHub Actions

| Workflow / Quy trình | What it verifies / Nội dung kiểm thử | Artifacts / Tệp kết quả |
| --- | --- | --- |
| [R18.2 package qualification](https://github.com/nguyenquanicd/Q3AFORMAL/actions/workflows/r18-2-release.yml) | Builds and installs the four native packages, audits the Windows package and runs the Unix CLI regression / Build, cài bốn gói native và audit gói Windows và chạy hồi quy Unix CLI | Archives, checksums, RTL and regression results / Gói cài, checksum, kết quả RTL và hồi quy |
| [R17 Ubuntu release audit](https://github.com/nguyenquanicd/Q3AFORMAL/actions/workflows/r17-ubuntu-release-audit.yml) | Checks the older R17 release: downloads its published assets, installs on Ubuntu 24.04 x86-64 outside Windows Subsystem for Linux (WSL), verifies the example proofs and renders cover and VCD waveforms. / Kiểm tra bản R17 cũ: tải và cài gói trên máy ảo Ubuntu ngoài WSL, xác minh proof mẫu và xuất waveform. | Verdict, command logs, HTML and input VCD / Kết quả, log lệnh, HTML và VCD đầu vào |
| [macOS CLI qualification](https://github.com/nguyenquanicd/Q3AFORMAL/actions/workflows/macos-cli.yml) | Builds on macOS 15 for Apple silicon and Intel, runs the shared formal regression, installs each package and runs the regression again with the packaged executables. / Build cho Apple silicon và Intel, chạy hồi quy trước và sau khi cài gói. | One installable archive, installer and checksum manifest per architecture / Gói cài đặt, trình cài và manifest mã băm cho từng kiến trúc |

With write access to the repository, open a workflow, choose **Run workflow**, select `main` and confirm. Open the run's **Summary** and download the ZIP from **Artifacts** when the run completes.

Người có quyền ghi vào repository có thể chọn **Run workflow**, chọn nhánh `main` và xác nhận. Khi chạy xong, mở **Summary** và tải ZIP từ **Artifacts**. [Ubuntu audit instructions / Hướng dẫn kiểm thử Ubuntu](q3aformal/USER_GUIDE.md#kiểm-thử-gói-linux-bằng-github-actions)

## Repository layout / Cấu trúc repository

| Path / Đường dẫn | Contents / Nội dung |
| --- | --- |
| [Q3AFORMAL_SPECIFICATION.md](q3aformal/docs/Q3AFORMAL_SPECIFICATION.md) | Product architecture, semantics, requirements and acceptance criteria. / Kiến trúc, ngữ nghĩa, yêu cầu và tiêu chí nghiệm thu. |
| [q3aformal/prototype/source/](q3aformal/prototype/source/) | Project loading, frontend, elaboration, transition lowering, proof search, replay, trace storage and native debug. / Nạp dự án, frontend, elaboration, tạo mô hình chuyển trạng thái, tìm proof, phát lại, lưu trace và GUI debug. |
| [q3aformal/prototype/checker/](q3aformal/prototype/checker/) | Standalone DRAT proof checker and artifact handling. / Bộ kiểm tra DRAT độc lập và xử lý tệp bằng chứng. |
| [q3aformal/prototype/tests/](q3aformal/prototype/tests/) | Product and component regression tests. / Kiểm thử hồi quy sản phẩm và thành phần. |
| [q3aformal/prototype/corpus/](q3aformal/prototype/corpus/) | Source-to-model vectors, language conformance matrices and example RTL. / Bộ kiểm thử chuyển mã nguồn thành mô hình, ma trận tương thích và RTL mẫu. |
| [q3aformal/prototype/benchmark/](q3aformal/prototype/benchmark/) | Frozen workloads, resource measurement and evidence audit tools. / Bài benchmark cố định, đo tài nguyên và công cụ đối chiếu bằng chứng. |
| [q3aformal/specs/](q3aformal/specs/) | Phase plans, semantic reviews and acceptance records. / Kế hoạch từng phase, rà soát ngữ nghĩa và hồ sơ nghiệm thu. |
| [q3aformal/scripts/](q3aformal/scripts/) | Build identity and packaging helpers. / Công cụ tạo định danh bản build và đóng gói. |
| [example/](example/README.md) | AXI2TLUL RTL, verification plan, proofs and replayed waveforms / RTL, kế hoạch kiểm chứng, proof và waveform AXI2TLUL đã phát lại. |
| [.github/workflows/](.github/workflows/) | Platform builds and release verification workflows. / Workflow build theo nền tảng và kiểm thử bản phát hành. |

## Release qualification / Nghiệm thu bản phát hành

**EN:** Each installed R18.8 package passed 22 RTL probes with development profiles disabled. The report 3012 regression verified 22 proof certificates and rejected six invalid inputs on each platform. The Windows release build passed all 120 product suites. Linux and both macOS architectures passed the full Unix CLI regression. [Release CI](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/52924132652)

**VI:** Mỗi gói R18.8 sau khi cài đặt đều đạt 22 phép kiểm tra RTL khi tắt các profile phát triển. Bộ hồi quy báo cáo 3012 xác minh 22 chứng chỉ chứng minh và từ chối đúng 6 đầu vào không hợp lệ trên từng nền tảng. Bản build phát hành cho Windows vượt qua đủ 120 bộ kiểm thử. Linux và cả hai kiến trúc macOS đều vượt qua tất cả các bài kiểm thử Unix CLI. [Kết quả CI](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/52924132652)

**EN:** Each installed R18.7 package passed 22 RTL probes with development profiles disabled. The report 3012 regression verified 22 proof certificates and rejected six invalid inputs on each platform. Linux and both macOS architectures passed the full Unix CLI regression. [Release CI](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/52885913206)

**VI:** Mỗi gói R18.7 sau khi cài đặt đều đạt 22 phép kiểm tra RTL khi tắt các profile phát triển. Bộ hồi quy báo cáo 3012 xác minh 22 chứng chỉ chứng minh và từ chối đúng 6 đầu vào không hợp lệ trên từng nền tảng. Linux và cả hai kiến trúc macOS đều vượt qua tất cả các bài kiểm thử Unix CLI. [Kết quả CI](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/52885913206)

**EN:** Each installed R18.6 package passed 22 RTL probes and the permanent regression covering 14 report 3012 cases and four new array width cases with development profiles disabled. All 18 proof certificates were revalidated on each platform. Linux and both macOS architectures also passed the full Unix CLI regression. [Release CI](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/52878249353)

**VI:** Mỗi gói R18.6 sau khi cài đặt đều đạt 22 phép kiểm tra RTL và bộ hồi quy thường trực gồm 14 ca của báo cáo 3012 cùng 4 ca mới về độ rộng mảng khi tắt profile development. Cả 18 chứng chỉ chứng minh đều được xác minh lại trên từng nền tảng. Linux và hai kiến trúc macOS cũng đạt toàn bộ hồi quy Unix CLI. [Kết quả CI](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/52878249353)

**EN:** Each installed R18.5 package passed 22 RTL probes and all 14 cases from report 3012 with development profiles disabled. All 14 proof certificates were revalidated on each platform. Linux and both macOS architectures also passed the full Unix CLI regression. [Release CI](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/52850556876)

**VI:** Mỗi gói R18.5 sau khi cài đặt đều đạt 22 phép kiểm tra RTL và 14 ca của báo cáo 3012 với profile development đã tắt. Cả 14 chứng chỉ chứng minh đều được xác minh lại trên từng nền tảng. Linux và hai kiến trúc macOS cũng đạt toàn bộ hồi quy Unix CLI. [Kết quả CI](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/52850556876)

**R18.4.** Each installed package passed the ten original reset and clock cases and 22 RTL probes with development profiles disabled. Linux x86-64, macOS Intel and macOS Apple silicon passed the full Unix CLI regression. Both macOS packages target macOS 15. [Release CI](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/52479448754)

**Tiếng Việt.** Cả bốn gói R18.4 đã cài đều đạt 10 ca reset và clock gốc cùng 22 ca RTL khi tắt profile development. Linux x86-64, macOS Intel và macOS Apple silicon đạt hồi quy Unix CLI đầy đủ. Cả hai gói macOS đặt phiên bản đích là macOS 15. [Kết quả CI](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/52479448754)

**R18.3.** All four installed packages passed 22 RTL probes with development profiles disabled. Ubuntu 24.04 x86-64, macOS 15 Intel and macOS 26 Apple silicon passed the report 2412 reproducer and the full Unix CLI suite. Both macOS packages target macOS 15. [Linux, Intel and Windows CI](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/51822291865) · [Apple silicon CI](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/51823891463)

**Tiếng Việt.** Cả bốn gói R18.3 đã cài đều qua 22 ca RTL khi tắt profile development. Ubuntu 24.04 x86-64, macOS 15 Intel và macOS 26 Apple silicon đều đạt reproducer 2412 và hồi quy Unix CLI đầy đủ. Cả hai gói macOS đặt phiên bản đích là macOS 15. [CI Linux, Intel và Windows](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/51822291865) · [CI Apple silicon](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/51823891463)

**R18.2.** All four installed packages passed 22 RTL probes and nine focused regressions with development profiles disabled. Windows passed 120 native product suites. Ubuntu 24.04, macOS 15 Intel and macOS 26.7.3 Apple silicon passed the full Unix CLI suite. Both macOS packages target macOS 15. [CI qualification](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/51601845536)

**Tiếng Việt.** Cả bốn gói R18.2 đã cài đều qua 22 ca RTL và 9 ca hồi quy tập trung khi tắt profile development. Windows đạt 120 bộ hồi quy sản phẩm. Ubuntu 24.04, macOS 15 Intel và macOS 26.7.3 Apple silicon đạt hồi quy Unix CLI đầy đủ. Cả hai gói macOS nhắm macOS 15. [Kết quả CI](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/51601845536)

**R18.1.** Each installed Windows x64, Ubuntu 24.04 x86-64 and macOS 15 Intel package passed 22 RTL probes and six focused R18 regressions with development profiles disabled. The full Unix CLI regression passed, and 23 of 23 SymbiYosys comparisons matched. This includes the bounded `p_rooted` check at 60 transitions with a 60-second timeout and a revalidated invariant. [Package qualification](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/51180289934)

**R18.1 on Apple silicon.** The installed R18.1 arm64 package passed 22 RTL probes, six focused R18 regressions and the quick-start checks for proofs, witness revalidation and HTML waveforms on native macOS 26. A separate build from the same tag passed the full Unix CLI regression. / Gói R18.1 arm64 đã cài qua 22 ca RTL, 6 ca hồi quy R18 và các bước chạy thử để kiểm tra proof, witness và waveform HTML trên macOS 26. Hồi quy Unix CLI đầy đủ cũng đạt trên một bản build riêng từ cùng tag. [CI arm64](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/51196930764)

**R18 Preview (older).** The release page lists the workflow runs for the Windows, Ubuntu and macOS packages. The Ubuntu run includes all 15 Phase 2 benchmark runs. [Release page](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18-preview) · [Linux benchmark verdict](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r18-preview/linux-x86-64-verdict.json)

**R17 Preview (older).** R17 Preview passed all 15 Phase 2 benchmark runs on a GitHub-hosted Ubuntu 24.04 x86-64 virtual machine outside Windows Subsystem for Linux (WSL). The maximum measured wall time was 704.8 ms and the maximum sampled process-tree resident memory was 8.0 MiB. The packaged Linux command-line regression and automatic installation on both platforms also passed. [Workflow](https://github.com/nguyenquanicd/Q3AFORMAL/actions/runs/46002227798) · [Linux benchmark verdict](https://github.com/nguyenquanicd/Q3AFORMAL/releases/download/r17-preview/linux-x86-64-verdict.json)

**R16 (older).** R16 closed all four roadmap phases and 20 acceptance criteria in the approved Windows x64 scope. All 119 regression suites passed across the initial run and one isolated retry after a host-memory interruption. Phase 2 passed 15 source-revalidated runs. The longest run took 0.858 seconds and the highest measured process-tree working set was 55.62 MiB. [Release acceptance](q3aformal/evidence/r16/release-acceptance.json) · [Subsystem verdict](q3aformal/evidence/r16/phase2-acceptance/verdict.json)

**macOS.** R18 is the first release with macOS packages. Earlier macOS builds were GitHub Actions artifacts.

**Tiếng Việt.** Các gói R18.1 trên Windows x64, Ubuntu 24.04 x86-64 và macOS 15 Intel đều qua 22 ca RTL và 6 ca hồi quy R18 khi tắt profile development. Hồi quy Unix CLI đầy đủ đã qua và 23/23 ca đối chiếu SymbiYosys đều khớp, gồm kiểm tra hữu hạn `p_rooted` ở 60 bước trong hạn 60 giây với bất biến đã xác minh lại. Trang phát hành [R18 Preview](https://github.com/nguyenquanicd/Q3AFORMAL/releases/tag/r18-preview) (bản cũ) liệt kê các lượt kiểm thử gói Windows, Ubuntu và macOS, gồm cả 15 benchmark Phase 2 trên Ubuntu. Các bản cũ: R17 Preview đạt cả 15 benchmark Phase 2 trên máy ảo Ubuntu 24.04 x86-64 của GitHub Actions ngoài WSL. Thời gian lớn nhất là 704,8 ms và RAM thường trú đỉnh của cây tiến trình là 8,0 MiB. Phạm vi Windows x64 của R16 đạt 20 tiêu chí nghiệm thu qua bốn phase và 119 bộ hồi quy, gồm một lượt chạy lại do gián đoạn bộ nhớ máy. R18 là bản đầu tiên phát hành gói macOS.

## License / Giấy phép

Q3AFORMAL is licensed under [Apache License 2.0](LICENSE). The GitHub Spec Kit workflow assets retain the [MIT license](q3aformal/.specify/LICENSE). The Windows ZIP includes the applicable compiler runtime notices. / Q3AFORMAL dùng giấy phép Apache 2.0. Tài nguyên GitHub Spec Kit giữ giấy phép MIT. Gói Windows ZIP kèm thông báo giấy phép runtime của trình biên dịch.
