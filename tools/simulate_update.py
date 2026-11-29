"""Simulates a game update and checks the scanner survives it.

Takes the real GameAssembly.dll, inserts 4 KB at the start of the il2cpp
section content and shifts every later section's raw offset. The function ends
up at a different RVA - exactly what an update does - while the file stays a
valid PE.

Then runs tools/check_build.py on the modified copy and asserts it reports the
moved RVA and still finds the signature.

Run:  python tools\\simulate_update.py
Exit 0 = scanner survives the simulated update.
"""

from _paths import ROOT, MOD, DUMP, GAME, need_game

if not need_game():
    sys.exit(0)
import os
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = str(GAME)
WORK = os.path.join(HERE, 'tmp_sim')
DST = os.path.join(WORK, 'GameAssembly_sim.dll')
SHIFT = 0x1000


def section_headers(data):
    e_lfanew = struct.unpack_from('<I', data, 0x3C)[0]
    nsec = struct.unpack_from('<H', data, e_lfanew + 6)[0]
    opt_size = struct.unpack_from('<H', data, e_lfanew + 20)[0]
    first = e_lfanew + 24 + opt_size
    out = []
    for i in range(nsec):
        off = first + i * 40
        name = data[off:off + 8].rstrip(b'\x00').decode(errors='replace')
        vsize = struct.unpack_from('<I', data, off + 8)[0]
        raw_ptr = struct.unpack_from('<I', data, off + 20)[0]
        raw_size = struct.unpack_from('<I', data, off + 16)[0]
        out.append((name, off, vsize, raw_ptr, raw_size))
    return out


def main():
    data = bytearray(open(SRC, 'rb').read())
    secs = section_headers(data)

    target = next((s for s in secs if s[0] == 'il2cpp'), None)
    if not target:
        print('FAIL il2cpp section not found')
        return 1
    _, _, _, raw_ptr, _ = target

    # insert the padding at the start of il2cpp content
    data[raw_ptr:raw_ptr] = b'\x90' * SHIFT

    # every section that started at or after the insertion point moves back
    for name, off, vsize, rp, rs in secs:
        if rp > raw_ptr:
            struct.pack_into('<I', data, off + 20, rp + SHIFT)
        if name == 'il2cpp':
            struct.pack_into('<I', data, off + 8, vsize + SHIFT)
            struct.pack_into('<I', data, off + 16, rs + SHIFT)

    os.makedirs(WORK, exist_ok=True)
    open(DST, 'wb').write(data)
    print('simulated build:', DST, len(data), 'bytes')

    out = subprocess.run([sys.executable, os.path.join(HERE, 'tools', 'check_build.py'), DST],
                         capture_output=True, text=True, timeout=300)
    text = out.stdout + out.stderr
    print(text)

    ok = ('signature : found once' in text) and ('il2cpp' in text) and ('0x73a1c0' in text)
    print('RESULT:', 'PASS - scanner followed the moved function' if ok else 'FAIL')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
