# Changelog

All notable changes to this project. Format loosely follows
[Keep a Changelog](https://keepachangelog.com/); versions are single-file builds.

## [0.1.0] — 2026-11-29

First public source release.

### Added

- Overlay menu (`0` to toggle) with damage, defence and game speed sliders, presets
  `x2 x5 x10 x20`, and three switches: one-hit, resizable window, risk tier.
- Damage multiplier 1x–20x and defence 1x–20x through an inline hook on
  `GetSkillAttRate` (`0x718E70`).
- Game speed 1.00x–5.00x through an inline hook on `UnityEngine.Time::set_timeScale`
  (`0x2B2E690`), with a RIP-relative trampoline relocation and a register-preserving
  tail.
- One-hit kill as an independent override: no stealth cap, no noise, works with the
  damage slider off.
- SAFE/RISK split: window API calls only by default, injection only when requested.
- Single-file build — the DLL is embedded in the launcher as `RCDATA 101`.
- Attach mode: if the game is already running, the launcher attaches instead of
  starting a second copy.
- File picker fallback and remembered game path for non-default installs.
- `config.ini` persistence for values, menu position and one-hit preference.
- Hotkeys `F1`/`F2` (damage), `F3` (one-hit) with a toast while the menu is hidden.
- Signature scanner for `AddHP` across every PE section, with a fixed-RVA fallback and
  a prologue check before every patch.
- Warning bits for signature fallback, prologue mismatch, modified code, integrity,
  binary change, speed hook, export mismatch and risk/speed requested without RISK.

### Changed

- The one-hit path no longer inherits the stealth damage cap or the ±2% noise.
- `AddHP` hook kept but marked as having no callers in this build; damage flows through
  `GetSkillAttRate`.

### Fixed

- Crash when enabling RISK: the `set_timeScale` trampoline jumped back with
  `mov rax, imm64`, destroying the cached native pointer and sending the function into
  its own epilogue (`#GP` on a misaligned `movaps`). Tail is now
  `jmp qword ptr [rip+0]`.
- One-hit silently capped at 50x by the stealth limit.
- Menu position and values lost between runs.

### Security

- No network access anywhere in the codebase.
- Payload extracted to `%TEMP%` under a random name and deleted on exit.
- SAFE tier audited at runtime with `EnumProcessModulesEx`.
