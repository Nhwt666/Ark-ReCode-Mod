<div align="center">

<img src="docs/assets/menu.png" width="420" alt="The overlay menu: damage, defence, game speed, presets and tier switches" />

# Ark ReCode Mod

**SAFE by default. RISK on demand.**

Damage, defence, game speed and one-hit kill for *Ark ReCode* — driven from a small
overlay that never enters the game process unless you ask it to.

![platform](https://img.shields.io/badge/platform-Windows%2010%2F11-0078D4?style=flat-square)
![language](https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square)
![build](https://github.com/Nhwt666/Ark-ReCode-Mod/actions/workflows/build.yml/badge.svg)
![license](https://img.shields.io/badge/license-MIT-green?style=flat-square)
![discord](https://img.shields.io/badge/Discord-nhwt-5865F2?style=flat-square&logo=discord&logoColor=white)

[Install](#install) · [Usage](#usage) · [How it works](#how-it-works) · [Tests](#tests) · [FAQ](docs/FAQ.md) · [Tiếng Việt](README.vi.md)

</div>

---

## Why this one

- **Two tiers, not one.** By default the mod runs beside the game and touches nothing inside it — only `SetWindowLongPtr` / `SetWindowPos` on a window handle. Inline hooks install only when you flip **Risk tier**, and the original bytes go back when you flip it off.
- **One file.** The DLL is embedded in the launcher as a resource, extracted to `%TEMP%` at run time, deleted on exit. No installer, no registry, no service, no driver.
- **Source only.** No binary in this repository. Clone, build, read every line. A mod you cannot audit is a mod you should not run.

## Features

| | |
|---|---|
| **Damage dealt** | 1x – 20x, live, capped in the launcher, the DLL and the hook |
| **Damage taken** | 1x – 20x on the defending side |
| **Game speed** | 1.00x – 5.00x in 0.25 steps, stacking on the game's own 2x button |
| **One-hit kill** | every player attack becomes lethal, independent of the damage slider |
| **Presets** | `x2` `x5` `x10` `x20` — one click sets both multipliers |
| **Overlay** | draggable, rounded, hidden until `0`, excluded from screen capture |
| **Attach mode** | game already running? The launcher attaches and opens the menu |
| **Persistence** | values and menu position survive restarts |
| **Offline** | no telemetry, no update check, no network calls at all |

---

## Install

**Requirements:** Windows 10/11 x64, [Build Tools for Visual Studio 2022](https://aka.ms/vs/17/release/vs_buildtools.exe) with the **Desktop development with C++** workload. Python is only needed for the test suite.

```powershell
git clone https://github.com/Nhwt666/Ark-ReCode-Mod.git
cd Ark-ReCode-Mod
.\setup.bat
```

`setup.bat` locates the compiler, builds the DLL, embeds it into the launcher and prints the result. Then:

```
mod\out\Ark Mod.exe
```

Accept the UAC prompt, launch the game however you normally launch it, press `0`.

Prefer a single command? `.\setup.bat run` builds and starts it.

> If the game is not at the default install path and is not running yet, the launcher opens a file picker once and remembers your choice.

---

## Usage

| key | action |
|---|---|
| `0` | show / hide the overlay |
| `F1` / `F2` | damage down / up through `1 2 3 5 7 10 15 20` |
| `F3` | toggle one-hit kill |
| drag header | move the overlay |
| drag bar | set a multiplier; release to apply |
| click a row | toggle the switch |

Settings live in `%LOCALAPPDATA%\ArkMod\config.ini`. Logging is off by default; create an empty `%LOCALAPPDATA%\ArkMod\debug.txt` (or set `ARK_LOG=1`) to enable it.

---

## How it works

Three inline hooks, each installed only after a byte-exact prologue check:

| target | RVA | bytes |
|---|---|---|
| `BattleRoleData::AddHP` | `0x7391C0` | 15 |
| `GetSkillAttRate` | `0x718E70` | 26 |
| `UnityEngine.Time::set_timeScale` | `0x2B2E690` | 16 |

If the game updates and the bytes no longer match, the mod refuses to patch and warns instead of writing garbage. A signature scan finds `AddHP` by content, so a moved RVA is handled automatically.

The details worth reading — why the `set_timeScale` trampoline must live within ±2 GB, why its tail cannot clobber `rax`, and how each failure was diagnosed from a crash dump — are in **[docs/HOOKS.md](docs/HOOKS.md)**.

```
launcher2.cpp        overlay, injection, payload, config
arkmod_stealth.cpp   the DLL: hooks, limits, logging
scan.h / tramp.h     signature scanner, trampoline tail
tools/               static checks, log report, crash-dump reader
```

---

## Game updated?

A patch lands, the overlay opens but damage or speed does nothing — that means a prologue changed and the hooks refused to install. This is the fastest way to get it fixed:

1. Run `python tools\check_build.py` and copy the whole output.
2. Note the game version / update date (or the version shown on the launcher).
3. Tell me which feature stopped working.

**Discord: `nhwt`** — a DM reaches me faster than an issue does.

```
signature : found once
section   : il2cpp
rva       : 0x73a1c0
expected  : 0x7391c0
```

That output alone usually tells me whether the signature moved (easy, scanner handles it) or the function body changed (needs new bytes). Both are quick fixes; without it I am guessing.

---

## Tests

```
mod\build_tests.bat              10 native checks
python tools\test_launcher.py    37   SAFE-tier invariants, attach, payload
python tools\test_menu.py        72   layout arithmetic, presets, config, keys
python tools\test_speed.py       37   prologue bytes, callers, RIP fixup
python tools\test_artifacts.py   27   exports, manifest, embedded payload identity
python tools\test_instant.py     22   one-hit independence from caps and noise
python tools\test_report.py       6   log parser end to end
```

223 checks in total. Those that need the real `GameAssembly.dll` print `SKIP` instead of failing; point them at your install with `set ARK_GAME=...`.

After a game update, `python tools\check_build.py` reports whether the signature is still present, in which section, and at what RVA.

---

## FAQ

**Is this malware?** There are no network calls, and the only writes are `%TEMP%` and `%LOCALAPPDATA%\ArkMod\`. Defender may still flag the built exe as `HackTool` — that is a behaviour signature, and it is accurate. Full answer in [docs/FAQ.md](docs/FAQ.md).

**Will I get banned?** Possibly. More in the FAQ — it is the reason this ships as source.

**Does it survive updates?** The scanner follows moved functions and every hook verifies its prologue first. When bytes change you rebuild, or wait for the offsets to be updated.

---

## Disclaimer

Unofficial. Not affiliated with or endorsed by the game's developer or publisher. Built for personal use and for studying IL2CPP hooking. Using it in an online game may violate the Terms of Service and lead to account suspension — that risk is yours.

## License

[MIT](LICENSE) © Nhwt666
