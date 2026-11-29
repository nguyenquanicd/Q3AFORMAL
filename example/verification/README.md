# Verification workspace / Thư mục verification

The user approved the formal plan at G0. The root project `../axi2tlul.q3a` selects the original RTL snapshot from `design/rtl` and the reduced CFG-FORMAL configuration. `axi2tlul_sva.sv` holds specification-derived assumptions, assertions, and covers. `axi2tlul_sva_stub.sv` and `axi2tlul_sva_syntax.q3a` are syntax-only fixtures; results from them are not evidence about the bridge.

Người dùng đã duyệt kế hoạch tại G0. Project `../axi2tlul.q3a` chọn snapshot RTL nguyên trạng trong `design/rtl` cùng cấu hình CFG-FORMAL rút gọn. `axi2tlul_sva.sv` chứa assumption, assertion và cover suy ra từ đặc tả. `axi2tlul_sva_stub.sv` và `axi2tlul_sva_syntax.q3a` chỉ dùng kiểm tra cú pháp; kết quả từ stub không phải bằng chứng về bridge.

## Status / Trạng thái

Q3AFORMAL recognizes 35 property records in the syntax-only fixture. The installed R17 build now supports the RTL's `$bits(packed_signal)` sized casts, verified by parameterized PDR proofs and certificate checks at widths 3 and 5. The real RTL project is now blocked by the asynchronous reset event control at `m_vlsit_axi2tlul_arb.sv:203`; the P0 profile rejects it before model construction. No DUT proof has completed. The plan-to-SVA inventory is in `PROPERTY_INVENTORY.csv`; the issue and evidence are in `../reports/Q3AFORMAL_TOOL_ISSUES.md` and `../reports/FORMAL_VERIFICATION_REPORT.md`.

Q3AFORMAL nhận diện 35 property trong fixture cú pháp. Build R17 đã cài hỗ trợ sized cast dùng `$bits(packed_signal)`; PDR và kiểm tra certificate đã đạt ở độ rộng 3 và 5. Project RTL thật hiện bị chặn bởi event control reset bất đồng bộ tại `m_vlsit_axi2tlul_arb.sv:203`; profile P0 từ chối trước khi tạo model. Chưa có proof DUT nào hoàn tất. Đối chiếu kế hoạch với SVA nằm trong `PROPERTY_INVENTORY.csv`; lỗi và bằng chứng nằm trong các report ở `../reports/`.

## Run commands / Lệnh chạy

From this example directory, with Q3AFORMAL on `PATH`:

```powershell
q3aformal-sourcecheck.exe properties .\axi2tlul.q3a
q3aformal-sourcecheck.exe prove .\axi2tlul.q3a --timeout-ms 120000 --engine pdr --property as_axi_r_stable --evidence-dir .\results\runs\<new-run>\certificate --bundle-dir .\results\runs\<new-run>\bundle --max-depth 128
```

The project commands currently report the unsupported asynchronous-reset event control. Do not interpret the setup error as a proof verdict. Choose a new run directory for every attempt and preserve logs and bundles.

To validate SVA syntax only (not the RTL or its behavior):

```powershell
q3aformal-sourcecheck.exe properties .\axi2tlul_sva_syntax.q3a
```

Chạy từ thư mục example khi Q3AFORMAL có trong `PATH`. Lệnh `properties` trên project thật hiện báo giới hạn frontend. Không xem setup error của lệnh thứ hai là verdict proof. Mỗi lượt phải dùng thư mục mới và giữ nguyên log/bundle. Lệnh với `axi2tlul_sva_syntax.q3a` chỉ kiểm tra cú pháp SVA, không kiểm tra RTL hay hành vi thiết kế.
