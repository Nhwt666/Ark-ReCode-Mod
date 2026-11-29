"""Finds who calls a given function RVA inside GameAssembly.dll.

Usage: python tools\\find_callers.py 0x7391C0
"""

from _paths import ROOT, MOD, DUMP, GAME, need_game

if not need_game():
    sys.exit(0)
import re
import struct
import sys

import pefile

GAME = str(GAME)
DUMP = str(DUMP)

TARGET = int(sys.argv[1], 16) if len(sys.argv) > 1 else 0x7391C0

pe = pefile.PE(GAME, fast_load=True)
data = open(GAME, 'rb').read()

# RVA -> name from dump.cs
rva2name = {}
for m in re.finditer(r'// RVA: 0x([0-9A-Fa-f]+).*?\n([^\n]*)', open(DUMP, encoding='utf-8', errors='replace').read()):
    line = m.group(2).strip()
    nm = re.search(r'(\w+)\s*\(', line)
    if nm:
        rva2name.setdefault(int(m.group(1), 16), nm.group(1))

# find the section containing the target so we know its load range
target_sec = None
for s in pe.sections:
    if s.VirtualAddress <= TARGET < s.VirtualAddress + s.Misc_VirtualSize:
        target_sec = s
        break
if not target_sec:
    print('target not inside any section'); sys.exit(1)

callers = []
for s in pe.sections:
    if not (s.Characteristics & 0x20000000):   # IMAGE_SCN_MEM_EXECUTE
        continue
    start = s.VirtualAddress
    raw = s.PointerToRawData
    blob = data[raw:raw + s.Misc_VirtualSize]
    for i in range(len(blob) - 5):
        if blob[i] != 0xE8:
            continue
        rel = struct.unpack_from('<i', blob, i + 1)[0]
        # caller RVA is section VA + i, call target = caller + 5 + rel
        caller = start + i
        if caller + 5 + rel == TARGET:
            callers.append(caller)

print(f'target {TARGET:#x}: {len(callers)} callers')
for c in sorted(callers):
    print(f'  caller {c:#x}  {rva2name.get(c, "?")}')
