"""Compatibility check for any GameAssembly.dll build.

After a game update, point this at the new binary:

    python tools\\check_build.py "C:\\Program Files\\Ark ReCode\\GameAssembly.dll"

It reports whether the 19-byte AddHP signature is still present, in which
section, and at what RVA. Exit code 0 = the mod will find it on its own.

No game process is touched: the file is only read.
"""

from _paths import ROOT, MOD, DUMP, GAME, need_game
import sys

try:
    import pefile
except ImportError:
    print('pip install pefile')
    sys.exit(2)

SIG = bytes.fromhex('4883EC28448B4130488B41284403C244894130')
EXPECTED_RVA = 0x7391C0


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else \
        str(GAME)

    pe = pefile.PE(path, fast_load=True)
    data = open(path, 'rb').read()

    hits = []
    for s in pe.sections:
        start = s.PointerToRawData
        size = min(s.SizeOfRawData, s.Misc_VirtualSize)
        blob = data[start:start + size]
        i = blob.find(SIG)
        while i != -1:
            hits.append((s.VirtualAddress + i,
                         s.Name.decode(errors='replace').strip('\x00')))
            i = blob.find(SIG, i + 1)

    print('file      :', path)
    print('size      :', len(data))
    print('sections  :', ', '.join(
        s.Name.decode(errors='replace').strip('\x00') for s in pe.sections))
    print()

    if not hits:
        print('signature : NOT FOUND')
        print()
        print('RESULT: this build is not compatible. The mod would fall back to the')
        print('        hardcoded RVA and warn; do not enable RISK on it.')
        return 1

    if len(hits) > 1:
        print('signature : found %d times (ambiguous)' % len(hits))
        for rva, name in hits:
            print('   %-10s %#x' % (name, rva))
        print()
        print('RESULT: ambiguous build, the mod picks the first match.')
        return 1

    rva, section = hits[0]
    print('signature : found once')
    print('section   :', section)
    print('rva       :', hex(rva))
    print('expected  :', hex(EXPECTED_RVA))
    print()

    if rva == EXPECTED_RVA:
        print('RESULT: same RVA as the tested build - mod works as-is.')
    else:
        print('RESULT: RVA moved by', hex(abs(rva - EXPECTED_RVA)) + '.')
        print('        The signature scan handles it; no rebuild needed.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
