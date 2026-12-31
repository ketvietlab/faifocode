# Implementation Plan: Cây ngữ nghĩa và chi phí Browser

## Summary

Đo trước, cung cấp một cây có thể thao tác, dùng lại cây để hỏi chi tiết và chỉ
đọc thay đổi. Đo lại cả luồng trước khi hướng dẫn agent ưu tiên cách mới.
[Đặc tả](spec.md) và [hợp đồng](contracts/observe.md) quy định kết quả quan sát được.
Mỗi nhóm trong [tasks.md](tasks.md) là một PR độc lập vào integration.

## Technical Context

Tại 461e24b78, browser.v0 dùng Node 22+, Playwright Chromium, JSON-RPC và MCP.
Observe thu node phẳng và chuỗi ARIA riêng. Summary mặc định lấy tối đa 150 node,
6000 ký tự ARIA và dừng thêm node gần 32000 byte. Open và Act có thể bỏ ARIA
sau bước tính ngân sách. Full giữ style. MCP có cả text và structuredContent.
Không suy ra số token bị tính hai lần từ việc thấy hai trường này.

Dùng chung quy tắc duyệt và lọc, tách bộ chọn bảng của view khỏi summary/full.
Tách mô-đun chiếu cây, phân trang và đối chiếu khỏi browser-service.mjs.
B sở hữu bộ cấp key bằng WeakMap cách ly của tài liệu, vòng đời JSHandle
riêng và cơ chế phân trang. C dùng lại để đối chiếu khi được hỏi và cấp
ref qua inspect self. Cơ sở giới hạn 256 KiB không giữ ElementHandle.
Phân biệt full-load với pushState theo ADR 0020. Nếu không xác minh được,
đọc mới. Ghi ADR về vòng đời định danh cùng PR cây.

## Constitution Check

Đã đối chiếu [quy ước](../../.specify/memory/constitution.md) và [AGENTS.md](../../AGENTS.md).
Chỉ tài liệu trong vòng này. Chủ dự án duyệt bằng merge. Sau đó Team dùng
đúng phiên bản đã duyệt, phân công theo lane và lưu bằng chứng theo từng ID.
Không thay quyền, liên kết Lite, ghi dữ liệu người dùng hoặc dùng quota.
Mỗi nhóm kiểm tra yêu cầu và reviewer kiểm tra lại ở PR tương ứng.

## Project Structure

- A đo tại apps/browser/test và scripts với fixture cục bộ. Ghi kết quả tổng hợp vào docs, không lưu nội dung phiên.
- B thêm view, schema và capabilities trong apps/browser/src, bảo toàn summary, full và tiêu đề transcript. C triển khai changes và inspect self. D sở hữu phần compact của inspect, các truy vấn còn lại và điều kiện chờ, gồm nhãn nội dung không tin cậy của MCP.
- E dùng cách tính byte của B để giới hạn chẩn đoán và ảnh, chạy song song với C và D. F chờ D và E rồi đối chiếu, cập nhật README, hướng dẫn MCP, skill, tài liệu test và hướng dẫn đọc của host nếu cần. Mỗi PR cập nhật tài liệu giao thức bị tác động.
- Giữ mã trình duyệt trong tiến trình Pro hiện có. Không thêm liên kết vào core, không thay preview, tab, giao diện, đóng gói, phiên đăng nhập hay quyền mạng. Upload, download, drag, resize và thao tác với frame khác nằm ngoài vòng này.

## Đo và quyết định triển khai

Dùng các trang cục bộ cố định gồm form nhỏ, bảng 250 hàng có tên trùng, danh sách
ảo, hộp thoại, SPA đảo hàng và trang phát sinh log dài. Có tiếng Việt, emoji,
chuỗi dài và văn bản giả ref. Cố định phiên bản Chromium, viewport, seed, bộ lọc
và đích cuối. Kịch bản bảng tìm hàng B ở cuối, mở, sửa và xác minh. Kịch bản
động chạy 20 lần cập nhật một hàng xen kẽ thêm, xóa, đổi thứ tự và kiểm tra
kết quả từng bước. Cho SPA đổi URL bằng pushState và dùng cùng cơ sở nối tiếp 20 lần.
Bảng có ít nhất ba ô và một nút mỗi hàng, đặt depth đủ để thấy nút. Đo riêng
trường hợp phải mở nhánh vì vượt giới hạn cơ sở. Đối chứng dùng summary với phân vùng hợp lý, batch, role,
cell và inspect khi đã biết đích. Hai phía phải lấy cùng thông tin, kể cả các
lần đọc tiếp. So cả phương án không Observe khi đã biết đích.

Đo ít nhất 10 lượt mỗi luồng mỗi phía sau khởi động thử. Báo trung vị, p95,
số call, số reset và lỗi. Đếm riêng byte schema một lần, tham số, content text,
structuredContent, JSON-RPC toàn phần, kích thước và pixel ảnh. SC-004 cộng
UTF-8 của mọi content text trả về trong luồng, kể cả lỗi và đọc tiếp. Không
cộng lại structuredContent vào số này. Báo thêm tổng schema, tham số và kết
quả để thấy chi phí dịch chuyển. Khi có tokenizer cục bộ ghi tên, phiên bản,
đầu vào và token tương ứng. Tách mô phỏng client chỉ đọc text với client giữ
cả hai. Thiếu tokenizer hoặc dữ liệu từ provider ghi rõ chưa đo, không quy
đổi byte thành số tiền. Không dùng tài khoản thật.

| Phạm vi kiểm kê MCP | Lệnh | Quyết định |
|---|---|---|
| Vòng đời | browser_capabilities, browser_create_session, browser_pages, browser_close_page, browser_close_session, browser_close_all_sessions | Đo metadata, giữ vòng đời và dọn dẹp của host |
| Đăng nhập và HTTP | browser_save_login, browser_logins, browser_forget_login, browser_session_request | Fixture tổng hợp, giữ giới hạn dữ liệu |
| Trang | browser_open, browser_observe, browser_act, browser_wait, browser_inspect | Đo độc lập và lồng nhau, dùng cây khi cần |
| Chẩn đoán | browser_logs, browser_network | Đo mặc định, bộ lọc và đọc tiếp |
| Hình ảnh | browser_capture, visual_compare, visual_compare_native | Tách báo cáo và ảnh, đo cả khi bỏ ảnh |

## Quality gates

Mỗi PR chạy test liên quan theo docs/testing.md, kiểm tra digest runtime nếu bị
ảnh hưởng, git diff --check, kiểm tra biên cây công khai và bí mật. Dùng fixture
giả, đóng session kể cả khi lỗi. Đo hiệu năng riêng. Với thay đổi host chạy
thêm test tích hợp liên quan bằng provider giả. Kiểm tra toàn bộ ở CI promotion.

Chỉ ưu tiên view trong hướng dẫn agent khi SC-001 đến SC-005 đạt, không sai đích,
không tăng tổng byte văn bản gồm schema và tham số trên hai luồng chính và có
báo cáo độ trễ. Nếu không đạt, giữ opt-in, báo phần thiếu và sửa trước khi
tuyên bố hoàn thành. Khôi phục hướng dẫn summary để quay lui, vẫn đọc được
client cũ. Không thay mặc định JSON-RPC/MCP ngầm. Không thêm lệnh MCP mới.
Rút gọn hướng dẫn MCP hiện hữu trước khi thêm nội dung. Giữ giới hạn dưới
3072 ký tự và mọi quy tắc an toàn, dọn dẹp phiên và xử lý ref cũ.
