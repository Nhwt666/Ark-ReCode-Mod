# Mô hình an toàn

Tài liệu này nói thẳng cái gì được bảo vệ, cái gì không, và bằng chứng ở đâu.

## Hai tầng, hai mức phơi nhiễm

### SAFE — mặc định

Launcher là một process riêng. Nó **không** mở process game, **không** inject, **không** ghi byte nào vào bộ nhớ game.

Nó chỉ gọi hai hàm Win32 lên handle cửa sổ:

```
SetWindowLongPtr(gameHwnd, GWL_STYLE, ...)   // bỏ WS_POPUP, thêm viền
SetWindowPos(gameHwnd, ..., w, h, ...)       // đổi kích thước
```

Đây đúng là thứ mà bất kỳ tiện ích chỉnh cửa sổ nào cũng làm. Trong process game: module count không đổi, thread count không đổi, code section không đổi.

Kiểm chứng runtime: launcher gọi `EnumProcessModulesEx` sau khi game lên và ghi log

```
audit: no injected module in game (safe tier)
```

Nếu tìm thấy module lạ khi đang SAFE → cảnh báo bit 32.

### RISK — chỉ khi bấm `7`

Inject DLL, hook `AddHP`, sửa sát thương. Đây là thay đổi logic game, nên **không có an toàn tuyệt đối**: server nhận kết quả trận.

Giảm dấu vết:

| biện pháp | chống được gì |
|---|---|
| module nạp từ `%TEMP%\~XXXXXXXX.dll` | không có tên `ArkMod` trong danh sách module |
| cửa sổ lớp `SysStatusWnd`, tiêu đề rỗng | không có chữ ký tên mod, không hiện Alt-Tab |
| `WDA_EXCLUDEFROMCAPTURE` | không lộ khi chụp màn hình / quay |
| kẹp sát thương theo HP còn lại | không có "overkill" bất thường |
| nhiễu ±2% | hệ số không phải hằng số tròn trong log server |
| trần 10x khi bật stealth | không vô tình đặt 50x |

Tắt RISK → ghi trả 15 byte gốc, code về nguyên trạng.

## Cái không bảo vệ được

- **Thống kê phía server**: sát thương lệch stat, thắng quá nhanh, chuỗi kết quả giống nhau.
- **PvP / xếp hạng**: đối thủ báo cáo là đủ.
- **Tài khoản**: nếu server quyết định ban, không có lớp client nào cứu.

Nói gọn: SAFE an toàn vì không làm gì. RISK chỉ giảm khả năng bị soi, không xoá nó.

## Qua nhiều bản update

RVA đổi sau mỗi lần update. Mod không phụ thuộc RVA cố định:

1. Quét **mọi section** trong bộ nhớ tìm chữ ký 19 byte
   `48 83 EC 28 44 8B 41 30 48 8B 41 28 44 03 C2 44 89 41 30`
2. Không thấy → dùng RVA dự phòng `0x7391C0`, bật cảnh báo bit 1
3. Trước khi patch `memcmp` 15 byte; lệch → **không patch**, cảnh báo bit 2
4. `size + hash + RVA` lưu lại, đổi → cảnh báo bit 16

Đã kiểm chứng bằng mô phỏng update thật: chèn 4 KB vào đầu section `il2cpp`, đẩy toàn bộ section sau, RVA nhảy `0x7391C0` → `0x73A1C0`. Scanner vẫn tìm ra:

```
signature : found once
section   : il2cpp
rva       : 0x73a1c0
RESULT: RVA moved by 0x1000. The signature scan handles it.
```

## Quy trình sau mỗi lần game update

```
python tools\check_build.py "C:\Program Files\Ark ReCode\GameAssembly.dll"
```

- `same RVA` → dùng tiếp
- `RVA moved` → vẫn ổn, không cần build lại
- `NOT FOUND` → đừng bật RISK, báo lại để dò chữ ký mới

## Bảng cảnh báo

| bit | nghĩa | ai bật |
|---|---|---|
| 1 | không thấy chữ ký, dùng RVA cứng | DLL |
| 2 | prologue lệch | DLL |
| 4 | SAFE nhưng code game bị sửa | DLL |
| 8 | integrity thấp | DLL + launcher |
| 16 | game đổi từ lần chạy trước | DLL + launcher |
| 32 | có module lạ trong game khi SAFE | launcher |
| 64 | không tìm thấy cửa sổ game | launcher |
| 128 | inject thất bại | launcher |
| 256 | DLL thiếu export (lệch bản) | launcher |

Hiện ở dòng đỏ trong menu; ghi vào `%LOCALAPPDATA%\ArkMod\arkmod.log` và `launcher.log`.

## Kiểm tra tự động

```
python tools\test_discovery.py    # 15
python tools\test_launcher.py     # 26
python tools\test_report.py       # 6
python tools\test_artifacts.py    # 17
mod\out19\test_trampoline.exe     # 2
mod\out19\test_scanner.exe        # 5
python tools\simulate_update.py   # mô phỏng update
```
