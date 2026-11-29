# Hooks

How the three detours are installed, why two of them are fiddly, and how the crash
that they caused was diagnosed.

Everything here is implemented in [`mod/arkmod_stealth.cpp`](../mod/arkmod_stealth.cpp).

## The shape of a hook

```
original entry                        trampoline (allocated)
  48 B8 <hook> FF E0                  copy of the first N bytes
  ...                                  jmp qword ptr [rip+0] -> original + N
```

The entry is overwritten with `mov rax, <hook>; jmp rax` plus NOP padding to N bytes.
`rax` is dead at function entry on Windows x64 (arguments arrive in `rcx`/`rdx`/`r8`/`r9`
and `xmm0`–`xmm3`), so clobbering it there is safe.

The hook body calls the trampoline as a normal function. The trampoline replays the
copied prologue and then jumps back into the function body at `+N`, so the original
code runs, hits its own `ret`, and returns into the hook — which returns to the
game. The stack stays exactly as a direct call would have left it.

**N is chosen on instruction boundaries**, never in the middle of an instruction.
The launcher and the tests both know the value, and `memcmp` is checked before any
write.

## The three targets

| function | RVA | N | found by |
|---|---|---|---|
| `BattleRoleData::AddHP(int)` | `0x7391C0` | 15 | 19-byte signature scan |
| `GetSkillAttRate(...)` | `0x718E70` | 26 | fixed RVA |
| `UnityEngine.Time::set_timeScale(float)` | `0x2B2E690` | 16 | fixed RVA |

### AddHP — `0x7391C0`

```
48 83 EC 28             sub  rsp, 28h
44 8B 41 30             mov  r8d, [rcx+30h]
48 8B 41 28             mov  rax, [rcx+28h]
44 03 C2                add  r8d, edx
```

Located by `scan.h`: the 19-byte signature (prologue + the store that follows) is
searched in **every** PE section. It lives in the `il2cpp` section, not `.text` — an
earlier scanner that only looked at `.text` silently fell back to the hardcoded RVA.

This hook logs hits and can rewrite the HP delta, but in the shipped build it has
**zero callers**: the damage path goes through `GetSkillAttRate` instead. It is kept
because it is harmless, instrumented, and documents the original approach.

### GetSkillAttRate — `0x718E70`

Returns `float` in `xmm0`. That value is multiplied into the damage in
`CalculateSkillDamage`, which is why multiplying it works for every skill, not just
auto-attacks.

```
rate = original(...);
if (attacker camp == player camp) {
    if (instant)      out = rate * 1000;              // no cap, no noise
    else if (dmgOn)   out = rate * clamp(dmg, 1, 20) * noise(...);
}
```

One-hit has to be evaluated **before** the stealth cap and **outside** the damage
toggle, or it silently degrades to the normal multiplier — that was a real bug.

### set_timeScale — `0x2B2E690`

```
48 83 EC 38                  sub  rsp, 38h
48 8B 05 B5 FB 0F 01         mov  rax, [rip+0x010FFBB5]    ; cached native setter
0F 29 74 24 20               movaps [rsp+20h], xmm6
0F 28 F0                     movaps xmm6, xmm0
48 85 C0                     test rax, rax
75 13                        jne  short +13
48 8D 0D 71 99 43 00         lea  rcx, [rip+0x00439971]
E8 1C D8 84 FD               call il2cpp lazy resolver
48 89 05 95 FB 0F 01         mov  [rip+0x010FFB95], rax
0F 28 C6                     movaps xmm0, xmm6
0F 28 74 24 20               movaps xmm6, [rsp+20h]
48 83 C4 38                  add  rsp, 38h
48 FF E0                     jmp  rax
```

Two problems live in these 16 bytes.

**1. The RIP-relative load.** Copying the prologue into a trampoline anywhere in the
process breaks `mov rax,[rip+disp32]`, because the displacement is relative to the
instruction's own address. The trampoline therefore has to be allocated within ±2 GB
of the original (`AllocNear` walks outwards in 64 KB steps), and the displacement is
rewritten:

```
disp_new = (target + 11 + disp_old) - (trampoline + 11)
```

Out of 32-bit range → do not patch, warn, speed stays disabled.

**2. The tail must not touch `rax`.** The obvious jump-back is
`mov rax, imm64; jmp rax` — and it destroys the pointer the prologue just loaded,
which the function then tests. The result is not a crash at the jump; it is worse:
`rax` is non-zero, so the null-check branch is taken, the epilogue runs, and `jmp rax`
sends the function back to its own `+16`. On the second pass `add rsp,38` has already
executed, so `movaps [rsp+20h]` addresses a misaligned slot and raises `#GP`.

The tail is now `jmp qword ptr [rip+0]` (`tramp.h`), which preserves every register.

## Crash post-mortem

The minidump from that bug is a clean fingerprint, and `tools/crashinfo.py` reads it:

```
code : 0xC0000005 ACCESS_VIOLATION (read)
rip  : GameAssembly + 0x2B2E6BE     ; movaps xmm6,[rsp+20h]
rsp  : ...C18                        ; rsp % 16 == 8  -> misaligned
rax  : GameAssembly + 0x2B2E6A0      ; the jump-back target, not the setter
```

`rax` pointing at the function's own `+16` is what identified the self-jump, and the
misaligned `rsp` proved the prologue had run only once. The offline test
`mod/test_trampoline.cpp` now reproduces the bad tail (it returns the jump target
instead of the marker) and asserts the new one returns the value untouched.

## Restoring

Turning **Risk tier** off writes the original bytes back for all three targets and
then calls the real setter with the value the game last asked for, so the game does
not stay stuck at 5x after the hook is gone.

## Warnings

| bit | meaning |
|---|---|
| 1 | signature not found, fixed RVA used |
| 2 | prologue mismatch — different build |
| 4 | SAFE tier, but game code looks modified |
| 8 | integrity below high |
| 16 | `GameAssembly.dll` changed since the last run |
| 64 | `set_timeScale` prologue mismatch, or no trampoline within ±2 GB |
| 256 | launcher/DLL export mismatch |
| 512 | one-hit requested without RISK |
| 2048 | speed requested without RISK |

## When the game updates

0. If it stops patching, send the output of `python tools\check_build.py` to **`nhwt` on
   Discord** with the game version — that is the report that makes a fix fast.
1. `python tools\check_build.py` — is the signature still there, in which section, at what RVA.
2. If the RVA moved but the signature matches, the scanner handles it.
3. If the prologue changed, the mod refuses to patch; update the prologue array and
   the length in `arkmod_stealth.cpp`, then `python tools\test_attrate.py` verifies the
   bytes against your local binary.
4. `tools\find_callers.py <rva>` answers "who calls this" if a target needs replacing.
