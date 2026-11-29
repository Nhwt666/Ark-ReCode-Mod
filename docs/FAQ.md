# FAQ

## Is this malware?

No. The evidence is in the repository rather than in this sentence:

- **No network.** No socket, no `WinHTTP`, no `wininet`, no update check. Search the source for `http` — the only hits are URLs in the README.
- **Writes two places.** `%TEMP%\~XXXXXXXX.dll` (the extracted payload, deleted on exit) and `%LOCALAPPDATA%\ArkMod\` (log and `config.ini`).
- **No persistence.** No service, no driver, no scheduled task, no registry autostart, no startup folder entry.
- **No obfuscation.** No packer, no encrypted strings, no dynamic API resolution beyond `GetProcAddress` for the DLL's own exports.

Windows Defender may still label the built exe `HackTool`, `Injector` or a generic
trojan name. That is a **behaviour** signature: the program opens another process,
writes memory and creates a remote thread. It is accurate — this is an injector. The
label describes what it does, not that it is malicious, but you should decide with
that in mind.

If you want to verify without running anything: build it, then open the exe in
[Dependencies](https://github.com/lucasg/Dependencies) or `dumpbin /imports` and compare
against the source. Every import comes from `kernel32`, `user32`, `gdi32`, `psapi`,
`advapi32`, `shell32`, `comdlg32`.

## Will I get banned?

Possibly. The game is online and the results of a battle are computed locally but
confirmed by a server; a human report or a heuristic can notice a 20x damage pattern.

What this mod does **not** do: it does not touch progression packets, currency,
inventory, subscription state or the login flow. It changes numbers the client
computes for a battle.

That risk is the reason this repository ships source and a build script instead of a
downloadable binary. You are choosing to build it.

## Does it still work after a game update?

Usually with no rebuild:

- `AddHP` is found by a signature scan over every section, so a moved function is fine.
- Every hook verifies its prologue with `memcmp` before patching. If the bytes differ, the mod refuses and raises a warning bit instead of writing garbage.

If a prologue really changed, the fix is a small edit to `arkmod_stealth.cpp` plus
`python tools\test_attrate.py` to confirm the bytes. See
[docs/HOOKS.md](HOOKS.md#when-the-game-updates).

**Tell me about the update:** run `python tools\check_build.py`, copy the output, and DM
**`nhwt` on Discord** with the game version and which feature stopped working. That
report is usually enough to publish new offsets the same day; otherwise I have to
reproduce the patch blind.

## Why is there no release binary?

Three reasons, in order of how much they matter:

1. A public `.exe` that injects into an online game is a takedown magnet.
2. Antivirus engines flag that shape, and every user would be told they downloaded a trojan.
3. A binary cannot be audited. Source that builds in one click can.

## Which tier touches what?

| | SAFE | RISK |
|---|---|---|
| `OpenProcess` on the game | no | yes |
| `WriteProcessMemory` | no | yes, one DLL path string |
| `CreateRemoteThread` | no | yes, `LoadLibraryW` |
| game code patched | no | 3 functions |
| window API calls | yes | yes |

With RISK off, the game process has no foreign module, no extra thread and no modified
byte. The launcher's own audit (`EnumProcessModulesEx`) checks that at startup.

## Why does it need administrator rights?

Two reasons:

1. To inject, the launcher must be at least as privileged as the game. The game runs at
   high integrity because its SDK writes to the registry during sign-in.
2. If the game is started at low integrity, its login fails with a `NullReferenceException`.
   The launcher therefore elevates itself and starts the game from an elevated context.

The manifest requests `requireAdministrator`; nothing runs hidden.

## Where is my configuration, and how do I remove everything?

```
%LOCALAPPDATA%\ArkMod\config.ini    values, menu position, remembered game path
%LOCALAPPDATA%\ArkMod\debug.txt     create this empty file to enable logging
%LOCALAPPDATA%\ArkMod\arkmod.log    DLL log (only when logging is on)
%TEMP%\~XXXXXXXX.dll                extracted payload, deleted when the launcher exits
```

To remove the mod completely: close the launcher, delete `mod\out\`, delete
`%LOCALAPPDATA%\ArkMod\`, and delete any leftover `%TEMP%\~*.dll`. Nothing else is written.

## Can I run it on a different install location or another region's client?

Yes. If the game is already running, the launcher attaches by image name, so the path
does not matter. If it is not running, the launcher opens a file picker once and
remembers the choice in `config.ini` (`game=`).

Offsets are tied to a specific `GameAssembly.dll`. A different regional build may have
different RVAs — run `python tools\check_build.py` against it first.

## Does it affect other players?

It changes numbers computed on your client. Whether that is visible to other players
depends on the game mode; in modes with server-side validation the server still has the
final say. Treat it as a single-player convenience, not something to use in competitive
modes.
