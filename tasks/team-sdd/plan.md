# Kế hoạch SDD Engine v1 cho FaifoCode Team

Mục tiêu là để owner duyệt một thay đổi có thể kiểm thử trong Git, theo dõi
từng yêu cầu đến PR triển khai và biết chính xác khi nào đặc tả hiện hành
đã cập nhật. [ADR](../../docs/decisions/2026-12-26-team-spec-driven-planning.md)
ghi quyết định kiến trúc. [Mẫu lọc task](artifacts.md) quy định tập con
Markdown và kết quả kiểm thử. Đây là kế hoạch triển khai. Các chức năng bên
dưới chưa phát hành.

## Trải nghiệm và quyền quyết định

1. Khi tạo Team có Planning hoặc mở **New planning**, owner chọn **Standard**
   hoặc **Spec-driven**. Standard là mặc định ban đầu cho cả team cũ và mới.
   Nhớ lựa chọn gần nhất của từng team, cho đổi ở lần mở tiếp theo và giữ cố
   định trong vòng đang chạy. Standard giữ nguyên hành vi, không quét hoặc
   sinh file SDD kể cả khi repo đã có `openspec/`.
2. Với Spec-driven, leader đọc quy tắc dự án và spec hiện hành, hỏi owner
   những quyết định còn thiếu, rồi viết tài liệu trên nhánh Planning. Mỗi
   vòng chọn đúng một change. Owner duyệt và merge Planning PR theo
   [quy trình hiện hành](../../docs/team-planning-engine.md). Trong Planning,
   leader chỉ sửa tài liệu và không tạo task. Công việc đã chạy tuân theo
   cơ chế giữ và tiếp tục của Team.
3. Planning hiển thị từng tài liệu, phần thiếu, vị trí lỗi, việc cần làm tiếp
   và revision đã kiểm tra. Leader và reviewer đánh giá ý nghĩa, phạm vi,
   tính nhất quán của thiết kế và mức đủ của kiểm thử. Engine chỉ quyết định
   những điều có thể kiểm chứng bằng dữ liệu.
4. Sau khi xác minh merge, leader dùng luồng Team để tạo và giao một task cho
   mỗi deliverable. Developer và reviewer thấy đúng phần đặc tả đã duyệt.
   Team quyết định Ready và Done. Một task riêng sau cùng đề xuất cập nhật
   spec và lưu trữ change. Owner vẫn điều khiển Planning và quyền viết yêu cầu.

## Các trạng thái phải phân biệt

| Câu hỏi | Bằng chứng | Khi thiếu bằng chứng |
| --- | --- | --- |
| Có tài liệu chưa? | File hợp lệ về đường dẫn và loại tại snapshot đã chọn | Báo đường dẫn thiếu hoặc không đọc được |
| Có thể viết tiếp chưa? | Proposal hợp lệ mở specs và design song song. Cả hai hợp lệ mới mở tasks | Báo phụ thuộc đang chặn kể cả khi file sau đã tồn tại |
| Nội dung đã hợp lệ chưa? | Cú pháp, định danh, liên kết hai chiều, phụ thuộc và giới hạn đều qua kiểm tra | Chỉ rõ artifact, mục và cách sửa. Kiểm tra lại phần phụ thuộc khi đầu vào đổi |
| Đã duyệt bản nào? | Bằng chứng merge Planning PR đúng repo, nhánh, head và đích, kèm snapshot đọc từ merge commit | Giữ bản nháp tách biệt. Một PR đã merge nhưng sai nội dung vẫn chặn tạo task |
| Đã triển khai chưa? | Trạng thái task, nghiệm thu đúng head và xác minh merge theo Team | Không suy diễn từ file, checkbox, lời báo hoặc PR mới mở |
| Đã lưu trữ chưa? | PR hoàn tất đã được xác minh merge và cây tài liệu kết quả khớp | Giữ liên kết để tiếp tục hoặc xử lý xung đột |

## Năm PR triển khai sau khi kế hoạch này được merge

Mỗi hàng là một task, một nhánh và một PR vào `integration`. Các ký hiệu A–E
chỉ dùng trong kế hoạch. Mã T-n do Team cấp. Làn dự kiến có thể điều chỉnh
theo người sẵn sàng. C và D có thể chạy song song sau B. E tích hợp cả hai
và mở khả năng sử dụng khi toàn bộ luồng đã qua kiểm tra.

| PR | Làn | Phụ thuộc | Kết quả |
| --- | --- | --- | --- |
| A | Developer 1 | — | Đọc và kiểm tra artifact bằng C++/Qt |
| B | Developer 2 | A | Planning, nguồn phê duyệt và journal |
| C | Developer 1 | B | Tạo task có thể chạy lại và khôi phục ngữ cảnh |
| D | Developer 3 | B | Lựa chọn quy trình và tiến độ trên Qt |
| E | Developer 2 | C, D | Hoàn tất, archive và xác minh toàn luồng |

### A. Đọc đặc tả và kiểm tra liên kết

1. Đặt bộ đọc và quy tắc trong daemon Pro, tách khỏi điều phối agent và UI.
   Nhận snapshot chỉ đọc gồm đường dẫn tương đối và nội dung. Trả về cấu trúc
   có ID, phạm vi byte, vị trí lỗi và quan hệ giữa các artifact theo mẫu.
   Chạy được trong daemon headless. Không thêm phụ thuộc CLI, Python hoặc Node.
2. Dựng đồ thị phụ thuộc tài liệu, kiểm tra coverage hai chiều và tạo bản
   mô tả deliverable có thứ tự ổn định. Báo lỗi khi trùng ID, sai cặp
   requirement/scenario, thiếu bước xác minh, thiếu lane hoặc có chu trình.
   Không diễn giải nội dung chưa hiểu thành lệnh.
3. **Xác minh** bằng fixture đầy đủ và từng lỗi độc lập, gồm file thiếu,
   UTF-8, CRLF, code fence, giới hạn, đường dẫn không an toàn, đổi thứ tự,
   thêm/sửa/xóa requirement và giữ nguyên byte ngoài phạm vi chỉnh sửa.

### B. Gắn change với Planning và journal

1. Mở rộng hợp đồng hiện có bằng capability và trường tùy chọn riêng cho
   workflow. Giữ nghĩa của `planning_mode` và luồng cũ. Chỉ owner được chọn
   khi mở vòng. Client cũ bỏ qua trường mới, yêu cầu cũ không có lựa chọn
   dùng Standard và không xóa sở thích đã lưu. Không tự hạ cấp một yêu cầu
   Spec-driven rõ ràng khi daemon chưa hỗ trợ. Kiểm thử hợp đồng trước khi
   công bố capability ở E.
2. Cung cấp cho leader cách khai báo change, đọc trạng thái và kiểm tra lại
   tài liệu trong checkout Planning hiện hành qua Team. Ràng buộc theo actor,
   repo, vòng và revision. Trong sự kiện merge đã xác thực, lưu đầy đủ PR,
   head, merge commit, change, danh sách blob artifact và blob spec nền
   (kể cả dấu vắng mặt). Đọc trực tiếp từ Git theo merge commit. Đối chiếu
   với head được duyệt và chặn nếu nội dung liên quan đã khác. Không đọc
   thay bằng tip mới nhất hoặc file đang sửa. Thiếu object thì báo và cho
   thử lại cùng revision. Không lấy thông tin từ mô tả PR làm bằng chứng.
3. Phân biệt kết thúc thủ công, PR đóng, hủy, sai repo, fork, sai nhánh,
   sai head, phản hồi cũ và merge hợp lệ. Giữ hành vi kết thúc thủ công
   hiện có, không tự duyệt hoặc nhập bản nháp. Ghi trong journal để vòng
   mới không xóa liên kết cũ. Chặn nhập chồng cùng change đang hoạt động.
4. **Xác minh** trên Git tạm, host giả và journal thật qua mở lại, lỗi ghi,
   replay, client cũ, team cũ, Standard có sẵn thư mục OpenSpec và chuyển
   workflow giữa các vòng. Kiểm tra đường đọc và ghi qua protocol thật.

### C. Chuyển giao công việc và giữ đúng ngữ cảnh

1. Kiểm tra toàn bộ ánh xạ trước lần tạo đầu tiên. Chuyển deliverable thành
   task qua Team, ánh xạ lane và `depends_on` theo thứ tự tô pô ổn định,
   một checklist item thành step và thêm bước verify theo mẫu. Áp dụng
   giới hạn 12 bước, 20 tiêu chí mỗi task cùng mọi giới hạn hiện hành.
   Nếu `leader_writes_requirements` tắt, chờ owner nhập hoặc xác nhận qua
   thao tác dành cho user theo quy tắc Team. Leader không được ghi hộ.
   Kiểm tra lại quyền và liên kết trước khi giao, không cắt bớt tiêu chí.
2. Lưu khóa duy nhất theo team, repo, change, merge commit và ID deliverable.
   Ghi task và liên kết trong cùng giao dịch journal. Lưu liên kết từ
   requirement, scenario và item đến T-n, bước và tiêu chí. Khi chạy lại,
   dùng lại task đã có, chỉ tạo phần thiếu và không gửi lại assignment đã
   nhận. Dùng cơ chế phân công và hàng đợi Team hiện hữu. Nếu repo, spec,
   checklist hay ánh xạ task lệch thì dừng phần bị ảnh hưởng và nêu khác
   biệt để owner xử lý. Không tự ghi đè hay tạo task thay thế.
3. Cấp cho developer và reviewer cùng revision, đường dẫn tương đối, đoạn
   spec liên quan, tiêu chí, phụ thuộc và cách đọc bản đầy đủ đúng revision.
   Dựng lại từ journal và Git sau reset, restart hoặc đổi provider. Giới hạn
   kích thước ngữ cảnh, báo rõ khi không lấy được dữ liệu. Không cho lời
   nhắc trong tài liệu thay đổi quyền. Các task triển khai không sửa checklist.
4. **Xác minh** demo T-1/T-2, lane và thứ tự giao, quyền user-only, giới hạn
   tại ngưỡng và vượt ngưỡng, gián đoạn sau từng lần ghi hoặc giao, replay
   đồng thời, sửa task thủ công, reset và đổi provider bằng adapter giả.

### D. Trải nghiệm Planning trên desktop

1. Dùng thành phần Qt và token đang có ở New Team và New planning. Chỉ hiện
   lựa chọn khi Planning khả dụng và daemon công bố hỗ trợ. Giữ lựa chọn khi
   refresh, không lưu khi hủy. Phân biệt lựa chọn cho vòng sau với trạng thái
   vòng đang chạy. Giữ English UI và ngôn ngữ nội dung theo quy tắc Team.
2. Ngay trên Planning, hiển thị tiến độ proposal, specs, design, tasks và
   lỗi có thể xử lý. Ví dụ, khi thiếu scenario, chỉ đúng file và requirement
   cần bổ sung. Tách trạng thái duyệt khỏi tiến độ task và archive. Dùng
   dữ liệu daemon, giữ được bàn phím, focus, nội dung dài và trạng thái lỗi.
3. **Xác minh** qua New Team form, Team page và protocol giả lập daemon mới
   lẫn cũ. Chụp Qt thật ở chiều rộng hẹp và rộng, kiểm tra light, dark,
   follow system và các mức zoom theo #402. Giữ hành vi Standard và kiểm tra
   đổi workflow khi mở lại. Ghi bằng chứng giao diện vào PR.

### E. Cập nhật spec và lưu trữ qua một PR riêng

1. Chỉ cho tạo một task hoàn tất cho mỗi revision khi tất cả task triển khai
   đã Done với bằng chứng nghiệm thu và merge đúng head còn hiệu lực. Khóa
   định danh riêng, tách khỏi danh sách task triển khai để tránh tự phụ thuộc.
   Kiểm tra lại trước khi ghi và trước khi merge. Tôn trọng chính sách review,
   merge và quyền viết tiêu chí hiện hành cả ở bước này.
2. Trong worktree của task hoàn tất, so sánh lại artifact, spec nền và đích
   archive với snapshot đã ghi. Chuẩn bị tất cả thay đổi trước khi ghi. Chỉ
   đánh dấu các item có bằng chứng theo ID, áp delta vào đúng capability,
   giữ lịch sử theo mẫu và kiểm tra lại cả spec lẫn archive. Dừng khi có
   thay đổi ngoài dự kiến, đích đã tồn tại hoặc không bảo toàn được dữ liệu.
   Thử lại an toàn sau lỗi ghi một phần. Không ghi vào checkout của leader.
3. Đối chiếu lại đích integration trước khi nhập PR, kể cả khi có thay đổi
   song song. Khi base lệch, yêu cầu cập nhật và review lại head mới nếu
   cần. Chỉ ghi nhận đã archive sau khi xác minh merge của PR hoàn tất và
   nội dung tại merge commit. Lưu liên kết đến revision và đường dẫn mới.
4. **Xác minh** toàn luồng theo mẫu bằng repo Git tạm, journal thật, fake host
   và fake provider. Dừng sau T-1, để PR T-2 mở và thử archive sớm. Thử sai
   head, thiếu bằng chứng, sửa nền, trùng đích, mất dữ liệu khi ghi, restart
   và replay sau merge. Trường hợp thành công phải chỉ có hai task triển khai
   và một task hoàn tất, ba ô được đánh dấu, spec đúng, lịch sử còn nguyên.
   Công bố capability khi toàn bộ các điều kiện đạt.

## Điều kiện chung cho từng PR

- Đọc hướng dẫn trong repo, giữ ranh giới Pro và không thay đổi `core/`.
  Cập nhật tài liệu, ADR liên quan, hợp đồng protocol và ma trận test cùng
  thay đổi tương ứng. Ghi rõ tập con hỗ trợ và cách phục hồi khi bị chặn.
  Không mở rộng sang marketplace, workflow tùy biến, Spec Kit riêng hay
  tương thích toàn bộ CLI OpenSpec.
- Chạy kiểm thử tập trung và toàn bộ ma trận áp dụng trong
  [testing.md](../../docs/testing.md). Với thay đổi chung daemon/desktop hoặc
  build wiring, chạy full Pro build và suite. Bao gồm các nhóm Planning PR,
  protocol, checkout, task steps, agent tools, context reset, storage, Team
  page, acceptance, review, merge và Done theo phạm vi. Dùng fixture cục bộ,
  không tiêu quota provider. Format C++ và chạy `git diff --check`.
- Review độc lập các thay đổi về quyền, journal, ghi Git và xác minh merge.
  Ghi kết quả build, test, bằng chứng UI nếu có và giới hạn còn lại theo
  từng PR. Chỉ merge vào `integration` khi đủ điều kiện của Team. Việc phát
  hành, cài đặt và đưa integration lên nhánh khác nằm ngoài kế hoạch.
