"""End-to-end test of the warning pipeline: synthetic logs -> report.py verdict.

Covers: clean safe run, game updated, injection failure, audit failure,
and a risk run with hook calls.

Run:  python tools\\test_report.py
"""

from _paths import ROOT, MOD, DUMP, GAME, need_game
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REPORT = os.path.join(HERE, 'tools', 'report.py')

failures = []


def run_case(name, launcher_log, dll_log, expect):
    tmp = os.path.join(HERE, 'tmp_test', name.replace(' ', '_'))
    os.makedirs(tmp, exist_ok=True)
    try:
        if launcher_log is not None:
            open(os.path.join(tmp, 'launcher.log'), 'w', encoding='utf-8').write(launcher_log)
        if dll_log is not None:
            open(os.path.join(tmp, 'arkmod.log'), 'w', encoding='utf-8').write(dll_log)

        out = subprocess.run([sys.executable, REPORT, '--dir', tmp],
                             capture_output=True, text=True, timeout=60)
        text = out.stdout + out.stderr
        ok = expect in text
        print(('PASS  ' if ok else 'FAIL  ') + name)
        if not ok:
            print('      expected:', expect)
            print('      got:', text.strip().splitlines()[-1:])
            failures.append(name)
        return text
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


SAFE_LOG = (
    'launcher start integrity=12288\n'
    'game fingerprint size=66575360 hash=ABCD1234\n'
    'audit: no injected module in game (safe tier)\n'
)

run_case('clean safe run', SAFE_LOG, None,
         'safe tier verified clean')

run_case('game updated',
         SAFE_LOG + 'WARNING [16]: game binary changed since last run\n', None,
         'game updated')

run_case('injection failed',
         SAFE_LOG + 'WARNING [128]: injection failed, staying SAFE\n', None,
         'risk tier failed to attach')

run_case('safe audit failed',
         'WARNING [32]: module present in game while SAFE\n', None,
         'safe tier audit failed')

RISK_DLL = (
    'ArkMod boot pid=1234 mode=1\n'
    'process integrity=12288\n'
    'hook installed at 7FFC1C2091C0 (base 7FFC1BAD0000)\n'
    'AddHP #5 delta=-120 camp=1 player=0\n'
)

text = run_case('risk run reports hook calls', SAFE_LOG, RISK_DLL, 'hook calls   : 5')
if 'hook calls   : 5' not in text:
    failures.append('risk counters')

text = run_case('risk run shows integrity', SAFE_LOG, RISK_DLL, 'integrity    : 12288')
if 'integrity    : 12288' not in text:
    failures.append('integrity')

print()
if failures:
    print('FAILED:', ', '.join(failures))
    sys.exit(1)
print('ALL CHECKS PASSED')
