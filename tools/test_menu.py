"""Menu layout and quick-control invariants for the launcher.

The launcher is the only UI, so regressions here are felt immediately: rows
overlapping, a preset that silently only sets damage, a hotkey that changes a
value nobody can see. These checks parse the real geometry out of the source
and validate the arithmetic, then assert the preset/config/hotkey wiring.

Run:  python tools\\test_menu.py
"""

from _paths import ROOT, MOD, DUMP, GAME, need_game
import re
import sys

SRC = str(MOD / 'launcher2.cpp')
src = open(SRC, encoding='utf-8').read()

failures = []


def check(name, ok, detail=''):
    print(('PASS  ' if ok else 'FAIL  ') + name + ('  ' + detail if detail else ''))
    if not ok:
        failures.append(name)


def num(pattern):
    m = re.search(pattern, src)
    return int(m.group(1)) if m else None


MW = num(r'static const int MW = (\d+);')
MH = num(r'static const int MH = (\d+);')
check('menu width 468', MW == 468, str(MW))
check('menu height 476', MH == 476, str(MH))


def rows(fn, count=3):
    m = re.search(fn + r'\s*\(int i\)\s*\{\s*return RECT\{\s*([^}]*)\}', src)
    if not m:
        return []
    parts = [p.strip() for p in m.group(1).split(',')]
    out = []
    for i in range(count):
        out.append([eval(p, {'MW': MW, 'i': i}) for p in parts])
    return out


sliders = rows('static RECT TrackRect', 3)
presets = rows('static RECT PresetRect', 4)
toggles = rows('static RECT ToggleRect', 3)
buttons = rows('static RECT BtnRect', 2)
check('all four row groups found', all([sliders, presets, toggles, buttons]))

if all([sliders, presets, toggles, buttons]):
    slider_bottom = max(r[3] for r in sliders)
    preset_top = min(r[1] for r in presets)
    preset_bottom = max(r[3] for r in presets)
    toggle_top = min(r[1] for r in toggles)
    toggle_bottom = max(r[3] for r in toggles)
    button_top = min(r[1] for r in buttons)
    button_bottom = max(r[3] for r in buttons)

    check('presets clear the sliders', preset_top > slider_bottom,
          f'{slider_bottom} -> {preset_top}')
    check('toggles clear the presets', toggle_top > preset_bottom,
          f'{preset_bottom} -> {toggle_top}')
    check('buttons clear the toggles', button_top > toggle_bottom,
          f'{toggle_bottom} -> {button_top}')
    check('footer fits inside the menu', button_bottom + 40 <= MH,
          f'{button_bottom}+40 <= {MH}')

    check('presets never leave the frame',
          all(r[0] >= 16 and r[2] <= MW - 16 for r in presets))
    check('presets do not overlap each other',
          all(presets[i][2] <= presets[i + 1][0] for i in range(len(presets) - 1)))

# preset table: the four chips are the same values the slider cap allows
m = re.search(r'static const int kPresets\[4\] = \{([^}]*)\};', src)
check('preset table present', m is not None)
if m:
    vals = [int(x) for x in m.group(1).split(',')]
    check('preset values', vals == [2, 5, 10, 20], str(vals))
    check('presets within 1..20', all(1 <= v <= 20 for v in vals))

# one click sets both multipliers, pushes them, persists them
m = re.search(r'static void ApplyPreset\(int v\)(.*?)\n\}', src, re.S)
check('ApplyPreset body found', m is not None)
if m:
    b = m.group(1)
    check('preset sets damage', 'g_dmgLocal = v;' in b)
    check('preset sets defence', 'g_defLocal = v;' in b)
    check('preset pushes damage to the DLL', 'PushDmg((float)v)' in b)
    check('preset pushes defence to the DLL', 'PushDef((float)v)' in b)
    check('preset is saved', 'ConfigSave()' in b)
    check('preset shows a readout', 'ToastDmg' in b)

# clicking a chip must reach ApplyPreset
check('preset click wired', re.search(r'hit >= 30 && hit < 34.*?ApplyPreset\(kPresets', src) is not None)
check('preset rows are hit-testable', re.search(r'for \(int i = 0; i < 4; i\+\+\)\s*\{\s*RECT r = PresetRect', src) is not None)

# config: five keys, clamped on load, written on change and on exit
check('config path used', 'ConfigPath("config.ini", g_cfgPath)' in src)
m = re.search(r'static void ConfigLoad\(\)(.*?)\n\}', src, re.S)
check('ConfigLoad body found', m is not None)
if m:
    b = m.group(1)
    for key in ('dmg=', 'def=', 'instant=', 'speed=', 'x=', 'y='):
        check(f'load reads {key}', key in b)
    check('loaded multipliers are clamped', b.count('ClampMult(v)') == 2)
    check('loaded position is validated', 'GetSystemMetrics(SM_CXVIRTUALSCREEN)' in b)

m = re.search(r'static void ConfigSave\(\)(.*?)\n\}', src, re.S)
check('ConfigSave body found', m is not None)
if m:
    b = m.group(1)
    for key in ('dmg=', 'def=', 'instant=', 'speed=', 'x=', 'y='):
        check(f'save writes {key}', key in b)

i_push = src.find('if (which == 0) PushDmg((float)g_dmgLocal);')
i_save = src.find('ConfigSave();', i_push) if i_push >= 0 else -1
check('config saved on slider release', 0 <= i_push < i_save < i_push + 500)
check('config saved on menu drag end', re.search(r'g_winX = wr\.left; g_winY = wr\.top; \}\s*ConfigSave\(\);', src) is not None)
check('config saved on exit', re.search(r'ConfigSave\(\);\s*// final values', src) is not None)
check('menu opens at the saved position', 'g_winX, g_winY, MW, MH' in src)

# hotkeys: F1/F2/F3 only, plus 0 for the menu
check('F1 lowers damage', re.search(r'if \(f1 && !kF1\) StepDmg\(-1\);', src) is not None)
check('F2 raises damage', re.search(r'if \(f2 && !kF2\) StepDmg\(\+1\);', src) is not None)
check('F3 toggles one-hit', re.search(r'if \(f3 && !kF3\) StepInstant\(\);', src) is not None)
check('menu key still 0', 'GetAsyncKeyState(0x30)' in src)
calls = re.findall(r'GetAsyncKeyState\(([^)]*)\)', src)
check('exactly four polled keys', len(calls) == 4, str(calls))

m = re.search(r'static void StepDmg\(int dir\)(.*?)\n\}', src, re.S)
check('StepDmg body found', m is not None)
if m:
    b = m.group(1)
    check('step chain ends at the cap', '20' in b)
    check('step clamps to the chain', 'idx > 7' in b)
    check('step pushes to the DLL', 'PushDmg(' in b)
    check('step persists', 'ConfigSave()' in b)
    check('step shows a readout', 'ToastDmg(' in b)

# toast: visible feedback for keys pressed while the menu is hidden
check('toast window created', 'CreateToast()' in src)
check('toast hides itself', re.search(r'GetTickCount\(\) - g_toastExpire', src) is not None)
check('toast is a tool window', 'WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT' in src)
check('toast excludes capture', src.count('SetWindowDisplayAffinity(g_toast') >= 1)

# turning RISK on has to hand the DLL the values already on screen, otherwise a
# preset picked while SAFE is silently ignored for the whole session
i_risk = src.find('RemoteCall(g_setRiskProc, (void*)1);')
i_dmg = src.find('PushDmg((float)g_dmgLocal);', i_risk)
i_def = src.find('PushDef((float)g_defLocal);', i_dmg)
check('risk on pushes damage first', 0 < i_risk < i_dmg < i_def)
check('risk on pushes speed too', src.find('PushSpeed((float)g_speedQ / 100.0f);', i_risk) > 0)
check('risk off clears one-hit', 'InterlockedExchange(&g_instant, 0);   // hook is gone' in src)
check('config saves the one-hit intent', '(long)g_instantWanted, (long)g_speedQ' in src)

# speed slider: 1.00x .. 5.00x in quarter steps
check('speed range constants', 'kSpeedMin = 100' in src and 'kSpeedMax = 500' in src)
check('speed step is a quarter', 'kSpeedStep = 25' in src)
check('speed row drawn', 'DrawSliderFrac(dc, TrackRect(2)' in src)
check('speed row labelled', '"Game speed"' in src and '"x%.2f"' in src)
check('three sliders hit-testable',
      re.search(r'for \(int i = 0; i < 3; i\+\+\)\s*\{\s*RECT tr = TrackRect', src) is not None)
check('speed snaps to the step',
      re.search(r'q = kSpeedMin \+ \(\(q - kSpeedMin\) / kSpeedStep\) \* kSpeedStep;', src) is not None)
check('speed pushed on release', 'PushSpeed((float)g_speedQ / 100.0f);' in src)
check('speed pushed over the wire', re.search(r'static void PushSpeed\(float v\)(.*?)\n\}', src, re.S) is not None)
check('speed export resolved by name', 'RemoteProc("ArkModSetSpeed")' in src)
check('missing speed export warns', 'DLL has no speed export' in src)
check('speed clamped in config', 'if (v > 500) v = 500;' in src)

print()
if failures:
    print('FAILED:', ', '.join(failures))
    sys.exit(1)
print('ALL CHECKS PASSED')
