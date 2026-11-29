<div align="center">

<img src="docs/assets/menu.png" width="420" alt="Menu overlay: sát thương, phòng thủ, tốc độ, preset và công tắc tầng" />

# Ark ReCode Mod

**Mặc định SAFE. RISK khi bạn bật.**

Sát thương, phòng thủ, tốc độ game và one-hit cho *Ark ReCode* — điều khiển bằng một
overlay nhỏ, không bao giờ vào tiến trình game nếu bạn không yêu cầu.

![platform](https://img.shields.io/badge/platform-Windows%2010%2F11-0078D4?style=flat-square)
![language](https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square)
![build](https://github.com/Nhwt666/Ark-ReCode-Mod/actions/workflows/build.yml/badge.svg)
![license](https://img.shields.io/badge/license-MIT-green?style=flat-square)
![discord](https://img.shields.io/badge/Discord-nhwt-5865F2?style=flat-square&logo=discord&logoColor=white)

[Cài đặt](#cài-đặt) · [Dùng](#dùng) · [Cơ chế](#cơ-chế) · [Test](#test) · [FAQ](docs/FAQ.md) · [English](README.md)

</div>

---

## Vì sao bản này khác

- **Hai tầng, không phải một.** Mặc định mod chạy bên cạnh game và không chạm gì vào bên trong — chỉ `SetWindowLongPtr` / `SetWindowPos` trên handle cửa sổ. Hook chỉ được cài khi bạn bật **Risk tier**, và byte gốc được ghi trả khi tắt.
- **Một file.** DLL nhúng trong launcher dạng resource, trích ra `%TEMP%` lúc chạy, xoá khi thoát. Không installer, không registry, không service, không driver.
- **Chỉ có source.** Repo không có binary. Clone, build, đọc từng dòng. Mod mà bạn không audit được là mod không nên chạy.

## Chức năng

| | |
|---|---|
| **Sát thương gây ra** | 1x – 20x, realtime, cap ở cả launcher, DLL và hook |
| **Sát thương nhận** | 1x – 20x phía phòng thủ |
| **Tốc độ game** | 1.00x – 5.00x, bước 0.25, cộng thêm trên nút 2x của game |
| **One-hit** | mọi đòn của bạn thành đòn chí mạng, độc lập thanh damage |
| **Preset** | `x2` `x5` `x10` `x20` — một click đặt cả hai hệ số |
| **Overlay** | kéo được, bo góc, ẩn tới khi bấm `0`, bị loại khỏi chụp màn hình |
| **Attach** | game đang chạy? Launcher gắn vào và mở menu ngay |
| **Nhớ cấu hình** | giá trị và vị trí menu sống qua lần khởi động lại |
| **Offline** | không telemetry, không update check, không gọi mạng |

---

## Cài đặt

**Cần:** Windows 10/11 x64 và [Build Tools for Visual Studio 2022](https://aka.ms/vs/17/release/vs_buildtools.exe) với workload **Desktop development with C++**. Python chỉ cần cho test.

```powershell
git clone https://github.com/Nhwt666/Ark-ReCode-Mod.git
cd Ark-ReCode-Mod
.\setup.bat
```

`setup.bat` tìm compiler, build DLL, nhúng vào launcher và in kết quả. Sau đó:

```
mod\out\Ark Mod.exe
```

Nhận UAC, mở game như bình thường, bấm `0`.

Muốn một lệnh: `.\setup.bat run`.

> Game không ở đường dẫn mặc định và chưa chạy? Launcher mở hộp chọn file một lần và nhớ đường dẫn.

---

## Dùng

| phím | tác dụng |
|---|---|
| `0` | ẩn / hiện overlay |
| `F1` / `F2` | giảm / tăng damage qua `1 2 3 5 7 10 15 20` |
| `F3` | bật / tắt one-hit |
| kéo header | di chuyển overlay |
| kéo thanh | đặt hệ số, thả chuột là áp dụng |
| click dòng | bật / tắt công tắc |

Cấu hình ở `%LOCALAPPDATA%\ArkMod\config.ini`. Log tắt mặc định; tạo file rỗng
`%LOCALAPPDATA%\ArkMod\debug.txt` (hoặc `set ARK_LOG=1`) để bật.

---

## Cơ chế

Ba inline hook, chỉ cài sau khi `memcmp` prologue khớp từng byte:

| hàm | RVA | byte |
|---|---|---|
| `BattleRoleData::AddHP` | `0x7391C0` | 15 |
| `GetSkillAttRate` | `0x718E70` | 26 |
| `UnityEngine.Time::set_timeScale` | `0x2B2E690` | 16 |

Game update làm byte đổi → mod từ chối patch và cảnh báo, không ghi rác. `AddHP` được tìm bằng chữ ký nên RVA dời vẫn theo được.

Chi tiết đáng đọc — vì sao trampoline của `set_timeScale` phải nằm trong ±2 GB, vì sao đuôi của nó không được ghi đè `rax`, và mỗi lỗi được tìm ra từ crash dump thế nào — nằm ở **[docs/HOOKS.md](docs/HOOKS.md)**.

```
launcher2.cpp        overlay, inject, payload, config
arkmod_stealth.cpp   DLL: hook, giới hạn, log
scan.h / tramp.h     scanner chữ ký, đuôi trampoline
tools/               test tĩnh, đọc log, đọc crash dump
```

---

## Game vừa update?

Game ra patch, menu vẫn mở nhưng damage hay speed không có tác dụng — nghĩa là prologue đã đổi và hook từ chối cài. Cách báo nhanh nhất:

1. Chạy `python tools\check_build.py`, copy toàn bộ output.
2. Ghi version game / ngày update (hoặc số version trên launcher).
3. Nói rõ chức năng nào hỏng.

**Discord: `nhwt`** — nhắn riêng nhanh hơn mở issue.

```
signature : found once
section   : il2cpp
rva       : 0x73a1c0
expected  : 0x7391c0
```

Chỉ riêng output đó thường đã đủ để biết chữ ký bị dời (dễ, scanner tự xử) hay thân hàm đổi (cần byte mới). Cả hai đều sửa nhanh; không có nó thì phải đoán.

---

## Test

```
mod\build_tests.bat              10 check native
python tools\test_launcher.py    37   bất biến tầng SAFE, attach, payload
python tools\test_menu.py        72   hình học menu, preset, config, phím
python tools\test_speed.py       37   prologue, caller, fixup RIP
python tools\test_artifacts.py   27   export, manifest, payload khớp DLL
python tools\test_instant.py     22   one-hit độc lập cap và nhiễu
python tools\test_report.py       6   parser log
```

Tổng 223 check. Test cần `GameAssembly.dll` sẽ in `SKIP` chứ không fail; trỏ bằng `set ARK_GAME=...`.

Sau update game: `python tools\check_build.py`.

---

## Miễn trừ

Không chính thức. Không liên kết hay được NPH bảo trợ. Làm cho mục đích cá nhân và để học IL2CPP hooking. Dùng trong game online có thể vi phạm Terms of Service và dẫn tới khoá tài khoản — rủi ro đó là của bạn.

## Giấy phép

[MIT](LICENSE) © Nhwt666
