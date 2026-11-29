# Contributing

Small project, short rules.

## Build

```
mod\build.bat
```

Produces `mod\out\ArkMod.dll` and `mod\out\Ark Mod.exe` (single file, DLL embedded).
`setup.bat` at the repo root is the user-facing wrapper around it.

Requires Visual Studio 2022 Build Tools with the C++ workload.

## Test before sending anything

```
mod\build_tests.bat
python tools\test_launcher.py
python tools\test_menu.py
python tools\test_instant.py
python tools\test_speed.py
python tools\test_report.py
python tools\test_artifacts.py
```

`test_artifacts.py` expects a build to exist. `test_discovery.py` and
`test_attrate.py` need the real game binary; they print `SKIP` when it is missing:

```
set ARK_GAME=D:\Games\Ark ReCode\GameAssembly.dll
```

CI runs the build, the native tests and the static tests on every push. A red run
means the PR does not go in.

## Style

- C++: 4 spaces, no tabs, `static` for file-local functions, comments explain **why**
  (the constraint, the failure mode) rather than what the line does.
- Keep the three layers separate: launcher UI, injection, DLL hooks.
- No new dependency without a reason. The build uses only Windows SDK libraries.
- Python tools stay stdlib-only; `pefile` is the single exception, and only in tests.

## Adding or changing a hook

1. Verify the prologue against the real binary and copy **whole instructions**, never a
   partial one. Add the byte array next to the existing ones, with a comment naming the
   function and its RVA.
2. Check for RIP-relative instructions in the copied bytes. If there are any, the
   trampoline must stay within ±2 GB and the displacement must be rewritten — see
   `InstallTimeScale` in `mod/arkmod_stealth.cpp`.
3. The trampoline tail is `EmitJumpBack` from `mod/tramp.h`. Do not replace it with
   `mov rax, imm64; jmp rax`; that clobbers whatever the prologue put in `rax`.
4. Add a static check to `tools/` that fails if the prologue in source no longer
   matches the shipped binary.
5. Update `docs/HOOKS.md` and the warnings table if you introduce a new failure mode.

## What will not be merged

- Anything that hides what the code does from the user: packers, encrypted payloads,
  remote config fetching code, telemetry.
- Anything that evades antivirus or anti-cheat detection.
- Prebuilt binaries. The repository stays source-only.
- Changes that make the SAFE tier touch the game process. That invariant is enforced
  by `tools/test_launcher.py` and is the reason the project exists.
