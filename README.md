<div align="center">

# Vòng tay theo dõi sức khỏe ESP32

**Theo dõi tín hiệu sinh lý tại cổ tay và gửi cảnh báo khi có dấu hiệu té ngã**

[Cài đặt](#cài-đặt-trên-máy-mới) · [Nguyên mẫu](#nguyên-mẫu) · [Kết quả thử nghiệm](#kết-quả-thử-nghiệm) · [Kiến trúc hệ thống](#kiến-trúc-hệ-thống) · [Kết nối](#kết-nối) · [Kế hoạch kiểm thử](#kế-hoạch-kiểm-thử)

<img src="docs/images/vong_deo_2.jpg" width="47%" alt="Góc nghiêng của vòng tay với màn hình OLED và bo mạch ESP32 đang hoạt động">
<img src="docs/images/vong_deo_1.jpg" width="47%" alt="Mặt trước vòng tay hiển thị trạng thái chờ đeo, giờ và địa chỉ IP nội bộ">

*Nguyên mẫu sau khi lắp ráp. Ở chế độ chờ đeo, màn hình hiển thị giờ, kết nối Wi-Fi và địa chỉ truy cập trên mạng nội bộ.*

</div>

## Cài đặt trên máy mới

| Tài liệu Word | Nội dung |
| --- | --- |
| [01 · Cài đặt ESP32 trên máy Windows mới](docs/01-Cai-dat-ESP32-tren-may-moi.docx?raw=1) | Tải dự án, cài Arduino IDE, chọn bo, nạp qua USB và ghép nối trình duyệt. |
| [02 · Cấu hình Telegram Bot và Google Sheets](docs/02-Telegram-Bot-va-Google-Sheets.docx?raw=1) | Tạo bot, lấy Chat ID, triển khai Apps Script và kiểm tra từng dịch vụ. |

**Lần đầu cài đặt**, đọc mục 1–4 của tài liệu 01 và sao chép [secrets.example.h](VongDeoESP32/secrets.example.h) thành `secrets.h` trong cùng thư mục. Nếu cần nhận cảnh báo hoặc lưu dữ liệu, làm tiếp tài liệu 02 trước khi nạp. Nếu chỉ thử Wi-Fi, điền tên mạng và mật khẩu rồi chuyển thẳng đến mục 5 của tài liệu 01.

- [Firmware ESP32](VongDeoESP32/VongDeoESP32.ino) đã biên dịch với Arduino ESP32 3.2.0, U8g2 2.36.19, ArduinoJson 7.4.3 và UniversalTelegramBot 1.3.0.
- [Công cụ lấy Chat ID](tools/Get-ChatId.ps1) dùng PowerShell trên Windows cho cuộc trò chuyện riêng với bot.
- [Google Apps Script](google_apps_script/Code.gs) đọc `SHEET_ID` và `SHEET_KEY` từ **Script Properties**. Chọn hàm `testWrite` để ghi một dòng thử trước khi triển khai.

> [!CAUTION]
> Giữ riêng tệp `secrets.h`, bản firmware đã nạp khóa và quyền truy cập bảng tính. Chỉ ghép nối vòng trên mạng Wi-Fi tin cậy.

## Nguyên mẫu

Vòng tay dùng bốn cảm biến để theo dõi nhịp tim, ước tính SpO₂, ghi nhận nhiệt độ da, phản ứng điện da và chuyển động của cổ tay. **ESP32 xử lý tín hiệu ngay trên vòng** nên thiết bị vẫn có thể đo và hiển thị kết quả khi mất Wi-Fi.

| Nhu cầu | Cách hệ thống đáp ứng |
| --- | --- |
| Xem nhanh trên cổ tay | Màn hình OLED hiển thị chỉ số và trạng thái đo. |
| Theo dõi trên điện thoại hoặc máy tính | Trình duyệt nhận dữ liệu mỗi giây qua WebSocket trong cùng mạng Wi-Fi. |
| Xem lại một phiên đo | Google Sheets lưu giá trị trung vị của từng khoảng 10 giây. |
| Nhận cảnh báo từ xa | Bot Telegram gửi thời điểm xảy ra sự kiện, mã thiết bị và góc thay đổi hướng cổ tay khi nghi ngờ té ngã. |

> [!IMPORTANT]
> Nguyên mẫu phục vụ nghiên cứu và học tập. Các chỉ số chưa được kiểm định lâm sàng. Không dùng kết quả để chẩn đoán hoặc dựa hoàn toàn vào vòng trong tình huống khẩn cấp.

## Kết quả thử nghiệm

### Chất lượng dữ liệu khi ngồi nghỉ

Ảnh dưới đây trích **11 dòng** từ nhật ký của thiết bị `vong01` ngày 25/12/2026. Trong đó, **8 dòng** có đủ nhịp tim và SpO₂. Ba dòng còn lại thiếu cả hai chỉ số.

![Trích đoạn Google Sheets với các cột thời gian, mã vòng, nhịp tim, SpO₂ và điện áp GSR](docs/images/google_sheets.png)

| Đại lượng | Khoảng giá trị trong ảnh | Số dòng có dữ liệu |
| --- | ---: | ---: |
| Nhịp tim | 61–67 nhịp/phút | 8/11 |
| SpO₂ ước tính | 99–100% | 8/11 |
| Điện áp đầu ra của cảm biến GSR | 2118–2139 mV | 11/11 |

Khi không có đoạn tín hiệu quang nào đạt yêu cầu trong 10 giây, vòng để trống ô nhịp tim và SpO₂. Kênh GSR vẫn ghi dữ liệu độc lập. Các con số trên chỉ mô tả phần nhật ký trong ảnh. Để xác định sai số, cần đối chiếu từng lần đo với thiết bị tham chiếu tại cùng thời điểm.

### Cảnh báo khi nghi ngờ té ngã

<table>
<tr>
<td width="30%" align="center">
<img src="docs/images/telegram.jpg" width="200" alt="Tin nhắn cảnh báo từ vòng vong01 trên Telegram, trong đó có sự kiện đổi hướng cổ tay 3 độ">
</td>
<td valign="top">

**Trong một buổi ngồi làm việc, vòng gửi 6 cảnh báo nhầm ở mức nhạy cao nhất.**

Một tin nhắn trong ảnh ghi nhận cổ tay chỉ đổi hướng **3°**. Ở mức nhạy 3, thuật toán có thể kích hoạt khi phát hiện va đập rồi cổ tay đứng yên trong một giây, kể cả khi góc thay đổi rất nhỏ.

Ở mức nhạy 1, thuật toán yêu cầu cổ tay đứng yên trong hai giây và kiểm tra thêm góc đổi hướng. Đây là cấu hình cần thử tiếp để đánh giá khả năng giảm báo nhầm và nguy cơ bỏ sót.

[**Xem lưu đồ phát hiện té ngã ở mức 1**](docs/images/te_nga.png)

</td>
</tr>
</table>

## Kiến trúc hệ thống

![Sơ đồ khối từ cảm biến và nguồn qua ESP32 đến màn hình, trình duyệt, Google Sheets và Telegram](docs/images/so_do_khoi.png)

### Phần cứng

Ba cảm biến số và màn hình OLED dùng chung bus I²C 100 kHz. Trên bo mạch này, **SDA nối GPIO22** và **SCL nối GPIO21**. Cảm biến GSR sử dụng một kênh ADC riêng.

| Linh kiện | Vai trò | Giao tiếp |
| --- | --- | --- |
| MAX30102 | Thu tín hiệu quang đỏ và hồng ngoại để tính nhịp tim và ước tính SpO₂ | I²C `0x57` |
| MAX30205 | Đo nhiệt độ bề mặt da | I²C `0x48` |
| MPU6050 | Đo gia tốc ba trục để nhận biết va đập và chuyển động | I²C `0x68` |
| Grove GSR | Đo biến thiên điện áp tại điện cực tiếp xúc với da | ADC1 `GPIO34` |
| OLED SH1106 1,3″ | Hiển thị kết quả trên màn hình 128 × 64 điểm ảnh | I²C `0x3C` |
| LiPo 3,7 V và PowerBoost 1000C | Cấp nguồn cho ESP32-WROOM-32 DevKit | 5 V qua `VIN` |

<details>
<summary><b>Sơ đồ nguyên lý và chân kết nối</b></summary>

![Sơ đồ nguyên lý của mạch nguồn, ESP32, bốn cảm biến và màn hình OLED](docs/images/so_do_nguyen_ly.png)

</details>

### Xử lý tín hiệu

**Nhịp tim và SpO₂.** Sau khi nhận biết người dùng đeo vòng, ESP32 điều chỉnh dòng LED theo mức tín hiệu thu được. Bộ xử lý phân tích từng đoạn tín hiệu quang dài 2,5–4 giây ở tốc độ 100 mẫu/giây. Khi cổ tay chuyển động mạnh hoặc tín hiệu quá yếu, thuật toán loại đoạn đo đó trước khi tổng hợp kết quả.

**Nhiệt độ và phản ứng điện da.** Hai cảm biến cần thời gian ổn định khác nhau. Vòng dùng 60 giây đầu để xác lập mức nền GSR và chờ 3 phút để cảm biến nhiệt độ ổn định sau khi đeo.

<details>
<summary><b>Lưu đồ xử lý tín hiệu quang (PPG)</b></summary>

![Các bước nhận biết tiếp xúc, điều chỉnh LED, lọc tín hiệu, tìm đỉnh và đánh giá chất lượng phép đo](docs/images/xu_ly_ppg.png)

</details>

### Phân chia tác vụ và lưu dữ liệu

FreeRTOS phân công nhân 1 đọc cảm biến và đánh giá điều kiện cảnh báo. Nhân 0 cập nhật màn hình và xử lý kết nối mạng. Cách phân chia này giúp vòng tiếp tục lấy mẫu trong lúc gửi dữ liệu.

Mỗi phút, ESP32 gửi một lô bản ghi đến Google Sheets qua Google Apps Script. Nếu mất mạng, bộ đệm RAM giữ tối đa **180 bản ghi**, tương đương **30 phút**. Dữ liệu chưa gửi sẽ mất nếu thiết bị mất nguồn.

<details>
<summary><b>Sơ đồ tác vụ FreeRTOS và hàng đợi dữ liệu</b></summary>

![Phân bố tác vụ trên hai nhân ESP32 và đường truyền dữ liệu qua hàng đợi, bộ đệm](docs/images/kien_truc_phan_mem.png)

</details>

## Kết nối

1. Kết nối điện thoại hoặc máy tính với cùng mạng Wi-Fi mà vòng đang sử dụng.
2. Mở trình duyệt và nhập địa chỉ trên OLED theo dạng `http://<địa-chỉ-IP>`. Địa chỉ có thể thay đổi sau mỗi lần kết nối.
3. Chọn **Nhận mã trên vòng**, sau đó nhập mã gồm 6 chữ số hiển thị trên OLED.

<p align="center">
  <img src="docs/images/trang_web.png" width="720" alt="Giao diện ghép nối đang tìm vòng đeo trên mạng Wi-Fi">
  <br>
  <sub>Trang ghép nối do ESP32 cung cấp trong mạng nội bộ.</sub>
</p>

Khi gửi dữ liệu qua HTTPS, ESP32 có thể tạm dừng trang web vài giây để dành bộ nhớ cho kết nối. Trong thời gian này, vòng vẫn tiếp tục đọc cảm biến.

## Kế hoạch kiểm thử

| Hạng mục | Phép thử tiếp theo | Chỉ số cần báo cáo |
| --- | --- | --- |
| Nhịp tim | Ghép cặp số đo của vòng và thiết bị tham chiếu theo thời gian | Sai số tuyệt đối trung bình và tỷ lệ có số đo |
| Phát hiện té ngã | So sánh bốn mức nhạy trên cùng tập hoạt động thường ngày và tình huống mô phỏng | Số cảnh báo nhầm mỗi giờ và tỷ lệ bỏ sót |
| Tiếp xúc điện cực | So sánh tín hiệu GSR khi cổ tay đứng yên và khi cử động | Tỷ lệ mất tiếp xúc và độ dao động điện áp |
| Thời lượng pin | Đo thời gian hoạt động với từng chế độ hiển thị và truyền dữ liệu | Số giờ hoạt động sau mỗi lần sạc |

---

<p align="center"><sub>Đồ án vòng tay ESP32 · Tài liệu thiết kế và kết quả thử nghiệm · 2026</sub></p>
