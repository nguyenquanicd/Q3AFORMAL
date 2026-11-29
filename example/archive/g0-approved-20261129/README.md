# AXI2TLUL Bridge — Q3AFORMAL Example

> **Historical G0 archive — captured 2026-11-29.** This directory preserves the exact inputs, approval record, reports, and run evidence associated with Gate G0. Keep it in the source repository for audit and provenance. Its verdicts and tool status describe that archived snapshot only; they are not the current verification result and this archive is not part of the installer or the user-facing example ZIP. For the current status, see the [active example README](../../README.md) and the [curated three-case demo](../../axi2tlul-three-case-demo/README.md).
>
> **Lưu trữ lịch sử G0 — chốt ngày 2026-11-29.** Thư mục này giữ nguyên đầu vào, biên bản phê duyệt, báo cáo và bằng chứng chạy gắn với Gate G0. Giữ thư mục trong repo mã nguồn để truy vết và kiểm toán. Verdict và trạng thái tool ở đây chỉ mô tả snapshot lịch sử, không phải kết quả kiểm chứng hiện tại; archive này không nằm trong bộ cài hay ZIP ví dụ dành cho người dùng. Xem [README example hiện hành](../../README.md) và [demo ba ca đã tuyển chọn](../../axi2tlul-three-case-demo/README.md) để biết trạng thái và ví dụ hiện tại.

**Current status: verification is still blocked before PDR.** The formal plan has G0 approval. The AXI2TLUL RTL snapshot and a specification-derived SVA set are present. The updated R17 executable now accepts `$bits(packed_signal)` sized casts; a direct PDR smoke test is `PROVEN` and its certificates are revalidated at widths 3 and 5. Source discovery on the real, unchanged RTL now reaches `m_vlsit_axi2tlul_arb.sv:203`, where the P0 profile rejects the asynchronous reset event control. No DUT proof, DRAT certificate, DUT waveform, or design bug finding is available yet. Details are in `reports/FORMAL_VERIFICATION_REPORT.md`.

**Trạng thái hiện tại: vẫn bị chặn trước PDR.** Kế hoạch formal đã được duyệt G0. Snapshot RTL AXI2TLUL và bộ SVA suy ra từ đặc tả đã có. Executable R17 mới đã nhận sized cast `$bits(packed_signal)`; smoke test PDR trực tiếp `PROVEN` và chứng chỉ đã được kiểm tra lại ở độ rộng 3 và 5. Source discovery trên RTL nguyên trạng hiện dừng tại `m_vlsit_axi2tlul_arb.sv:203`, vì profile P0 chưa hỗ trợ event control reset bất đồng bộ. Chưa có proof DUT, chứng chỉ DRAT, waveform DUT hay kết luận lỗi thiết kế. Xem `reports/FORMAL_VERIFICATION_REPORT.md`.

## Purpose / Mục đích

This retained example targets the AXI4 Subordinate to TileLink Uncached Lightweight (TL-UL) bridge. The approved plan prioritizes handshake stability, burst conversion, address and byte-mask behavior, tags and slots, per-ID ordering, arbitration, reset, and error handling. RTL is not modified.

Ví dụ này dùng cho bridge AXI4 Subordinate sang TileLink Uncached Lightweight (TL-UL). Kế hoạch đã duyệt ưu tiên tính ổn định handshake, chuyển đổi burst, địa chỉ và byte mask, tag/slot, thứ tự theo ID, arbitration, reset và xử lý lỗi. RTL không bị chỉnh sửa.

## Directory layout / Cấu trúc thư mục

```text
example/
├── README.md
├── Makefile
├── axi2tlul.q3a                    # Real RTL project, CFG-FORMAL
├── axi2tlul_sva_syntax.q3a         # Syntax-only project; never proof evidence
├── design/
│   ├── AXI2TLUL_Bridge_Design_Specification.md
│   └── rtl/                        # Exact source snapshot and filelist.f
├── verification/
│   ├── FORMAL_VERIFICATION_TEST_PLAN.md
│   ├── G0_SIGNOFF.md
│   ├── PROPERTY_INVENTORY.csv
│   ├── axi2tlul_sva.sv             # AI-generated SVA, source-grounded in spec
│   ├── axi2tlul_sva_stub.sv        # Syntax-only interface stub
│   └── README.md
├── reports/
│   ├── FORMAL_VERIFICATION_REPORT.md
│   └── Q3AFORMAL_TOOL_ISSUES.md
└── results/
    ├── runs/                       # Immutable, uniquely named preflight attempts
    ├── bugs/                       # Reserved for confirmed design counterexamples
    └── waveforms/                  # Reserved for DUT waveform exports
```

## Inputs and approved configuration / Đầu vào và cấu hình

The refreshed design specification is under `design/`. The ten RTL files listed in `design/rtl/filelist.f` are an unchanged snapshot; all ten SHA-256 hashes matched the supplied source at preflight. The formal configuration is CFG-FORMAL: 32-bit data/address, 1-bit AXI ID, four slots and two ID contexts per direction, TL source width 3, A-user width 18, array storage, and round-robin arbitration for the current manifest. The plan calls for separate arbiter-mode runs, which have not yet been executed.

Đặc tả cập nhật nằm trong `design/`. Mười file RTL theo `design/rtl/filelist.f` là snapshot nguyên trạng; hash SHA-256 của cả mười file trùng source được cung cấp. Cấu hình formal là CFG-FORMAL: data/address 32 bit, AXI ID 1 bit, bốn slot và hai ID context mỗi hướng, TL source width 3, A-user width 18, array storage, và arbitration round-robin trong manifest hiện tại. Plan yêu cầu chạy riêng các mode arbiter; các lượt đó chưa chạy.

## Commands / Lệnh

Run from this directory in PowerShell with Q3AFORMAL on `PATH`:

```powershell
q3aformal-sourcecheck.exe --version
q3aformal-sourcecheck.exe properties .\axi2tlul.q3a
q3aformal-sourcecheck.exe prove .\axi2tlul.q3a --timeout-ms 120000 --engine pdr --property as_axi_r_stable --evidence-dir .\results\runs\<new-run>\certificate --bundle-dir .\results\runs\<new-run>\bundle --max-depth 128
```

The real-project commands currently stop at asynchronous reset parsing. Use a new run directory for each PDR/BMC/cover attempt. Revalidate PDR certificates with `verify-pdr`; independently replay counterexample bundles with `--verify-bundle <bundle> --require-source-model`. Open a retained witness through `q3aformal-sourcecheck.exe gui <bundle>`. The `Makefile` also provides `properties`, `preprocess`, `prove-pdr`, `induction`, `verify-pdr`, `verify-bundle`, GUI, BMC, waveform, and permanent bug-folder targets.

Các lệnh trên project thật hiện dừng tại giới hạn frontend. Sau khi Q3AFORMAL hỗ trợ construct này, mỗi lượt PDR/BMC/cover phải dùng thư mục mới. Kiểm tra lại chứng chỉ PDR bằng `verify-pdr`; replay bundle counterexample bằng `--verify-bundle <bundle> --require-source-model`. Mở witness đã lưu bằng `q3aformal-sourcecheck.exe gui <bundle>`. `Makefile` cũng có target `properties`, `preprocess`, `prove-pdr`, `induction`, `verify-pdr`, `verify-bundle`, GUI, BMC, waveform và tạo thư mục bug cố định.

Syntax-only property discovery (not design verification):

```powershell
q3aformal-sourcecheck.exe properties .\axi2tlul_sva_syntax.q3a
```

This fixture reports the 35 SVA records and checks source/property syntax only. Its inputs are unconstrained stand-ins; never run or cite it as a DUT proof.

Fixture này liệt kê 35 property và chỉ kiểm tra cú pháp source/property. Các tín hiệu của nó là biến đầu vào giả lập không ràng buộc; không chạy hoặc trích dẫn nó như proof DUT.

## Evidence and limits / Bằng chứng và giới hạn

All attempts remain under `results/runs/`; no cleanup target is provided. The current engine attempt returned `UNSUPPORTED` during source parsing, before model construction, so memory peak was not measured and no waveform could be generated. A Q3AFORMAL result, when available, will be scoped to the generated Transition Intermediate Representation (T-IR) and its stated frontend limitations. The full functional SVA set remains incomplete; see `verification/PROPERTY_INVENTORY.csv`. Open assumptions ASM-002, ASM-004, and ASM-006–017 remain explicitly unresolved unless a normative requirement already supersedes them.

Mọi lượt được giữ trong `results/runs/`; không có target xóa dữ liệu. Lần chạy engine hiện tại trả `UNSUPPORTED` trong bước phân tích source, trước khi tạo model; vì thế chưa đo peak RAM và chưa thể tạo waveform. Khi có kết quả, phạm vi sẽ là Transition Intermediate Representation (T-IR) được sinh ra và các giới hạn frontend đã nêu. Bộ SVA chức năng đầy đủ vẫn chưa hoàn tất; xem `verification/PROPERTY_INVENTORY.csv`. Các giả định ASM-002, ASM-004 và ASM-006–017 vẫn mở, trừ khi một yêu cầu quy phạm mới đã thay thế rõ ràng.
