"""Verifies the GetSkillAttRate hook prologue against the real binary.

The old AddHP hook was dead code (0 callers); the damage actually flows through
GetSkillAttRate inside CalculateSkillDamage. This checks the 26 bytes we copy
match the shipped GameAssembly.dll.

Run:  python tools\\test_attrate.py
"""

from _paths import ROOT, MOD, DUMP, GAME, need_game

if not need_game():
    sys.exit(0)
import re
import sys

import pefile

GAME = str(GAME)
SRC = str(MOD / 'arkmod_stealth.cpp')
RVA = 0x718E70
LEN = 26

pe = pefile.PE(GAME, fast_load=True)
data = open(GAME, 'rb').read()

off = None
for s in pe.sections:
    if s.VirtualAddress <= RVA < s.VirtualAddress + s.Misc_VirtualSize:
        off = s.PointerToRawData + (RVA - s.VirtualAddress)
        break

failures = []


def check(name, ok, detail=''):
    print(('PASS  ' if ok else 'FAIL  ') + name + ('  ' + detail if detail else ''))
    if not ok:
        failures.append(name)


check('rva mapped to file', off is not None)
if off is None:
    sys.exit(1)

binary = data[off:off + LEN]
src = open(SRC, encoding='utf-8').read()

m = re.search(r'static const BYTE kAttRatePrologue\[ATTRATE_LEN\] = \{(.*?)\};', src, re.S)
check('prologue array in source', m is not None)
if m:
    nums = [int(x, 16) for x in re.findall(r'0x([0-9A-Fa-f]{2})', m.group(1))]
    check('prologue length', len(nums) == LEN, f'{len(nums)}')
    check('prologue matches binary', bytes(nums) == binary,
          ' '.join(f'{b:02X}' for b in binary))

check('ATTRATE_LEN is 26', '#define ATTRATE_LEN      26' in src)
check('AttRate hook exported through ApplyRisk', 'InstallAttRate()' in src)
check('restore path exists', 'RestoreAttRate()' in src)

print()
if failures:
    print('FAILED:', ', '.join(failures))
    sys.exit(1)
print('ALL CHECKS PASSED')
