"""Health report for the Ark ReCode mod.

Reads both logs and prints what actually happened:
  launcher.log : safe-tier audit, game fingerprint, launcher warnings
  arkmod.log   : injection, hook state, hook calls, DLL warnings

Usage:
  python tools\\report.py                # default locations
  python tools\\report.py --dir <path>   # both files from <path> (for tests)
"""

from _paths import ROOT, MOD, DUMP, GAME, need_game
import argparse
import os
import re
import sys
from pathlib import Path

BASE = os.path.join(os.environ.get('LOCALAPPDATA', ''), 'ArkMod')
HERE = Path(__file__).resolve().parent.parent


def default_launcher_log():
    # RUN is the path the launcher is actually started from
    for name in ('RUN', 'out28', 'out27'):
        cand = os.path.join(HERE, name, 'launcher.log')
        if os.path.exists(cand):
            return cand
    return os.path.join(HERE, 'RUN', 'launcher.log')


def read(path):
    if not path or not os.path.exists(path):
        return ''
    return open(path, encoding='utf-8', errors='replace').read()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--dir')
    args = ap.parse_args()

    if args.dir:
        lpath = os.path.join(args.dir, 'launcher.log')
        dpath = os.path.join(args.dir, 'arkmod.log')
    else:
        lpath = default_launcher_log()
        dpath = os.path.join(BASE, 'arkmod.log')

    llog = read(lpath)
    dlog = read(dpath)

    print('launcher.log :', lpath if llog else 'not found')
    print('arkmod.log   :', dpath if dlog else 'not found')
    print()

    if llog:
        audit = re.findall(r'audit: (no injected module[^\n]*)', llog)
        print('safe audit   :', audit[-1] if audit else 'not run')
        fp = re.findall(r'game fingerprint (size=\d+ hash=[0-9A-F]+)', llog)
        print('fingerprint  :', fp[-1] if fp else 'none')
        shm = re.findall(r'shared memory: (\w+)', llog)
        print('shared mem   :', shm[-1] if shm else 'n/a')
        linj = re.findall(r'injected: base=(\w+)', llog)
        print('injection    :', 'yes' if linj else 'no (safe tier)')

    if dlog:
        mode = re.findall(r'ArkMod boot pid=\d+ mode=(\d)', dlog)
        print('dll mode     :', mode[-1] if mode else 'never loaded')
        hook = re.findall(r'hook installed', dlog)
        print('hook         :', f'{len(hook)} install(s)' if hook else 'never')
        hits = [int(x) for x in re.findall(r'(?:AddHP|AttRate) #(\d+)', dlog)]
        print('hook calls   :', max(hits) if hits else 0)
        ones = re.findall(r'one-hit -> (\d)', dlog)
        if ones:
            print('one-hit      :', 'on' if ones[-1] == '1' else 'off')
        inst = re.findall(r'AttRate #\d+ INSTANT', dlog)
        if inst:
            print('instant hits :', len(inst))
        integ = re.findall(r'process integrity=(\d+)', dlog)
        if integ:
            print('integrity    :', integ[-1])

    warns = [l for l in (llog + '\n' + dlog).splitlines() if 'WARNING' in l]
    print('warnings     :', len(warns))
    for w in warns[-8:]:
        print('   ', w.split('] ', 1)[-1])

    print()
    if any('module present in game while SAFE' in w for w in warns):
        print('VERDICT: safe tier audit failed, a module is inside the game.')
    elif any('game binary changed' in w for w in warns):
        print('VERDICT: game updated. Safe tier unaffected; risk tier uses signature scan.')
    elif any('injection failed' in w for w in warns):
        print('VERDICT: risk tier failed to attach; safe tier still active.')
    elif any('elevation denied' in w for w in warns):
        print('VERDICT: not elevated, game login may fail.')
    elif llog and 'no injected module' in llog and not dlog:
        print('VERDICT: safe tier verified clean - nothing injected.')
    elif not llog and not dlog:
        print('VERDICT: no runs recorded yet.')
    else:
        print('VERDICT: see warnings above.')


if __name__ == '__main__':
    main()
