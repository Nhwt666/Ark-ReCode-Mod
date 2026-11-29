"""Offline checks for the Ark ReCode mod.

1. The 19-byte AddHP signature is unique in the image and maps to 0x7391C0.
   The function lives in the "il2cpp" section, not .text - a scanner that only
   looked at .text used to fall back to the hardcoded RVA.
2. Signature (scan.h) and prologue (DLL) match the real binary.
3. Safe tier cannot patch: "safe"/external never reaches ApplyRisk at startup.

Run:  python tools\\test_discovery.py
"""

from _paths import ROOT, MOD, DUMP, GAME, need_game

if not need_game():
    sys.exit(0)
import re
import sys
import pefile

GAME = str(GAME)
DLL = str(MOD / 'arkmod_stealth.cpp')
SCAN = str(MOD / 'scan.h')
EXPECTED_RVA = 0x7391C0

SIG = bytes.fromhex('4883EC28448B4130488B41284403C244894130')

failures = []


def check(name, ok, detail=''):
    print(('PASS  ' if ok else 'FAIL  ') + name + ('  ' + detail if detail else ''))
    if not ok:
        failures.append(name)


pe = pefile.PE(GAME, fast_load=True)
data = open(GAME, 'rb').read()

hits = []
for s in pe.sections:
    start = s.PointerToRawData
    size = min(s.SizeOfRawData, s.Misc_VirtualSize)
    blob = data[start:start + size]
    i = blob.find(SIG)
    while i != -1:
        hits.append((s.VirtualAddress + i, s.Name.decode(errors='replace').strip('\x00')))
        i = blob.find(SIG, i + 1)

check('signature found', len(hits) > 0)
check('signature unique', len(hits) == 1,
      ', '.join(f'{n}@{rva:#x}' for rva, n in hits))

if hits:
    rva, sect = hits[0]
    check('signature in il2cpp section', sect == 'il2cpp', sect)
    check('signature maps to 0x7391C0', rva == EXPECTED_RVA, hex(rva))
    check('binary has store after prologue',
          data[0x737DC0 + 15:0x737DC0 + 19] == bytes.fromhex('44894130'))

scan = open(SCAN, encoding='utf-8').read()
dll = open(DLL, encoding='utf-8').read()

m = re.search(r'static const BYTE kArkSignature\[19\] = \{(.*?)\};', scan, re.S)
check('kArkSignature in scan.h', m is not None)
if m:
    nums = [int(x, 16) for x in re.findall(r'0x([0-9A-Fa-f]{2})', m.group(1))]
    check('scan.h signature == binary', bytes(nums) == SIG)

m2 = re.search(r'static const BYTE kPrologue\[PROLOGUE_LEN\] = \{(.*?)\};', dll, re.S)
check('kPrologue in DLL', m2 is not None)
if m2:
    nums = [int(x, 16) for x in re.findall(r'0x([0-9A-Fa-f]{2})', m2.group(1))]
    check('kPrologue == first 15 bytes', bytes(nums) == SIG[:15])

check('fallback RVA in source', '0x7391C0u' in dll)
check('scanner scans every section', 'for (WORD i = 0; i < nt->FileHeader.NumberOfSections' in scan)
check('safe path maps to mode 4', 'return 4;' in dll)
check('DLL includes shared scan header', '#include "scan.h"' in dll)

guard = re.search(r'if \(mode == 1 \|\| mode == 3\)\s*\{[^}]*ApplyRisk\(true\)', dll, re.S)
check('ApplyRisk at startup only for mode 1/3', guard is not None)

check('safe guard watches code changes', 'WARN_CODE_MODIFIED' in dll and 'SafeGuard' in dll)

print()
if failures:
    print('FAILED:', ', '.join(failures))
    sys.exit(1)
print('ALL CHECKS PASSED')
