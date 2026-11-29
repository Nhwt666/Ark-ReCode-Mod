"""Static invariants for the external (SAFE) launcher.

The whole point of the safe tier is that it never touches the game process.
These checks enforce that in the source, so a later edit cannot quietly
reintroduce injection on the safe path. They also cover the launcher-side
warning system that works without any DLL.

Run:  python tools\\test_launcher.py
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


def strip_comments(s):
    s = re.sub(r'/\*.*?\*/', '', s, flags=re.S)
    return re.sub(r'//[^\n]*', '', s)


code = strip_comments(src)

# 1. injection only on the risk branch
inject_calls = re.findall(r'!\s*Inject\s*\(\s*\)', code)
check('Inject() called exactly once', len(inject_calls) == 1, f'calls={len(inject_calls)}')
check('Inject() defined once', code.count('static bool Inject()') == 1)

m = re.search(r'static void SetRisk\(bool on\)(.*?)\n\}', code, re.S)
check('SetRisk body found', m is not None)
if m:
    body = m.group(1)
    check('injection only on the "on" branch', 'if (!Inject())' in body)
    check('risk off calls SetRisk(0) remotely', 'g_setRiskProc, (void*)0' in body)
    check('risk on calls SetRisk(1) remotely', 'g_setRiskProc, (void*)1' in body)

# 2. no process-opening API outside the injection helper
for api in ('OpenProcess(', 'CreateRemoteThread('):
    check(f'{api} bounded', code.count(api) <= 2, f'count={code.count(api)}')
check('WriteProcessMemory bounded', code.count('WriteProcessMemory') <= 2,
      str(code.count('WriteProcessMemory')))

# 3. safe path ops use plain window APIs
check('resize uses SetWindowLongPtr', 'SetWindowLongPtrA(g_gameWnd' in code)
check('resize uses SetWindowPos', 'SetWindowPos(g_gameWnd' in code)
check('console hidden', 'FreeConsole()' in code)
check('capture exclusion', 'SetWindowDisplayAffinity' in code)
check('empty window title', '"SysStatusWnd", ""' in code)
check('waits for game exit', 'WaitForSingleObject(g_gameProc, 0)' in code)

# 4. warning system works without the DLL
check('launcher Warn() present', 'static void Warn(int bit, const char* msg)' in code)
check('fingerprint reads GameAssembly', 'GameAssembly.dll' in code and 'CheckGameFingerprint' in code)
check('fingerprint stored', 'launcher_fp.txt' in code)
check('update warning bit 16', 'Warn(16, "game binary changed since last run")' in code)
check('window-missing warning', 'Warn(64,' in code)
check('injection-failure warning', 'Warn(128,' in code)
check('runtime audit for safe tier', 'AuditNoInjection' in code and 'Warn(32,' in code)
check('audit only looks, does not inject',
      'EnumProcessModulesEx(g_gameProc' in code)
check('warnings shown in menu', 'g_warnMsg' in code and 'RGB(240, 106, 106)' in code)

check('child integrity warning', 'game not elevated - login may fail' in code)
check('version mismatch warning', 'launcher/DLL version mismatch' in code)

# Single file: the DLL is embedded, and a running game is attached to instead of
# being started a second time.
check('payload resource id', '#define IDR_ARKMOD_DLL 101' in code)
check('payload is read from the exe', 'FindResourceW(' in code and 'LockResource(' in code)
check('payload written to temp', 'GetTempPathW' in code and 'WritePayload(' in code)
check('DLL beside the exe still wins', 'payload: ArkMod.dll beside the exe' in code)
check('attach to running game', 'FindGamePid(' in code and 'QueryFullProcessImageNameW' in code)
check('attach by image name', '_wcsicmp(base, L"Ark ReCode.exe")' in code)
check('no second copy when running', 'game found (pid=' in code)
check('menu opens on attach', 'g_menuVisible = true;' in code and 'menu shown on attach' in code)
check('waits on the attached process', 'WaitForSingleObject(g_gameProc, 0)' in code)
check('game path is remembered', 'game=%s' in code and "strncmp(line, \"game=\", 5)" in code)
check('file picker when not found', 'PickGameExe' in code and 'GetOpenFileNameW' in code)

print()
if failures:
    print('FAILED:', ', '.join(failures))
    sys.exit(1)
print('ALL CHECKS PASSED')
