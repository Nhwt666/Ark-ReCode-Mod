# Kiểm tra anti-cheat của Ark ReCode

Mục đích: xác định client có module chống gian lận nào cần "vượt" hay không.
Thời điểm: 2026-11-29, bản cài `C:\Program Files\Ark ReCode` (5.0.0.116271).

## Cách kiểm tra

1. Quét toàn bộ file trong thư mục game tìm chữ ký các anti-cheat phổ biến.
2. Trích toàn bộ định danh trong `global-metadata.dat` (IL2CPP lưu tên class/method dạng chuỗi) và lọc theo từ khoá.
3. Đối chiếu với danh sách import của `Ark ReCode.exe` và `UnityPlayer.dll`.
4. Kiểm tra process/module khi game chạy (không truy cập được do quyền — ghi nhận là chưa xác minh runtime).

## Kết quả quét file

Từ khoá: `nProtect`, `XignCode`, `GameGuard`, `EasyAntiCheat`, `BattlEye`, `TenProtect`, `ACE`, `mhyprot`, `VMProtect`, `Themida`, `anti-cheat`.

| chuỗi | nơi xuất hiện | đánh giá |
|---|---|---|
| `nprotect` | `global-metadata.dat` | một phần của `MainTowerOnProtectTip` (Guild War), không phải anti-cheat |
| `anticheat` | `global-metadata.dat` | không có class/method tương ứng trong danh sách định danh |
| `ace-` | `UnityPlayer.dll`, vài bundle | khớp chuỗi con ngẫu nhiên, không phải `ACE` của Tencent |

Không có file/driver/DLL nào mang tên anti-cheat.

## Kết quả quét định danh IL2CPP

110 định danh khớp `cheat|detect|guard|hack|nprotect|xign`,
tất cả đều thuộc thư viện chuẩn hoặc gameplay:

```
AutoDetect, ClickDetector, DetectFocusChange, ShakeDetection,
StackGuard, CalcGuardAngle, MainTowerOnProtectTip, ...
```

Không có `AntiCheatManager`, `SecurityCheck`, `IntegrityValidator`, `SpeedHackDetector` hay tương đương.

## Kết luận

**Client này không có anti-cheat.** Không có module quét bộ nhớ, không có driver kernel, không có kiểm tra toàn vẹn file.

Nghĩa là yêu cầu "vượt anti-cheat của game" không có đối tượng để vượt — ở tầng client không có gì chống lại mod.

## Cái thực sự tồn tại

Chỉ còn **kiểm tra phía server**: server nhận kết quả trận, đối chiếu với chỉ số nhân vật, tốc độ, số lượt. Đây không phải "anti-cheat cài trên máy" mà là logic nghiệp vụ trên hệ thống của nhà phát hành.

Vượt qua lớp đó nghĩa là làm giả kết quả để hệ thống của họ không phát hiện — tức gian lận với dịch vụ và với người chơi khác trong PvP/bảng xếp hạng. Phần này không nằm trong phạm vi tôi làm.

## Những gì đã có trong mod để giảm dấu vết client

- module nạp từ `%TEMP%\~XXXXXXXX.dll`, không có tên `ArkMod`
- cửa sổ menu không tiêu đề, lớp trung tính, loại khỏi chụp màn hình
- sát thương kẹp theo HP còn lại (không có overkill bất thường)
- nhiễu ±2% để hệ số không phải hằng số tròn
- trần 10x khi bật stealth
- cảnh báo khi phát hiện thay đổi bất thường ở phía client

## Khuyến nghị

- Chỉ dùng trong PvE.
- Không dùng trong PvP, guild war, bảng xếp hạng.
- Giữ hệ số ở mức vừa phải; 15x trên nhân vật mạnh là dấu hiệu rõ ràng trong log server.
