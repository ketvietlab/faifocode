# Feature Specification: Đọc trang theo cây ngữ nghĩa trong FaifoCode Browser

Vòng 2 · Đề xuất cho chủ dự án. Kế thừa [ADR 0017](../../docs/decisions/0017-lean-agent-reads.md)
và [vòng xem trình duyệt](../002-agent-browser-tab-watch/spec.md).

## Clarifications

Người dùng muốn nhìn rõ quan hệ cha–con, chi phí Observe và tác động trên toàn bộ lệnh.
Phạm vi đề xuất là các lần đọc và tương tác của agent. Việc duyệt PR quyết định
phạm vi và các ngưỡng thử nghiệm dưới đây. Không có kết quả đo token thực tế ở bước lập kế hoạch.
Không thay giao diện xem trực tiếp hay cách người dùng điều khiển Chrome.

## User Scenarios & Testing

### User Story 1 - Chọn đúng phần tử trong ngữ cảnh (Priority: P1)

Người dùng muốn agent phân biệt các nút cùng tên. Test independently bằng trang cục bộ có hai hàng, hai nút Sửa và một hộp thoại.

- AS-001 Khi yêu cầu cây, agent thấy nút Sửa dưới đúng hàng và tên bảng, trạng thái và ref trên cùng dòng. Chọn nút hàng B chỉ mở hộp thoại B.
- AS-002 Khi giới hạn độ sâu hoặc dung lượng, agent thấy nhánh bị rút gọn và mở tiếp được nhánh B. Không phải đọc lại mọi hàng phía trước.
- AS-003 Khi mở trang hoặc thao tác kèm yêu cầu cây, agent nhận cùng định dạng như Observe độc lập. Client cũ vẫn đọc được summary, full và so sánh ảnh.

### User Story 2 - Chỉ đọc phần vừa thay đổi (Priority: P1)

Người dùng muốn agent theo dõi một thao tác mà không mất ngữ cảnh. Test independently bằng trang động thêm, xóa, đổi thứ tự hàng và thay tài liệu.

- AS-004 Sau khi sửa B, agent nhận phần đổi của B và thông báo thành công. Qua 20 lần cập nhật liên tiếp kể cả pushState, ghép với cây trước cho kết quả tương đương lần đọc mới cùng phạm vi.
- AS-005 Khi trang thay tài liệu, thay nút bằng nút giống hệt, thiếu bản gốc hoặc đổi bộ lọc, agent nhận cây mới nếu không thể ghép chắc chắn. Ref hết hạn không gây ra hành động.
- AS-006 Khi phạm vi đã đọc đủ và không đổi, trả xác nhận ngắn. Agent lấy lại ref của nút trùng tên bằng key hiện hành. Khi một bước trong nhóm thất bại, agent biết bước nào đã chạy và không chạy lại bước đó để lấy trạng thái.

### User Story 3 - Hỏi đúng thông tin cần dùng (Priority: P2)

Người dùng muốn tìm hàng, lấy vài cột và kiểm tra kết quả. Test independently bằng bảng phân trang và form tải chậm.

- AS-007 Tìm theo phạm vi, role và tên phân biệt được kết quả trùng. Agent xem cha, anh em hoặc con trực tiếp và trích hai cột với phân trang.
- AS-008 Chờ nút Lưu khả dụng, kiểm tra số dòng và trạng thái nút. Điều kiện sai trả kết quả đối chiếu gọn. Dữ liệu chưa đủ không được coi như đạt.
- AS-009 Trang sinh nhiều lỗi và request. Agent xem nhóm lỗi, lấy chi tiết có giới hạn và đọc tiếp mà không bỏ qua lỗi. Khi chỉ lưu ảnh hoặc xem thống kê so sánh, agent không nhận ảnh.

### User Story 4 - Biết chi phí và giữ tương thích (Priority: P1)

Người dùng muốn đo chi phí của cả luồng. Test independently bằng cùng kịch bản qua MCP với client giả lập, không gọi nhà cung cấp.

- AS-010 Với cả 20 lệnh, báo cáo tách schema, tham số, các bản dữ liệu trả về và ảnh. Chỉ ghi token thực đo khi biết tokenizer và đầu vào.
- AS-011 Các luồng đọc, sửa và kiểm tra cho cùng kết quả trước và sau. Khi không hỗ trợ tính năng mới, agent dùng giao thức cũ.
- AS-012 Dữ liệu nhạy cảm giả lập, nội dung trang giả làm chỉ dẫn, Stop, đóng trang và hai session đồng thời đều tuân theo các ranh giới hiện hành.

## Requirements

### Functional Requirements

- FR-001 [US1] Tạo một cây ngữ nghĩa có tên, vai trò, trạng thái, đường dẫn cha và ref thao tác. Covers AS-001.
- FR-002 [US1] Hỗ trợ chế độ tổng quan, tương tác, đọc nhánh, giới hạn và đọc tiếp có kiểm tra phiên bản. Covers AS-002.
- FR-003 [US1] Dùng cùng cách xuất cây cho observe, open và act, giữ nguyên đường đọc cũ và bằng chứng chi tiết. Covers AS-003.
- FR-004 [US2] Tính thay đổi theo yêu cầu, kiểm tra bản gốc, khôi phục bằng cây mới và giữ hiệu lực ref trong đúng snapshot. Covers AS-004, AS-005.
- FR-005 [US2] Trả trạng thái không đổi và kết quả từng bước, cấp lại ref theo key đã xác minh, tách lỗi đọc sau thao tác khỏi lỗi thao tác. Covers AS-006.
- FR-006 [US3] Tìm, duyệt quan hệ và trích dữ liệu có giới hạn bằng truy vấn khai báo. Covers AS-007.
- FR-007 [US3] Chờ hoặc kiểm tra ngay điều kiện có kiểu, giới hạn thời gian và trả bằng chứng nhỏ. Covers AS-008.
- FR-008 [US3] Giới hạn kết quả chẩn đoán, hỗ trợ đọc tiếp và cho phép bỏ ảnh so sánh. Covers AS-009.
- FR-009 [US4] Đo đường truyền và chi phí quan sát được bằng bộ dữ liệu cố định, công bố phương pháp và giới hạn. Covers AS-010.
- FR-010 [US4] Đối chiếu kết quả, đo lại và chỉ ưu tiên định dạng mới cho agent đủ khả năng khi vượt ngưỡng. Covers AS-011.
- FR-011 [US4] Giữ chính sách origin, dữ liệu không tin cậy, che bí mật, vòng đời session, Stop và giới hạn tài nguyên trên mọi đường đọc. Covers AS-012.

## Success Criteria

- SC-001 Chọn đúng hàng trong 100/100 lần đảo thứ tự xác định trước. Mỗi trang kết quả nằm trong ngân sách, duyệt hết dữ liệu tĩnh không trùng hoặc thiếu, bộ kiểm thử client cũ vẫn đạt. FR-001, FR-002, FR-003.
- SC-002 Chuỗi 20 thay đổi nhỏ trong phạm vi đầy đủ ghép đúng ở từng bước, không reset do pushState. Không báo unchanged cho cây còn nhánh gấp. Không có hành động dùng ref cũ, thao tác lặp hoặc chọn nhầm khi bản gốc mất hiệu lực. FR-004, FR-005.
- SC-003 Kết quả truy vấn và kiểm tra khớp dữ liệu mẫu. Đọc hết log và request còn trong bộ đệm, báo phần đã mất và xác nhận không gửi ảnh khi tắt. FR-006, FR-007, FR-008.
- SC-004 Báo cáo đủ 20 lệnh, 11 thao tác và 4 kiểu chờ hiện hành. Trên từng luồng bảng và trang động, trung vị tổng byte văn bản kết quả giảm ít nhất 50% so với summary với cùng kết quả nghiệp vụ. FR-009, FR-010.
- SC-005 Không lộ giá trị mẫu được bảo vệ qua đường mới, không dùng được dữ liệu chéo session, không còn handle sau đóng. FR-011.

Xem [kế hoạch](plan.md), [hợp đồng](contracts/observe.md), [các bước](tasks.md) và [kiểm tra yêu cầu](checklists/requirements.md).
