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
    k3 row
      k4 rowheader label="An"
      k5 cell
        k6 [s42:n1] button "Sửa"
    k7 row
      k8 rowheader label="Bình"
      k9 cell
        k10 [s42:n2] button "Sửa" disabled
    … more
```

- tree giữ nhánh ngữ nghĩa, outline dừng ở nhóm có tên, interactive giữ phần tử tương tác và tổ tiên cần thiết. subtree xác minh rootKey và baseVersion của lần đọc hiện hành rồi dùng nhánh đó làm phạm vi riêng. changes tham chiếu cơ sở theo quy tắc bên dưới.
- Xác định cha khi duyệt DOM và shadow root mở theo thứ tự xác định. Bỏ wrapper vô danh, giữ landmark, tiêu đề, nhóm có tên, hộp thoại, bảng, hàng, ô, danh sách và phần tử tương tác. Không suy ra cha chỉ từ tọa độ hoặc vị trí chuỗi ARIA. Không nối nhầm qua slot, không nhân đôi nội dung hậu duệ. Nêu rõ giới hạn với iframe, shadow root đóng và hàng ảo chưa render.
- Chỉ view dùng bộ chọn bổ sung cho tr, th, td và các vai trò bảng tương ứng. Trong bảng dữ liệu, tr là row, td là cell, th theo hàng/cột là rowheader/columnheader. Tôn trọng vai trò tường minh hợp lệ. Không đổi INTERESTING_SELECTOR, cách đặt tên hay thứ tự cấp 150 chỗ mặc định của summary và đường full.
- Hàng mang các ô con. Không ghép chữ của cả hàng thành tên rút gọn. Trên hàng chỉ hiện label nếu có nhãn tác giả. Trên ô dùng nhãn tác giả hoặc chữ còn lại sau khi bỏ các hậu duệ đã có dòng riêng. Các label này chỉ để đọc, kể cả khi hàng ARIA có tên truy cập là “An Sửa”. Dùng ref cho nút thuộc đúng hàng, hoặc cell theo quy tắc đích hiện hành. Chỉ dùng role/name khi biết tên truy cập thật, duy nhất trong phạm vi. Không tự chuyển label hay tên suy đoán thành đích exact.
- Giữ quy tắc trạng thái, vùng loại trừ và visibleOnly hiện có. Với tổ tiên ngoài vùng chỉ giữ ngữ cảnh cần thiết được phép. Không lặp ariaSnapshot, styles, bounds hoặc mảng nodes trong view. inspect và visual_compare vẫn đọc bằng chứng gốc. Giữ page.title và visibleNodeCount ở cấp ngoài của kết quả quan sát cho dòng hoạt động. Đếm node khớp trước khi phân trang, phân biệt với số dòng trả về.
- Tên được trích dẫn và escape ký tự điều khiển, xuống dòng và dấu nháy. Văn bản trang không thể tạo dòng lệnh hay ref mới. Chỉ cấp ref từ handle đã xác minh. Giữ nhãn nội dung không tin cậy ở MCP kể cả khi lồng trong kết quả thao tác.
- Mặc định depth 4, gốc ở mức 0, tối đa 32. maxBytes từ 1024 đến 32000, mặc định 8192. Đếm UTF-8 của JSON phần view, kể cả metadata, cursor và escape. Đo cả vỏ MCP riêng. Không cắt giữa ký tự hay dòng. Nếu riêng một tên quá dài, rút ngắn có cờ, cho đọc chi tiết qua inspect. Trả lỗi nhỏ nếu metadata tối thiểu không vừa.
- Trả version, snapshotId, truncated và nguyên nhân. Nhánh gấp có key để mở. Với giới hạn byte hoặc số dòng, nextCursor tiếp tục theo thứ tự duyệt, kèm ngữ cảnh cha không tính lại vào kết quả. Mỗi phần trả tối đa 1000 node, mặc định 150. Lượt duyệt view xử lý tối đa 4096 node ngữ nghĩa trong phạm vi, dùng thêm tín hiệu có phần vượt trần. Khi vượt trần, trả truncated, lý do và yêu cầu thu hẹp phạm vi. Không trả tổng giả chính xác, ghi rõ visibleNodeCount là cận dưới nếu chưa đếm hết. Giới hạn cũ của summary/full không đổi.
- Giữ tối đa 1000 ElementHandle cho đích thao tác trên mỗi trang trình duyệt, chỉ cho snapshot hiện hành. Khi đọc tiếp, duyệt lại và bỏ qua phần trước bằng định danh và thứ tự, không giữ handle cho mọi hàng. Giải phóng handle cũ trước khi cấp lô mới. Mỗi phần có snapshotId mới làm hết hạn ref phần trước, kể cả khi version của cây không đổi.
- Cursor đục gắn với session, trang, tài liệu, phiên bản, phạm vi và bộ lọc. Chỉ dùng tiếp nếu thứ tự, định danh và nội dung đã lọc của toàn phạm vi còn khớp. Khi khác, từ chối cursor và yêu cầu đọc mới. Thuật toán kiểm tra phải phát hiện cả thay đổi ngoài phần đã trả.

## Thay đổi và hành động

### Danh tính trong một tài liệu

Key dùng để đối chiếu, không dùng trực tiếp làm target. Key và version có
phạm vi phiên, trang và thế hệ tài liệu, không trùng giữa các phạm vi. Các mã
ngắn trong ví dụ chỉ để minh họa. B tạo một WeakMap riêng ánh xạ đối tượng
DOM tới số thứ tự không tái sử dụng trong đời tài liệu. Worker
giữ đúng một JSHandle tới bộ cấp key đóng kín trên mỗi trang có view, độc lập
với các ElementHandle của snapshot. Bảng chỉ giữ khóa yếu, không có ánh xạ
ngược giữ sống node. Không gắn dữ liệu lên window, DOM hay thuộc tính trang.
Không tin key do trang khai báo. Bảo vệ bộ cấp key trước mã trang thay đổi
WeakMap hoặc phương thức của nó bằng ngữ cảnh thực thi cách ly. Nếu mất ngữ cảnh
hoặc không thể xác minh cùng phần tử thì hủy thế hệ key, từ chối đích cũ và
đọc mới. Kiểm tra lại cha và ngữ nghĩa, không ghép chỉ vì trùng tên hay test id.

Theo [ADR 0020](../../../docs/decisions/0020-browser-page-diagnostics.md),
dùng full-load của CDP Page.frameNavigated ở frame chính làm mốc tài liệu.
Hủy cơ sở, cursor và JSHandle khi đổi tài liệu, Stop, đóng trang hay session.
Page.navigatedWithinDocument (kể cả pushState) giữ mốc tài liệu, cho phép
đối chiếu lại cây và cursor. Nếu không phân biệt được loại điều hướng thì
hủy như full-load. Không lấy documentRevision hay invalidate() làm đồng hồ
cho cây. Vẫn hủy ref thao tác theo quy tắc cũ và từ chối snapshot nếu điều
hướng chen vào lúc đọc. Không theo dõi nền, không ghi journal.

### Khi nào được ghép thay đổi

Mỗi trang chỉ giữ một cơ sở đã che, tối đa 256 KiB JSON UTF-8 không chứa
handle hoặc ref. Dùng cùng một chỗ lưu cho bản đang gom và bản hoàn chỉnh.

1. Bắt đầu tree, subtree hay reset sẽ thay cơ sở cũ. Với subtree, kiểm tra key trước khi thay, độ sâu tính từ gốc nhánh. Cơ sở mới chỉ đại diện nhánh đó. Không tự ghép nhánh vào cây cha. Outline và interactive chỉ dùng để định hướng, không tạo cơ sở hoặc ghi đè cơ sở hoàn chỉnh.
2. Chỉ đánh dấu baseReady khi đã trả hết cùng một phiên bản tree hoặc subtree qua chuỗi cursor liên tục, không còn nhánh gấp theo depth, nội dung cắt mất, phần vượt trần node hoặc vượt 256 KiB. Ngân sách từng phần không chặn việc tích lũy nhiều phần. Khi chưa đủ, trả baseReady=false và lý do, gợi ý đọc tiếp, tăng depth hoặc chọn nhánh nhỏ hơn. Vẫn cho duyệt qua cursor khi quá 256 KiB bằng dấu kiểm tra toàn phạm vi, không lưu cây quá trần.
3. changes đòi đúng baseVersion, tài liệu, gốc, phạm vi và bộ lọc. Duyệt lại toàn bộ phạm vi, kể cả phần ngoài trang kết quả đầu. Nếu bên nào thiếu, kể cả khi có thay đổi trong nhánh gấp, trả reset, tuyệt đối không trả unchanged. Gốc nhánh biến mất thì báo mất gốc, yêu cầu chọn lại, không tự mở rộng phạm vi.
4. Sau delta hoặc unchanged, cây kết quả đã kiểm chứng thay cơ sở nguyên tử và version trả về là baseVersion của lần tiếp theo. Nếu đọc thất bại, không công bố version mới. Với reset, chỉ dùng được phiên bản mới khi thỏa bước 2.

Khi còn gốc hợp lệ, phản hồi changes có baseVersion, version, snapshotId và
một trong các kết quả sau. Nếu mất gốc, trả lỗi có kiểu và không cấp ref.

- unchanged nếu nội dung ngữ nghĩa không đổi.
- delta với thao tác remove theo thứ tự con trước cha, insert cha trước con, move có cha và vị trí, update có trường thay thế. Nếu ghép không duy nhất, trả reset.
- reset kèm lý do và cây mới có giới hạn khi thiếu cơ sở, đổi phạm vi, thay tài liệu, không chắc nhận dạng, delta vượt ngân sách hoặc lớn hơn cây mới. Không áp dụng một phần delta.

Hành động làm hết hiệu lực ref cũ ngay cả khi kết quả là unchanged. Trả ref mới
cho mục thao tác thay đổi. Với mục không đổi, bỏ ref cũ và lấy lại qua inspect
theo key hiện hành hoặc dùng role/name hay cell khi duy nhất. Khi so sánh cây
bỏ qua ref tạm, giữ key, thứ tự, cha, tên, trạng thái và nội dung. Tách kết quả
actions, then và observation. Nếu chỉ bước đọc thất bại, chỉ đọc lại. Giữ trần
10 bước, giới hạn điều hướng, kiểm tra lại đích, chính sách origin và Stop.

## Truy vấn và chẩn đoán

- Ngay từ nhóm C, browser_inspect nhận `{"query":{"type":"self","key":"k6","version":"v8"}}` bên cạnh ID phiên và trang. Tách query khỏi selector/target kiểu cũ. Với key trong cây hiện hành, xác minh lại cùng tài liệu, phần tử, ngữ cảnh, trạng thái và phiên bản. Nếu còn hợp lệ, trả snapshotId hiện hành và ref cho phần tử thao tác được, kể cả sau unchanged. Không thay snapshot. Khi hết chỗ cho handle, yêu cầu đọc nhánh mới. Với key cũ, giả, bị thay hoặc khác phiên, không trả ref và không chọn theo tên thay thế.
- Nhóm D hoàn thiện inspect compact cho cả query và fields khi yêu cầu. find nhận scope, role, name và exact. relations nhận key, version và parent, children hoặc siblings. extract nhận bảng, danh sách cột và số hàng. Trùng đích trả danh sách có ngữ cảnh, không tự chọn. Cùng quy tắc cursor và ngân sách như view, bao gồm text, thuộc tính và chi tiết bị cắt.
- browser_wait và act.then nhận điều kiện element, state, count và change theo phạm vi. Dùng role dialog cho hộp thoại. Chế độ kiểm tra ngay không đợi, trả pass, fail hoặc unknown kèm giá trị mong đợi và thực tế đã che. Timeout, Stop, stale và dữ liệu thiếu không thành pass. Không chạy mã do agent cung cấp. Gắn nhãn nội dung trang không tin cậy ở MCP cho kết quả điều kiện mới của browser_wait và browser_act có then, kể cả khi observe vắng hoặc false. Che dữ liệu trước khi xuất cả text và structuredContent, kể cả thông báo thất bại.
- logs thêm dạng nhóm theo loại, mức và thông báo đã che, có mẫu, số lần và đường đọc chi tiết. network giữ phân trang 16 KiB, thêm thống kê lọc theo trạng thái và loại. Cả hai giữ since, cursor, hasMore, dropped. Chỉ tiến cursor qua dữ liệu đã tính. Nhánh compact của logs, inspect và compare dùng cùng ngân sách view, kể cả stack và matching. Khi rút gọn, giữ tổng số và đường lấy chi tiết.
- capture giữ image:false và saveAs. Hai lệnh compare hỗ trợ image:false và trả thống kê trước, chi tiết khi yêu cầu. Ghi riêng byte ảnh và số pixel. Không đổi mặc định của client cũ hoặc thời gian tồn tại artifact.
