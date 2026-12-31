# Hợp đồng đề xuất cho browser.v0

## Đọc một cây

Công bố từng khả năng trong browser_capabilities. Giữ mặc định summary và mọi
schema cũ hợp lệ. Thêm tùy chọn view cho browser_observe và object observe của
browser_open, browser_act. Không nhận view cùng detail hoặc maxAriaChars.
Giữ nguyên đường trả screenshot khi yêu cầu rõ. Ví dụ yêu cầu rút gọn bỏ ID trang và phiên.

```json
{"view":{"mode":"tree","depth":4,"maxBytes":8192},"rootSelector":"main"}
```

Ví dụ phần văn bản của kết quả, với snapshotId s42 và version v7 ở vỏ ngoài.

```text
k1 main
  k2 table "Thành viên"
    k3 row "An"
      k4 [s42:n1] button "Sửa"
    k5 row "Bình"
      k6 [s42:n2] button "Sửa" disabled
    … more
```

- tree giữ nhánh ngữ nghĩa, outline dừng ở nhóm có tên, interactive giữ phần tử tương tác và tổ tiên cần thiết. subtree dùng rootKey và baseVersion của cùng trang. changes dùng baseVersion của lần đọc cây hoàn chỉnh gần nhất.
- Xác định cha khi duyệt DOM và shadow root mở theo thứ tự xác định. Bỏ wrapper vô danh, giữ landmark, tiêu đề, nhóm có tên, hộp thoại, bảng, hàng, ô, danh sách và phần tử tương tác. Không suy ra cha chỉ từ tọa độ hoặc vị trí chuỗi ARIA. Không nối nhầm qua slot, không nhân đôi nội dung hậu duệ. Nêu rõ giới hạn với iframe, shadow root đóng và hàng ảo chưa render.
- Dùng quy tắc tên, trạng thái, vùng loại trừ và visibleOnly hiện có. Với tổ tiên ngoài vùng chỉ giữ ngữ cảnh cần thiết được phép. Không lặp ariaSnapshot, styles, bounds hoặc mảng nodes trong view. inspect và visual_compare vẫn đọc bằng chứng gốc.
- Tên được trích dẫn và escape ký tự điều khiển, xuống dòng và dấu nháy. Văn bản trang không thể tạo dòng lệnh hay ref mới. Chỉ cấp ref từ handle đã xác minh. Giữ nhãn nội dung không tin cậy ở MCP kể cả khi lồng trong kết quả thao tác.
- Mặc định depth 4, gốc ở mức 0, tối đa 32. maxBytes từ 1024 đến 32000, mặc định 8192. Đếm UTF-8 của JSON phần view, kể cả metadata, cursor và escape. Đo cả vỏ MCP riêng. Không cắt giữa ký tự hay dòng. Nếu riêng một tên quá dài, rút ngắn có cờ, cho đọc chi tiết qua inspect. Trả lỗi nhỏ nếu metadata tối thiểu không vừa.
- Trả version, snapshotId, truncated và nguyên nhân. Nhánh gấp có key để mở. Với giới hạn byte hoặc số node, nextCursor tiếp tục theo thứ tự duyệt, kèm ngữ cảnh cha. Phân trang trước khi loại bỏ phần vượt giới hạn thu thập. Không tuyên bố hết dữ liệu khi mới thấy 150 node. Không giữ vô hạn handle để phân trang. Nếu vượt trần xử lý an toàn, yêu cầu thu hẹp phạm vi và báo chưa đủ.
- Cursor đục gắn với session, trang, tài liệu, phiên bản, phạm vi và bộ lọc. Xác minh trạng thái khi đọc tiếp. Nếu cây thay đổi, bỏ cursor và báo cần đọc lại. Không dùng ref của trang kết quả trước sau khi snapshot thay đổi.

## Thay đổi và hành động

Key chỉ phục vụ đối chiếu trong một tài liệu, không được dùng trực tiếp làm target.
Dùng nhận dạng phần tử trong runtime, kiểm tra cha và ngữ nghĩa. Không ghép chỉ
vì trùng nhãn, test id hoặc thứ tự. Mỗi trang giữ tối đa một cây cơ sở đã che
dữ liệu, tối đa 256 KiB, không chứa handle. Không có bộ theo dõi chạy nền.
Hủy khi chuyển tài liệu, Stop, đóng trang hay session. Không ghi ra journal.

Với changes, chỉ ghép cùng phạm vi, cùng bộ lọc và cây gốc đầy đủ. Phản hồi có
baseVersion, version, snapshotId và một trong các kết quả sau.

- unchanged nếu nội dung ngữ nghĩa không đổi.
- delta với thao tác remove theo thứ tự con trước cha, insert cha trước con, move có cha và vị trí, update có trường thay thế. Nếu ghép không duy nhất, trả reset.
- reset kèm lý do và cây mới có giới hạn khi thiếu cơ sở, cây cũ bị rút gọn, đổi phạm vi, thay tài liệu, không chắc nhận dạng, hoặc delta lớn hơn cây mới. Không áp dụng một phần delta.

Hành động làm hết hiệu lực ref cũ ngay cả khi kết quả là unchanged. Trả ref mới
cho mục thao tác thay đổi. Với mục không đổi, bỏ ref cũ và lấy lại qua inspect
theo key hiện hành hoặc dùng role/name hay cell khi duy nhất. Khi so sánh cây
bỏ qua ref tạm, giữ key, thứ tự, cha, tên, trạng thái và nội dung. Tách kết quả
actions, then và observation. Nếu chỉ bước đọc thất bại, chỉ đọc lại. Giữ trần
10 bước, giới hạn điều hướng, kiểm tra lại đích, chính sách origin và Stop.

## Truy vấn và chẩn đoán

- browser_inspect thêm nhánh query riêng, loại trừ selector/target kiểu cũ. find nhận scope, role, name và exact. relations nhận key, version và parent, children hoặc siblings. extract nhận bảng, danh sách cột và số hàng. Trả ref mới chỉ khi xác minh được phần tử trong snapshot hiện hành. Trùng đích trả danh sách có ngữ cảnh, không tự chọn. Cùng quy tắc cursor và ngân sách như view.
- browser_wait và act.then nhận điều kiện element, state, count và change theo phạm vi. Dùng role dialog cho hộp thoại. Chế độ kiểm tra ngay không đợi, trả pass, fail hoặc unknown kèm giá trị mong đợi và thực tế đã che. Timeout, Stop, stale và dữ liệu thiếu không thành pass. Không chạy mã do agent cung cấp.
- logs thêm dạng nhóm theo loại, mức và thông báo đã che, có mẫu, số lần và đường đọc chi tiết. network giữ phân trang 16 KiB, thêm thống kê lọc theo trạng thái và loại. Cả hai giữ since, cursor, hasMore, dropped. Chỉ tiến cursor qua dữ liệu đã tính. Nhánh compact của logs, inspect và compare dùng cùng ngân sách view, kể cả stack và matching. Khi rút gọn, giữ tổng số và đường lấy chi tiết.
- capture giữ image:false và saveAs. Hai lệnh compare hỗ trợ image:false và trả thống kê trước, chi tiết khi yêu cầu. Ghi riêng byte ảnh và số pixel. Không đổi mặc định của client cũ hoặc thời gian tồn tại artifact.
