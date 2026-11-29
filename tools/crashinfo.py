"""Reads the faulting address and stack pointer out of a Unity crash minidump.

Usage: python tools\\crashinfo.py <crash.dmp> [module_base hex]

Prints the exception code, the faulting instruction pointer (mapped to the
module if a base is given), RSP alignment and the last few stack words.
"""

from _paths import ROOT, MOD, DUMP, GAME, need_game
import struct
import sys

path = sys.argv[1]
base = int(sys.argv[2], 16) if len(sys.argv) > 2 else None

d = open(path, 'rb').read()
if d[:4] != b'MDMP':
    sys.exit('not a minidump')

nstreams, dir_rva = struct.unpack_from('<II', d, 8)
streams = {}
for i in range(nstreams):
    t, size, rva = struct.unpack_from('<III', d, dir_rva + i * 12)
    streams[t] = (size, rva)

if 6 not in streams:
    sys.exit('no exception stream')

size, rva = streams[6]
thread_id = struct.unpack_from('<I', d, rva)[0]
code, flags, rec, addr = struct.unpack_from('<IIQQ', d, rva + 8)
nparams = struct.unpack_from('<I', d, rva + 0x20)[0]
ctx_size, ctx_rva = struct.unpack_from('<II', d, rva + 0xA0)

names = {
    0xC0000005: 'ACCESS_VIOLATION',
    0xC000001D: 'ILLEGAL_INSTRUCTION',
    0xC0000094: 'INT_DIVIDE_BY_ZERO',
    0xC0000409: 'STACK_BUFFER_OVERRUN / fastfail',
    0x80000003: 'BREAKPOINT',
    0xC0000006: 'IN_PAGE_ERROR',
}

print('thread      :', thread_id)
print('code        :', hex(code), names.get(code, ''))
print('flags       :', hex(flags))
print('fault addr  :', hex(addr))
if base is not None:
    print('module +    :', hex(addr - base))
print('params      :', nparams)

if ctx_size and ctx_rva:
    rip = struct.unpack_from('<Q', d, ctx_rva + 0xF8)[0]
    rsp = struct.unpack_from('<Q', d, ctx_rva + 0x98)[0]
    rax = struct.unpack_from('<Q', d, ctx_rva + 0x78)[0]
    rdi = struct.unpack_from('<Q', d, ctx_rva + 0xB0)[0]
    print('rip         :', hex(rip), f'(module + {hex(rip - base)})' if base else '')
    print('rsp         :', hex(rsp), 'aligned16' if rsp % 16 == 0 else f'MISALIGNED ({rsp % 16})')
    print('rax         :', hex(rax))
    print('rdi         :', hex(rdi))

    if 0xC0000005 == code:
        info = [struct.unpack_from('<Q', d, rva + 0x28 + i * 8)[0] for i in range(2)]
        print('access      :', hex(info[0]), '(0=read, 1=write, 8=execute)')
        print('target      :', hex(info[1]))

    # stack walk without symbols: map each qword to a module by known ranges
    mods = []
    for arg in sys.argv[3:]:
        name, _, basehex = arg.partition('=')
        mods.append((name, int(basehex, 16)))

    print()
    print('stack:')
    for i in range(32):
        try:
            v = struct.unpack_from('<Q', d, rsp + i * 8)[0]
        except struct.error:
            break
        tag = ''
        for name, b in mods:
            if b <= v < b + 0x8000000:
                tag = f'  {name}+{hex(v - b)}'
                break
        print(f'  rsp+{i*8:03x}  {v:016x}{tag}')
