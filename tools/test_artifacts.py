"""Build artifact checks: the two binaries must match each other.

The launcher resolves ArkModBoot/ArkModSetRisk by name inside the game, so a
DLL built without them would fail silently at runtime. This catches that.

Run:  python tools\\test_artifacts.py
"""

from _paths import ROOT, MOD, DUMP, GAME, need_game
import os
import sys

import pefile

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
_cands = sorted((ROOT / 'mod').glob('out*'))
OUT = str(_cands[-1]) if _cands else str(ROOT / 'mod' / 'out')
DLL = os.path.join(OUT, 'ArkMod.dll')
EXE = os.path.join(OUT, 'Ark Mod.exe')

failures = []


def check(name, ok, detail=''):
    print(('PASS  ' if ok else 'FAIL  ') + name + ('  ' + detail if detail else ''))
    if not ok:
        failures.append(name)


if not os.path.exists(DLL):
    print('SKIP: no built binaries in', OUT)
    print('      run mod\\build.bat first')
    sys.exit(0)

check('ArkMod.dll exists', os.path.exists(DLL))
check('Ark Mod.exe exists', os.path.exists(EXE))

if os.path.exists(DLL):
    pe = pefile.PE(DLL, fast_load=True)
    pe.parse_data_directories()
    names = [e.name.decode() for e in pe.DIRECTORY_ENTRY_EXPORT.symbols if e.name]
    check('export ArkModInit', 'ArkModInit' in names)
    check('export ArkModBoot', 'ArkModBoot' in names)
    check('export ArkModSetRisk', 'ArkModSetRisk' in names)
    check('export ArkModSetInstant', 'ArkModSetInstant' in names)
    check('export ArkModSetDmg', 'ArkModSetDmg' in names)
    check('export ArkModSetDef', 'ArkModSetDef' in names)
    check('export ArkModSetSpeed', 'ArkModSetSpeed' in names)
    check('DLL is 64-bit PE', pe.FILE_HEADER.Machine == 0x8664, hex(pe.FILE_HEADER.Machine))

    # the prologue bytes the DLL checks before patching must match the game
    src = open(os.path.join(HERE, 'mod', 'arkmod_stealth.cpp'), encoding='utf-8').read()
    check('prologue literal in DLL source', '0x44, 0x03, 0xC2' in src)

if os.path.exists(EXE):
    pe2 = pefile.PE(EXE, fast_load=True)
    pe2.parse_data_directories()
    check('launcher is 64-bit PE', pe2.FILE_HEADER.Machine == 0x8664, hex(pe2.FILE_HEADER.Machine))
    has_manifest = False
    if hasattr(pe2, 'DIRECTORY_ENTRY_RESOURCE'):
        has_manifest = any(t.id == 24 for t in pe2.DIRECTORY_ENTRY_RESOURCE.entries)
    check('launcher has manifest', has_manifest)

    # single-file distribution: the DLL rides inside the exe as RCDATA 101
    payload = None
    if hasattr(pe2, 'DIRECTORY_ENTRY_RESOURCE'):
        for t in pe2.DIRECTORY_ENTRY_RESOURCE.entries:
            if t.id != 10:      # RT_RCDATA
                continue
            for n in t.directory.entries:
                if n.id == 101:
                    ent = n.directory.entries[0].data.struct
                    payload = pe2.get_data(ent.OffsetToData, ent.Size)
    check('exe embeds the mod payload', payload is not None)
    if payload is not None and os.path.exists(DLL):
        check('payload is byte-identical to the DLL',
              payload == open(DLL, 'rb').read(),
              f'{len(payload)} vs {os.path.getsize(DLL)}')

    src = open(os.path.join(HERE, 'mod', 'launcher2.cpp'), encoding='utf-8').read()
    check('launcher asks for ArkModBoot', 'ArkModBoot' in src)
    check('launcher asks for ArkModSetRisk', 'ArkModSetRisk' in src)
    check('launcher asks for ArkModSetInstant', 'ArkModSetInstant' in src)
    check('launcher asks for ArkModSetDmg', 'ArkModSetDmg' in src)
    check('launcher asks for ArkModSetDef', 'ArkModSetDef' in src)
    check('launcher asks for ArkModSetSpeed', 'ArkModSetSpeed' in src)

# both must be built from the same tree state
if os.path.exists(DLL) and os.path.exists(EXE):
    dt = os.path.getmtime(DLL)
    et = os.path.getmtime(EXE)
    check('built together (within 120s)', abs(dt - et) < 120, f'{abs(dt-et):.0f}s')

SHARED = os.path.join(HERE, 'mod', 'shared.h')
DLLSRC = os.path.join(HERE, 'mod', 'arkmod_stealth.cpp')
EXESRC = os.path.join(HERE, 'mod', 'launcher2.cpp')
if os.path.exists(SHARED):
    sh = open(SHARED, encoding='utf-8').read()
    check('shared struct name', 'ArkModShared' in sh)
    check('shared struct has 7 longs + msg', sh.count('volatile LONG') == 8 and 'char          msg[192]' in sh)
    check('shared header packed', '#pragma pack(push, 1)' in sh)
    check('DLL includes shared.h', '#include "shared.h"' in open(DLLSRC, encoding='utf-8').read())
    check('launcher includes shared.h', '#include "shared.h"' in open(EXESRC, encoding='utf-8').read())

print()
if failures:
    print('FAILED:', ', '.join(failures))
    sys.exit(1)
print('ALL CHECKS PASSED')
