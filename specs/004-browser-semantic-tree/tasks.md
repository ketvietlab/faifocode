# Tasks: Đọc trình duyệt theo cây và đo chi phí

## A. Đo đường đọc hiện tại trên dữ liệu cố định
<!-- team id=A lane="Developer 1" depends_on=- -->

- [ ] T001 [US4] Tạo kịch bản đối chứng và bộ đo ngoại tuyến.
  Covers: FR-009/AS-010
  Accept: Ghi đủ 20 lệnh, 11 action, 4 điều kiện chờ cũ và cả observe lồng trong open, act. Ghi riêng schema, tham số, text, structuredContent, ảnh và thời gian theo plan.md.
  Accept: Lưu fixture tổng hợp và kết quả tổng hợp có thể tái lập, gồm bảng và SPA 20 bước, so sánh client nhận một và hai biểu diễn. Chỉ ghi token kèm tokenizer và đầu vào xác định.
  Verify: Chạy test bộ đo với chuỗi UTF-8 và ảnh biết trước, test MCP liên quan và 10 lượt đối chứng mỗi luồng. Xác nhận không có dữ liệu riêng hay quota.

## B. Đọc và thao tác trên cây có giới hạn
<!-- team id=B lane="Developer 2" depends_on=A -->

- [ ] T002 [US1] Gắn cha, định danh và ref trong lượt duyệt trang.
  Covers: FR-001/AS-001
  Accept: Giữ ngữ cảnh của bảng, hàng, nhóm và dialog. 100 lần đảo hàng chọn đúng B. Kiểm tra shadow root mở và tên trùng.
  Accept: Dùng bộ chọn riêng cho bảng HTML và ARIA. Không lặp text của nút trong ô, không dùng label hiển thị của hàng làm tên exact. So sánh danh sách 150 node summary và full với bản cũ trên cùng bảng.
- [ ] T003 [US1] Xuất tree, outline, interactive và subtree.
  Covers: FR-002/AS-002
  Accept: Duyệt bảng 250 hàng có trên 1250 node qua nhiều phần không thiếu hoặc lặp. Kiểm tra depth, UTF-8, cursor, giới hạn 4096 node trong phạm vi và 1000 ElementHandle trên trang. Với 4097 node phải báo chưa đủ.
  Accept: Phần mới từ chối ref trước. Thay dữ liệu, tài liệu hoặc phạm vi làm cursor cũ mất hiệu lực. Không suy đoán hàng ảo.
- [ ] T004 [US1] Nối cùng view vào observe, open và act.
  Covers: FR-003/AS-003
  Accept: Quảng bá khả năng, trả cây một lần, giữ request cũ, ARIA, full và snapshot chi tiết cho compare. Kiểm tra page.title và visibleNodeCount ở vỏ ngoài cho tiêu đề Observe. Ghi ADR và cập nhật tài liệu giao thức.
- [ ] T005 [US4] Bảo vệ nội dung trang và vòng đời.
  Covers: FR-011/AS-012
  Accept: Không để tên giả ref tạo dòng mới, lộ giá trị đã che, vượt vùng loại trừ hoặc dùng ref chéo session.
  Accept: Xác minh WeakMap cách ly, tối đa một JSHandle định danh mỗi trang. Trang tự đặt key, sửa WeakMap hoặc thay nút giống hệt không thể lấy danh tính cũ. Full-load, Stop và đóng trang hoặc phiên giải phóng cả handle định danh.
  Verify: Chạy các test protocol, browser-service, MCP, origin, redaction, Stop và comparator liên quan trên trang cục bộ. Đo cả kết quả lồng.

## C. Trả thay đổi có thể kiểm chứng giữa hai lần đọc
<!-- team id=C lane="Developer 3" depends_on=B -->

- [ ] T006 [US2] Ghép thay đổi và khôi phục khi thiếu cơ sở.
  Covers: FR-004/AS-004, FR-004/AS-005
  Accept: Ghép đúng 20 phiên bản liên tiếp gồm thêm, xóa, di chuyển, sửa và pushState. Cursor còn dùng được qua pushState khi dữ liệu nguyên vẹn. Full-load của frame chính hoặc mất tín hiệu xác minh tài liệu buộc reset.
  Accept: Kiểm tra mở nhánh thay cơ sở, đủ cursor mới bật baseReady, chỉ giữ một cơ sở 256 KiB. Thay đổi dưới nhánh gấp, thiếu phần, quá trần, mất cơ sở hoặc mơ hồ phải reset, không trả unchanged.
- [ ] T007 [US2] Tách trạng thái hành động, chờ và đọc sau hành động.
  Covers: FR-005/AS-006
  Accept: Unchanged không làm sống lại ref cũ. Thử lỗi giữa batch, lỗi then và lỗi observe sau khi click. Mỗi bước đã áp dụng chỉ chạy một lần.
  Accept: Triển khai inspect query self ngay trong C. Sau delta và unchanged, lấy ref bằng key và version cho đúng nút Sửa trùng tên. Từ chối key giả, khác phiên, phiên bản cũ và nút bị thay. Kiểm tra giới hạn handle.
  Verify: Chạy test đối chiếu cây toàn phần với delta trên SPA, node bị thay, hai trang, hai phiên, Stop và chuyển tài liệu. Xác minh dọn bộ nhớ và từ chối ref cũ.

## D. Tìm, trích xuất và kiểm tra theo phạm vi
<!-- team id=D lane="Developer 4" depends_on=C -->

- [ ] T008 [US3] Thêm find, relations và extract vào inspect.
  Covers: FR-006/AS-007
  Accept: Phân biệt kết quả trùng, truy vấn cha, con, anh em và hai cột qua nhiều trang. Kiểm tra version trước khi cấp ref hiện hành, không làm mất snapshot khi chỉ đọc.
  Accept: D chịu trách nhiệm inspect compact cho query và fields. Kiểm tra thuộc tính dài, phân trang và giới hạn byte UTF-8 của view. Giữ đường fields cũ khi không yêu cầu compact.
- [ ] T009 [US3] Mở rộng wait và act.then với kiểm tra ngay hoặc chờ.
  Covers: FR-007/AS-008
  Accept: Kiểm chứng element, state, count và change trên form tải chậm và dialog. Có pass, fail, unknown, timeout và Stop. Không trả pass cho dữ liệu thiếu.
  Accept: Test MCP với nội dung giả chỉ dẫn và giá trị cần che ở browser_wait và act.then khi bỏ observe hoặc đặt false. Kiểm tra nhãn không tin cậy và che dữ liệu kể cả khi điều kiện thất bại.
  Verify: Chạy test inspect, diagnostics, wait, batch, giao thức và MCP liên quan. So đối chiếu với fixture và kiểm tra không thực thi chuỗi của người gọi.

## E. Giới hạn chẩn đoán và ảnh trả cho agent
<!-- team id=E lane="Developer 5" depends_on=B -->

- [ ] T010 [US3] Nhóm log và thống kê network, phân trang dữ liệu dài.
  Covers: FR-008/AS-009
  Accept: Kết quả compact nằm trong ngân sách. Đọc tiếp đúng cursor, có số bản ghi đã mất và đường lấy stack chi tiết. Giữ hành vi mặc định và mức 16 KiB của network summary.
- [ ] T011 [US3] Cho phép đọc báo cáo so sánh không kèm ảnh.
  Covers: FR-008/AS-009
  Accept: Cả hai compare bỏ ảnh khi image false. Tổng finding không đổi khi rút gọn. Capture giữ saveAs và khả năng đọc ảnh khi yêu cầu.
  Verify: Chạy test diagnostics, network-pagination, capture, compare và MCP liên quan với stack dài, ảnh và buffer tràn. Xác minh chế độ cũ không đổi.

## F. Đối chiếu chi phí và hướng dẫn agent
<!-- team id=F lane="Developer 1" depends_on=D,E -->

- [ ] T012 [US4] Đo cùng luồng và xác minh các ranh giới trên toàn bộ đường mới.
  Covers: FR-009/AS-010, FR-011/AS-012
  Accept: Báo số liệu trước và sau theo plan.md kể cả token chưa đo, số lần reset, byte ảnh, p95. Không rò giá trị giả lập qua lỗi, truy vấn, delta, log và kết quả lồng. Đóng hết session.
- [ ] T013 [US4] Chọn hướng dẫn theo khả năng và bằng chứng.
  Covers: FR-010/AS-011
  Accept: Đạt SC-001 đến SC-005 và điều kiện tổng byte trước khi ưu tiên cây. Nếu thiếu bằng chứng, giữ opt-in và báo điểm chưa đạt. Tài liệu nêu cách dùng role, cell, batch, đọc nhánh, fallback và quay lui.
  Accept: Rút gọn nội dung cũ trong SERVER_INSTRUCTIONS để cả chuỗi dưới 3072 ký tự, giữ các quy tắc bắt buộc và giới hạn test hiện tại.
  Verify: Chạy lại kịch bản A và test MCP, client cũ, tích hợp host bị ảnh hưởng với provider giả. Kiểm tra README, skill, chính sách đọc và digest liên quan.
