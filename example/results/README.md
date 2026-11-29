# Retained formal results

Store every attempt in a new directory under `runs/`; do not overwrite or delete prior evidence. Current records include property syntax preflight and a PDR setup attempt. No DUT proof, DUT waveform, DRAT certificate, or design counterexample has been produced because source elaboration stops at the unsupported `$bits(expression)` form.

Each run records exact commands, Q3AFORMAL build identity, source hashes, JSON/log output, an explicit resource-measurement status, and AI provenance. Resource use is marked not measured when the formal engine did not start. Syntax-only stub results must never be represented as DUT verification.

For a confirmed design bug, create a permanent `bugs/BUG-NNN-short-title/` folder and preserve the original Q3AFORMAL bundle, trace/waveform, command, parameters, tool identity, and analysis. Tool limitations remain in `../reports/Q3AFORMAL_TOOL_ISSUES.md`.

# Bằng chứng formal được lưu giữ

Lưu mỗi lượt vào thư mục mới trong `runs/`; không ghi đè hoặc xóa bằng chứng cũ. Hiện có record kiểm tra cú pháp property và lần thử thiết lập PDR. Chưa có proof DUT, waveform DUT, chứng chỉ DRAT hay counterexample thiết kế vì source elaboration dừng tại dạng `$bits(expression)` chưa được hỗ trợ.

Mỗi lượt lưu lệnh chính xác, mã build Q3AFORMAL, hash source, JSON/log, trạng thái đo tài nguyên và AI provenance. Tài nguyên được ghi “chưa đo” khi formal engine chưa khởi chạy. Không được trình bày kết quả từ stub cú pháp như kết quả kiểm chứng DUT.

Khi xác nhận lỗi thiết kế, tạo thư mục cố định `bugs/BUG-NNN-ten-ngan/` và giữ bundle, trace/waveform, lệnh, parameter, tool identity cùng phân tích. Giới hạn của tool ghi riêng trong `../reports/Q3AFORMAL_TOOL_ISSUES.md`.
