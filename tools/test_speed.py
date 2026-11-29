"""Speed hook: the 2x button is Time.set_timeScale and nothing else.

Verifies the 16 bytes we relocate against the shipped GameAssembly.dll, that
the only callers really are BattleSpeedUIControl, and that the relocation logic
exists (the copied prologue holds a RIP-relative load, so a raw copy would
crash). Also pins the slider semantics: absolute above 1.0x, pause passthrough.

Run:  python tools\\test_speed.py
"""

from _paths import ROOT, MOD, DUMP, GAME, need_game

if not need_game():
    sys.exit(0)
import re
import struct
import sys

import pefile

GAME = str(GAME)
SRC = str(MOD / 'arkmod_stealth.cpp')
RVA = 0x2B2E690
LEN = 16
BUTTON = 0x55B810          # BattleSpeedUIControl::OnClick
CONTROL = 0x400            # how far around the button its companion methods sit

failures = []


def check(name, ok, detail=''):
    print(('PASS  ' if ok else 'FAIL  ') + name + ('  ' + detail if detail else ''))
    if not ok:
        failures.append(name)


src = open(SRC, encoding='utf-8').read()

check('RVA constant', f'#define TIMESCALE_RVA    0x2B2E690u' in src)
check('16 byte copy', '#define TIMESCALE_LEN    16' in src)

m = re.search(r'static const BYTE kTimeScalePrologue\[TIMESCALE_LEN\] = \{(.*?)\};', src, re.S)
check('prologue array in source', m is not None)

pe = pefile.PE(GAME, fast_load=True)
data = open(GAME, 'rb').read()

off = None
for s in pe.sections:
    if s.VirtualAddress <= RVA < s.VirtualAddress + s.Misc_VirtualSize:
        off = s.PointerToRawData + (RVA - s.VirtualAddress)
        break
check('rva mapped to file', off is not None)

if m and off:
    nums = [int(x, 16) for x in re.findall(r'0x([0-9A-Fa-f]{2})', m.group(1))]
    check('prologue length', len(nums) == LEN, str(len(nums)))
    check('prologue matches binary', bytes(nums) == data[off:off + LEN],
          ' '.join(f'{b:02X}' for b in data[off:off + LEN]))

    # instruction boundaries: 4 + 7 + 5. Copying any other length would cut an
    # instruction in half and the trampoline would resume mid-opcode.
    b = data[off:off + LEN]
    check('sub rsp,38 first', b[:4] == bytes([0x48, 0x83, 0xEC, 0x38]))
    check('rip-relative load second', b[4:7] == bytes([0x48, 0x8B, 0x05]))
    check('movaps ends the block', b[11:16] == bytes([0x0F, 0x29, 0x74, 0x24, 0x20]))
    disp = struct.unpack_from('<i', b, 7)[0]
    check('disp32 sits at offset 7', disp == 0x010FFBB5, hex(disp))
    check('DISP constant matches', '#define TIMESCALE_DISP   7' in src)

    # who calls it: if this ever grows, the 2x button is no longer the only speed
    callers = []
    for s in pe.sections:
        if not (s.Characteristics & 0x20000000):
            continue
        blob = data[s.PointerToRawData:s.PointerToRawData + s.Misc_VirtualSize]
        for i in range(len(blob) - 5):
            if blob[i] != 0xE8:
                continue
            rel = struct.unpack_from('<i', blob, i + 1)[0]
            if s.VirtualAddress + i + 5 + rel == RVA:
                callers.append(s.VirtualAddress + i)
    check('exactly two callers', len(callers) == 2, str([hex(c) for c in callers]))
    check('callers are BattleSpeedUIControl', all(abs(c - BUTTON) <= CONTROL for c in callers),
          str([hex(c) for c in callers]))

check('AllocNear used', 'AllocNear(g_tsTarget' in src)
check('trampoline stays near', 'no memory near set_timeScale' in src)
check('disp rewrite present', 'memcpy(g_tsTramp + TIMESCALE_DISP, &rel32, 4)' in src)
check('range checked', 'speed trampoline out of range' in src)

# The tail must not touch rax: the copied prologue loads the TimeManager pointer
# into rax and the code after the copy tests it. "mov rax,imm64 / jmp rax" here
# made set_timeScale jump to itself and crash on the second pass (out29).
check('tail goes through EmitJumpBack',
      'EmitJumpBack(g_tsTramp + TIMESCALE_LEN, g_tsTarget + TIMESCALE_LEN)' in src)
check('no mov-rax jump-back left', '*q++ = 0x48; *q++ = 0xB8' not in src)
check('tramp.h included', '#include "tramp.h"' in src)

TAIL = open(str(MOD / 'tramp.h'), encoding='utf-8').read()
check('tail is jmp [rip+0]', '*p++ = 0xFF; *p++ = 0x25;' in TAIL)
check('tail never uses mov rax', '0x48' not in TAIL)
check('tail writes 8-byte destination', '*(UINT64*)p = (UINT64)dest;' in TAIL)

# semantics
m = re.search(r'static void __fastcall TimeScale_Hook\(float value\)(.*?)\n\}\n', src, re.S)
check('hook body found', m is not None)
if m:
    b = m.group(1)
    check('pause is never overridden', 'if (value > 0.0f)' in b)
    check('above 1x the slider wins', 'if (s > 1.0f) out = s;' in b)
    check('game intent remembered', 'g_lastRequested = value;' in b)
    check('speed clamped 1..5', 'if (s > 5.0f) s = 5.0f;' in b)
    check('original still runs', '((TimeScaleFn)g_tsTramp)(out);' in b)

m = re.search(r'static void RestoreTimeScale\(\)(.*?)\n\}\n', src, re.S)
check('restore exists', m is not None)
if m:
    b = m.group(1)
    check('restore puts the game speed back', '((TimeScaleFn)g_tsTramp)(back);' in b)
    check('restore writes the original bytes', 'memcpy(g_tsTarget, kTimeScalePrologue, TIMESCALE_LEN);' in b)

check('ArkModSetSpeed export', 'ArkModSetSpeed(LPVOID p)' in src)
m = re.search(r'ArkModSetSpeed\(LPVOID p\)(.*?)\n\}', src, re.S)
if m:
    b = m.group(1)
    check('export clamps low', 'if (!(f >= 1.0f)) f = 1.0f;' in b)
    check('export clamps high', 'if (f > 5.0f) f = 5.0f;' in b)
    check('export applies immediately', 'if (g_tsTramp) ((TimeScaleFn)g_tsTramp)(f);' in b)

check('speed hook in the risk switch', 'InstallTimeScale()' in src and 'RestoreTimeScale()' in src)

print()
if failures:
    print('FAILED:', ', '.join(failures))
    sys.exit(1)
print('ALL CHECKS PASSED')
