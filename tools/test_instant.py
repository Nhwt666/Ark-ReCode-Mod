"""One-hit kill must stay independent of the damage multiplier settings.

History: instant used to be set to 1000x and then clamped straight back down by
the stealth cap, and it only ran when the damage toggle was on. Both made the
switch look broken. These checks pin the fix in place.

Run:  python tools\\test_instant.py
"""

from _paths import ROOT, MOD, DUMP, GAME, need_game
import re
import sys

SRC = str(MOD / 'arkmod_stealth.cpp')
src = open(SRC, encoding='utf-8').read()

failures = []


def check(name, ok, detail=''):
    print(('PASS  ' if ok else 'FAIL  ') + name + ('  ' + detail if detail else ''))
    if not ok:
        failures.append(name)


m = re.search(r'#define INSTANT_MULT\s+([\d.]+)f', src)
check('INSTANT_MULT defined', m is not None)
mult = float(m.group(1)) if m else 0
check('instant multiplier is large', mult >= 1000, f'{mult}')
check('instant multiplier is not absurd', mult <= 10000, f'{mult}')

# the hook body around the enemy branch
hook = re.search(r'static float __fastcall AttRate_Hook(.*?)\n\}\n', src, re.S)
check('AttRate_Hook found', hook is not None)

if hook:
    body = hook.group(1)
    check('instant reads its own flag', 'bool instant = InterlockedCompareExchange(&g_instant, 1, 1) != 0;' in body)
    check('instant is not gated by the damage toggle', 'if (instant || dmgOn)' in body)
    check('instant overrides the rate directly', 'out = rate * INSTANT_MULT;' in body)
    check('instant publishes to shared memory', 'g_shm->instant = 1;' in body)

    i_inst = body.find('if (instant)')
    i_else = body.find('else', i_inst)
    check('instant branch exists', i_inst >= 0 and i_else > i_inst)

    if i_inst >= 0 and i_else > i_inst:
        inst_branch = body[i_inst:i_else]
        normal_branch = body[i_else:]
        check('instant is not noised', 'Noise()' not in inst_branch)
        check('instant is not stealth-capped', 'g_stealth' not in inst_branch)
        check('normal damage keeps noise', 'Noise()' in normal_branch)
        check('normal damage keeps the 20x cap', 'm > 20.0f' in normal_branch)

    check('rate is clamped before return', body.count('1.0e9f') >= 2)
    check('instant is logged distinctly', '"INSTANT"' in body)

# the dead-but-present AddHP hook must agree: instant happens outside the toggle
addhp = re.search(r'static void __fastcall AddHP_Hook(.*?)\n\}\n', src, re.S)
check('AddHP_Hook found', addhp is not None)
if addhp:
    b = addhp.group(1)
    i_dmg = b.find('g_dmgOn, 1, 1')
    i_inst = b.find('g_instant, 1, 1')
    check('AddHP instant runs even with damage off', i_inst > i_dmg > 0)
    check('AddHP instant zeroes the target', 'delta = -hp;' in b)

# the export has to exist for the launcher
check('ArkModSetInstant export', 'ArkModSetInstant(LPVOID p)' in src)
m = re.search(r'ArkModSetInstant\(LPVOID p\)(.*?)\n\}', src, re.S)
if m:
    b = m.group(1)
    check('export stores the flag', 'InterlockedExchange(&g_instant, on);' in b)
    check('export mirrors the flag', 'g_shm->instant = on;' in b)
    check('export logs the multiplier', 'INSTANT_MULT' in b)

print()
if failures:
    print('FAILED:', ', '.join(failures))
    sys.exit(1)
print('ALL CHECKS PASSED')
