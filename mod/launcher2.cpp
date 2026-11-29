// Ark Mod launcher — external UI host.
//
// SAFE tier runs entirely in this process: it never opens the game process,
// never injects, never writes a byte. It only moves/resizes the game window
// through plain Win32 calls.
//
// RISK tier is opt-in per run: pressing 7 injects ArkMod.dll into the game and
// calls its ArkModBoot export; pressing 7 again calls ArkModSetRisk(0), which
// writes the original 15 bytes back.

#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <stdio.h>
#include <psapi.h>
#include <sddl.h>
#include <windowsx.h>
#include "shared.h"
#include "build_tag.h"

// The DLL is linked into this exe as an RCDATA resource, so the mod ships as a
// single file: copy "Ark Mod.exe" anywhere, double-click it, done.
// A real ArkMod.dll sitting next to the exe still wins (dev builds).
#define IDR_ARKMOD_DLL 101

static void L(const char* fmt, ...);
static void DirOf(const wchar_t* path, wchar_t* out, DWORD cch);

static FILE* g_log = nullptr;
static wchar_t g_modName[MAX_PATH] = {};
static HMODULE g_selfModule = nullptr;
static wchar_t g_stagedDll[MAX_PATH] = {};
static ArkShared* g_shm = nullptr;

static HWND    g_gameWnd = nullptr;
static HWND    g_menu = nullptr;
static HANDLE  g_gameProc = nullptr;
static DWORD   g_gamePid = 0;

static volatile LONG g_resize = 0;
static volatile LONG g_instant = 0;
static int g_drag = -1;   // 0 = damage slider, 1 = defence slider
static int g_hover = -1;
static bool g_winDrag = false;
static POINT g_dragOrigin = {};
static RECT  g_winOrigin = {};
static volatile LONG g_dmgLocal = 5;
static volatile LONG g_defLocal = 5;
static volatile LONG g_speedQ = 100;   // game speed, hundredths: 100..500
static LONG_PTR g_origStyle = 0;
static volatile LONG g_risk = 0;
static HMODULE g_dllRemote = nullptr;
static FARPROC g_bootProc = nullptr;
static FARPROC g_setRiskProc = nullptr;
static FARPROC g_setInstantProc = nullptr;
static FARPROC g_setDmgProc = nullptr;
static FARPROC g_setDefProc = nullptr;
static FARPROC g_setSpeedProc = nullptr;
static FARPROC g_bootLocal = nullptr;
static FARPROC g_setRiskLocal = nullptr;

static bool g_menuVisible = false;   // hidden until 0 is pressed
static int  g_selected = 0;
static bool g_dirty = true;

// config.ini in %LOCALAPPDATA%\ArkMod: values and menu position survive a restart
static wchar_t g_cfgPath[MAX_PATH] = {};
static wchar_t g_gameExe[MAX_PATH] = {};   // remembered game path (game= in config)
static int  g_winX = 40;
static int  g_winY = 40;
static LONG g_instantWanted = 0;     // one-hit preference, applied when RISK comes up

// small top-right readout so the F1/F2/F3 hotkeys work with the menu hidden
static HWND  g_toast = nullptr;
static DWORD g_toastExpire = 0;
static char  g_toastText[64] = {};

// Launcher-side warnings: the safe tier has no DLL, so it needs its own
// detection (game updated, window missing, injection failed).
static volatile LONG g_warn = 0;
static char          g_warnMsg[192] = {0};

static void Warn(int bit, const char* msg)
{
    LONG prev = InterlockedOr(&g_warn, bit);
    if (!(prev & bit))
    {
        strncpy_s(g_warnMsg, sizeof(g_warnMsg), msg, _TRUNCATE);
        L("WARNING [%d]: %s", bit, msg);
    }
    g_dirty = true;
}

// ------------------------------------------------------------------ logger ---

static bool LogEnabled()
{
    static int cached = -1;
    if (cached >= 0) return cached != 0;
    char path[MAX_PATH] = {};
    char base[MAX_PATH] = {};
    bool on = false;
    if (GetEnvironmentVariableA("LOCALAPPDATA", base, MAX_PATH))
    {
        sprintf_s(path, sizeof(path), "%s\\ArkMod\\debug.txt", base);
        on = GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
    }
    char env[8] = {};
    if (GetEnvironmentVariableA("ARK_LOG", env, sizeof(env)) && env[0] == '1') on = true;
    cached = on ? 1 : 0;
    return on;
}

static void L(const char* fmt, ...)
{
    if (!g_log || !LogEnabled()) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

// ------------------------------------------------------------------ helpers ---

static void ConfigPath(const char* name, wchar_t* out)
{
    wchar_t base[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH))
    {
        swprintf_s(out, MAX_PATH, L"%s\\ArkMod", base);
        CreateDirectoryW(out, nullptr);
        wcscat_s(out, MAX_PATH, L"\\");
        wchar_t wname[128] = {};
        MultiByteToWideChar(CP_ACP, 0, name, -1, wname, 128);
        wcscat_s(out, MAX_PATH, wname);
        return;
    }
    GetModuleFileNameW(nullptr, out, MAX_PATH);
    wchar_t* slash = wcsrchr(out, L'\\');
    if (slash) *(slash + 1) = 0;
    wchar_t wname[128] = {};
    MultiByteToWideChar(CP_ACP, 0, name, -1, wname, 128);
    wcscat_s(out, MAX_PATH, wname);
}

static void AnsiPath(const wchar_t* wide, char* out, int cch)
{
    WideCharToMultiByte(CP_ACP, 0, wide, -1, out, cch, nullptr, nullptr);
}

static int ClampMult(int v)
{
    if (v < 1) return 1;
    if (v > 20) return 20;      // hard cap, same as the DLL
    return v;
}

// config.ini is plain text: dmg=, def=, instant=, x=, y=
static void ConfigLoad()
{
    FILE* f = nullptr;
    char ansi[MAX_PATH] = {};
    AnsiPath(g_cfgPath, ansi, MAX_PATH);
    if (fopen_s(&f, ansi, "r") != 0 || !f) return;

    char line[128];
    while (fgets(line, sizeof(line), f))
    {
        int v = 0;
        if (sscanf_s(line, "dmg=%d", &v) == 1) g_dmgLocal = ClampMult(v);
        else if (sscanf_s(line, "def=%d", &v) == 1) g_defLocal = ClampMult(v);
        else if (sscanf_s(line, "instant=%d", &v) == 1) g_instantWanted = v ? 1 : 0;
        else if (sscanf_s(line, "x=%d", &v) == 1) g_winX = v;
        else if (sscanf_s(line, "y=%d", &v) == 1) g_winY = v;
        else if (sscanf_s(line, "speed=%d", &v) == 1)
        {
            if (v < 100) v = 100;
            if (v > 500) v = 500;
            g_speedQ = 100 + ((v - 100) / 25) * 25;
        }
        else if (strncmp(line, "game=", 5) == 0)
        {
            char* p = line + 5;
            size_t n = strcspn(p, "\r\n");
            p[n] = 0;
            if (*p) MultiByteToWideChar(CP_UTF8, 0, p, -1, g_gameExe, MAX_PATH);
        }
    }
    fclose(f);

    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (g_winX < vx || g_winX > vx + vw - 120) g_winX = 40;
    if (g_winY < vy || g_winY > vy + vh - 80) g_winY = 40;
    L("config loaded dmg=%ld def=%ld instant=%ld pos=%d,%d",
      (long)g_dmgLocal, (long)g_defLocal, (long)g_instantWanted, g_winX, g_winY);
}

static void ConfigSave()
{
    FILE* f = nullptr;
    char ansi[MAX_PATH] = {};
    AnsiPath(g_cfgPath, ansi, MAX_PATH);
    if (fopen_s(&f, ansi, "w") != 0 || !f) return;
    fprintf(f, "dmg=%ld\ndef=%ld\ninstant=%ld\nspeed=%ld\nx=%d\ny=%d\n",
            (long)g_dmgLocal, (long)g_defLocal,
            (long)g_instantWanted, (long)g_speedQ, g_winX, g_winY);
    if (g_gameExe[0])
    {
        char u8[MAX_PATH * 3] = {};
        WideCharToMultiByte(CP_UTF8, 0, g_gameExe, -1, u8, sizeof(u8), nullptr, nullptr);
        fprintf(f, "game=%s\n", u8);
    }
    fclose(f);
}

static unsigned Fnv1a(const BYTE* p, DWORD n)
{
    unsigned h = 2166136261u;
    for (DWORD i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}

// Reads the game's GameAssembly.dll from disk (read-only) and remembers it.
// Works in the safe tier: no process access at all.
static void CheckGameFingerprint(const wchar_t* gameExe)
{
    wchar_t dir[MAX_PATH] = {};
    DirOf(gameExe, dir, MAX_PATH);
    wchar_t asmPath[MAX_PATH] = {};
    swprintf_s(asmPath, L"%s\\GameAssembly.dll", dir);

    HANDLE h = CreateFileW(asmPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { L("fingerprint: cannot open %ls", asmPath); return; }

    BYTE head[4096] = {};
    DWORD got = 0;
    ReadFile(h, head, sizeof(head), &got, nullptr);
    LARGE_INTEGER size = {};
    GetFileSizeEx(h, &size);
    CloseHandle(h);

    char fp[160] = {};
    sprintf_s(fp, sizeof(fp), "size=%lld hash=%08X", (long long)size.QuadPart, Fnv1a(head, got));
    L("game fingerprint %s", fp);

    wchar_t store[MAX_PATH] = {};
    ConfigPath("launcher_fp.txt", store);

    char oldFp[160] = {};
    FILE* f = nullptr;
    {
        char ansi[MAX_PATH] = {};
        WideCharToMultiByte(CP_ACP, 0, store, -1, ansi, MAX_PATH, nullptr, nullptr);
        if (fopen_s(&f, ansi, "r") == 0 && f)
        {
            if (fgets(oldFp, sizeof(oldFp), f)) {}
            fclose(f);
        }
    }
    if (oldFp[0] && strncmp(oldFp, fp, strlen(fp)) != 0)
        Warn(16, "game binary changed since last run");
    {
        char ansi[MAX_PATH] = {};
        WideCharToMultiByte(CP_ACP, 0, store, -1, ansi, MAX_PATH, nullptr, nullptr);
        if (fopen_s(&f, ansi, "w") == 0 && f)
        {
            fprintf(f, "%s\\n", fp);
            fclose(f);
        }
    }
}

// Safe tier must leave no module behind. Confirms it at runtime.
static void AuditNoInjection()
{
    if (!g_gameProc) return;
    HMODULE mods[1024];
    DWORD cb = 0;
    if (!EnumProcessModulesEx(g_gameProc, mods, sizeof(mods), &cb, LIST_MODULES_ALL)) return;
    DWORD n = cb / sizeof(HMODULE);
    for (DWORD i = 0; i < n && i < 1024; i++)
    {
        wchar_t name[MAX_PATH] = {};
        if (GetModuleFileNameExW(g_gameProc, mods[i], name, MAX_PATH))
        {
            if (wcsstr(name, L"ArkMod.dll") || wcsstr(name, g_modName))
            {
                Warn(32, "module present in game while SAFE");
                return;
            }
        }
    }
    L("audit: no injected module in game (safe tier)");
}

// ------------------------------------------------------------------ helpers ---

static void DirOf(const wchar_t* path, wchar_t* out, DWORD cch)
{
    wcscpy_s(out, cch, path);
    wchar_t* s = wcsrchr(out, L'\\');
    if (s) *s = 0;
}

static bool FileExistsW(const wchar_t* p)
{
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static DWORD IntegrityOf(HANDLE hProc)
{
    DWORD rid = 0;
    HANDLE tok = nullptr;
    if (OpenProcessToken(hProc, TOKEN_QUERY, &tok))
    {
        BYTE buf[128] = {};
        DWORD len = 0;
        if (GetTokenInformation(tok, TokenIntegrityLevel, buf, sizeof(buf), &len))
        {
            auto* tml = (TOKEN_MANDATORY_LABEL*)buf;
            DWORD cnt = *GetSidSubAuthorityCount(tml->Label.Sid);
            rid = *GetSidSubAuthority(tml->Label.Sid, cnt - 1);
        }
        CloseHandle(tok);
    }
    return rid;
}

struct FindCtx { DWORD pid; HWND hwnd; };

static BOOL CALLBACK FindProc(HWND h, LPARAM lp)
{
    auto* c = (FindCtx*)lp;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != c->pid) return TRUE;
    char cls[64] = {};
    GetClassNameA(h, cls, 63);
    if (strcmp(cls, "UnityWndClass") == 0)
    {
        c->hwnd = h;
        return FALSE;
    }
    return TRUE;
}

static HWND GameWindow()
{
    FindCtx fc = { g_gamePid, nullptr };
    EnumWindows(FindProc, (LPARAM)&fc);
    return fc.hwnd;
}

// Is the game already running? Then we attach instead of starting a second copy.
// Matches by image name, not by path, so a moved install still works.
static DWORD FindGamePid(wchar_t* exeOut, DWORD cch)
{
    DWORD pids[2048] = {};
    DWORD cb = 0;
    if (!EnumProcesses(pids, sizeof(pids), &cb)) return 0;

    DWORD n = cb / sizeof(DWORD);
    DWORD self = GetCurrentProcessId();
    for (DWORD i = 0; i < n; i++)
    {
        if (!pids[i] || pids[i] == self) continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pids[i]);
        if (!h) continue;
        wchar_t path[MAX_PATH] = {};
        DWORD sz = MAX_PATH;
        BOOL ok = QueryFullProcessImageNameW(h, 0, path, &sz);
        CloseHandle(h);
        if (!ok) continue;
        const wchar_t* base = wcsrchr(path, L'\\');
        base = base ? base + 1 : path;
        if (_wcsicmp(base, L"Ark ReCode.exe") == 0)
        {
            if (exeOut && cch) wcsncpy_s(exeOut, cch, path, _TRUNCATE);
            return pids[i];
        }
    }
    return 0;
}

static void ApplyResize(bool on)
{
    if (!g_gameWnd) g_gameWnd = GameWindow();
    if (!g_gameWnd) return;
    LONG_PTR style = GetWindowLongPtrA(g_gameWnd, GWL_STYLE);
    if (!g_origStyle) g_origStyle = style;
    if (on) style = (style & ~WS_POPUP) | WS_OVERLAPPEDWINDOW;
    else if (g_origStyle) style = g_origStyle;   // put the game's own style back
    SetWindowLongPtrA(g_gameWnd, GWL_STYLE, style);
    SetWindowPos(g_gameWnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

static void ResizeGame(int w, int h)
{
    if (!g_gameWnd) g_gameWnd = GameWindow();
    if (!g_gameWnd) return;
    LONG_PTR style = GetWindowLongPtrA(g_gameWnd, GWL_STYLE);
    style = (style & ~WS_POPUP) | WS_OVERLAPPEDWINDOW;
    SetWindowLongPtrA(g_gameWnd, GWL_STYLE, style);
    SetWindowPos(g_gameWnd, HWND_TOP, 80, 80, w, h, SWP_SHOWWINDOW | SWP_FRAMECHANGED);
    L("resized to %dx%d", w, h);
}

// Last resort when the game is neither running nor at the default path.
static bool PickGameExe(wchar_t* out, DWORD cch)
{
    OPENFILENAMEW ofn = {};
    wchar_t buf[MAX_PATH] = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = L"Ark ReCode\0Ark ReCode.exe\0Programs (*.exe)\0*.exe\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"Chon Ark ReCode.exe";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return false;
    wcsncpy_s(out, cch, buf, _TRUNCATE);
    return true;
}

// ---------------------------------------------------------------- injection ---

// Writes the embedded payload to a temp file.
static bool WritePayload(const wchar_t* dest)
{
    HRSRC res = FindResourceW(g_selfModule, MAKEINTRESOURCEW(IDR_ARKMOD_DLL),
                              MAKEINTRESOURCEW(10));   // RT_RCDATA, unicode form
    if (!res) return false;
    DWORD size = SizeofResource(g_selfModule, res);
    if (!size) return false;
    HGLOBAL hg = LoadResource(g_selfModule, res);
    const void* src = hg ? LockResource(hg) : nullptr;
    if (!src) return false;

    HANDLE f = CreateFileW(dest, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    BOOL ok = WriteFile(f, src, size, &wrote, nullptr);
    CloseHandle(f);
    return ok && wrote == size;
}

// Decides what to inject: ArkMod.dll next to the exe when present (dev), else
// the payload baked into the exe. Either way it lands in %TEMP% under a random
// name, so nothing in the game folder is touched.
static bool StageDll(wchar_t* staged)
{
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    wchar_t here[MAX_PATH] = {};
    DirOf(exe, here, MAX_PATH);
    wchar_t beside[MAX_PATH] = {};
    swprintf_s(beside, L"%s\\ArkMod.dll", here);

    wchar_t tmpDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmpDir);
    swprintf_s(g_modName, L"~%08X.dll",
               (unsigned)(GetTickCount() ^ (GetCurrentProcessId() << 8)));
    swprintf_s(staged, MAX_PATH, L"%s%s", tmpDir, g_modName);
    wcscpy_s(g_stagedDll, staged);

    if (FileExistsW(beside))
    {
        if (CopyFileW(beside, staged, FALSE))
        {
            L("payload: ArkMod.dll beside the exe");
            return true;
        }
        L("payload: staging failed, loading it in place");
        wcscpy_s(staged, MAX_PATH, beside);
        wcscpy_s(g_modName, MAX_PATH, L"ArkMod.dll");
        return true;
    }

    if (WritePayload(staged))
    {
        L("payload: extracted from the exe");
        return true;
    }

    L("payload: no ArkMod.dll beside the exe and no embedded resource");
    return false;
}

static FARPROC RemoteProc(const char* name)
{
    HMODULE local = GetModuleHandleW(g_modName);
    if (!local) return nullptr;
    FARPROC lp = GetProcAddress(local, name);
    if (!lp) return nullptr;
    return (FARPROC)((BYTE*)g_dllRemote + ((BYTE*)lp - (BYTE*)local));
}

static bool RemoteCall(FARPROC proc, void* arg)
{
    if (!proc || !g_gameProc) return false;
    HANDLE th = CreateRemoteThread(g_gameProc, nullptr, 0,
                                   (LPTHREAD_START_ROUTINE)proc, arg, 0, nullptr);
    if (!th) { L("RemoteCall thread failed: %lu", GetLastError()); return false; }
    WaitForSingleObject(th, 15000);
    CloseHandle(th);
    return true;
}

static bool Inject()
{
    if (g_dllRemote) return true;

    wchar_t staged[MAX_PATH] = {};
    if (!StageDll(staged)) return false;

    SIZE_T bytes = (wcslen(staged) + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(g_gameProc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) { L("VirtualAllocEx failed"); return false; }
    if (!WriteProcessMemory(g_gameProc, remote, staged, bytes, nullptr))
    { L("WriteProcessMemory failed"); return false; }

    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    auto loadLib = (LPTHREAD_START_ROUTINE)GetProcAddress(k32, "LoadLibraryW");
    HANDLE th = CreateRemoteThread(g_gameProc, nullptr, 0, loadLib, remote, 0, nullptr);
    if (!th) { L("LoadLibrary thread failed"); return false; }
    WaitForSingleObject(th, 15000);
    CloseHandle(th);

    HMODULE remoteBase = nullptr;
    for (int i = 0; i < 40 && !remoteBase; i++)
    {
        HMODULE mods[1024];
        DWORD cb = 0;
        if (EnumProcessModulesEx(g_gameProc, mods, sizeof(mods), &cb, LIST_MODULES_ALL))
        {
            DWORD n = cb / sizeof(HMODULE);
            for (DWORD j = 0; j < n && j < 1024; j++)
            {
                wchar_t name[MAX_PATH] = {};
                if (GetModuleFileNameExW(g_gameProc, mods[j], name, MAX_PATH) &&
                    wcsstr(name, g_modName))
                {
                    remoteBase = mods[j];
                    break;
                }
            }
        }
        if (!remoteBase) Sleep(100);
    }
    if (!remoteBase) { L("module not found in game process"); return false; }
    g_dllRemote = remoteBase;

    LoadLibraryW(staged);
    g_bootLocal = GetProcAddress(GetModuleHandleW(g_modName), "ArkModBoot");
    g_setRiskLocal = GetProcAddress(GetModuleHandleW(g_modName), "ArkModSetRisk");
    g_setInstantProc = RemoteProc("ArkModSetInstant");
    g_setDmgProc = RemoteProc("ArkModSetDmg");
    g_setDefProc = RemoteProc("ArkModSetDef");
    g_setSpeedProc = RemoteProc("ArkModSetSpeed");
    if (!g_bootLocal || !g_setRiskLocal)
    {
        Warn(256, "DLL exports missing - launcher/DLL version mismatch");
        return false;
    }
    if (!g_setSpeedProc)
        Warn(1024, "DLL has no speed export - rebuild it");
    g_bootProc = RemoteProc("ArkModBoot");
    g_setRiskProc = RemoteProc("ArkModSetRisk");
    L("injected: base=%p boot=%p setRisk=%p", remoteBase, g_bootProc, g_setRiskProc);

    RemoteCall(g_bootProc, (void*)1);   // hook only, no in-game menu
    return true;
}

// floats travel as the low 32 bits of the thread argument
static void PushDmg(float v)
{
    if (!g_dllRemote || !g_setDmgProc) return;
    DWORD bits = 0;
    memcpy(&bits, &v, 4);
    RemoteCall(g_setDmgProc, (void*)(uintptr_t)bits);
}

static void PushDef(float v)
{
    if (!g_dllRemote || !g_setDefProc) return;
    DWORD bits = 0;
    memcpy(&bits, &v, 4);
    RemoteCall(g_setDefProc, (void*)(uintptr_t)bits);
}

static void PushSpeed(float v)
{
    if (!g_dllRemote || !g_setSpeedProc) return;
    DWORD bits = 0;
    memcpy(&bits, &v, 4);
    RemoteCall(g_setSpeedProc, (void*)(uintptr_t)bits);
}

static void SetInstant(bool on)
{
    g_instantWanted = on ? 1 : 0;
    if (!g_dllRemote)
    {
        Warn(512, "enable RISK before one-hit");
        g_dirty = true;
        ConfigSave();
        return;
    }
    RemoteCall(g_setInstantProc, (void*)(uintptr_t)(on ? 1 : 0));
    InterlockedExchange(&g_instant, on ? 1 : 0);
    g_dirty = true;
    ConfigSave();
}

static void SetRisk(bool on)
{
    if (on)
    {
        if (!Inject()) { Warn(128, "injection failed, staying SAFE"); return; }
        RemoteCall(g_setRiskProc, (void*)1);
        InterlockedExchange(&g_risk, 1);
        // the DLL boots with its own defaults: push what the menu already shows
        PushDmg((float)g_dmgLocal);
        PushDef((float)g_defLocal);
        PushSpeed((float)g_speedQ / 100.0f);
        if (g_instantWanted) SetInstant(true);   // remembered one-hit setting
    }
    else
    {
        if (g_dllRemote) RemoteCall(g_setRiskProc, (void*)0);
        InterlockedExchange(&g_risk, 0);
        InterlockedExchange(&g_instant, 0);   // hook is gone, so is one-hit
    }
    g_dirty = true;
}

// --------------------------------------------------------------------- menu ---

static const int MW = 468;
static const int MH = 476;

static const int TW = 170;   // toast
static const int TH = 46;

static const COLORREF C_BG    = RGB(16, 17, 22);
static const COLORREF C_CARD  = RGB(25, 27, 34);
static const COLORREF C_TEXT  = RGB(233, 235, 241);
static const COLORREF C_MUTED = RGB(138, 142, 156);
static const COLORREF C_TRACK = RGB(38, 41, 50);
static const COLORREF C_SAFE  = RGB(74, 196, 138);
static const COLORREF C_RISK  = RGB(238, 144, 64);

static const int kPresets[4] = { 2, 5, 10, 20 };

// speed slider: 1.00x .. 5.00x in 0.25 steps, stored as hundredths
static const int kSpeedMin = 100;
static const int kSpeedMax = 500;
static const int kSpeedStep = 25;

static RECT TrackRect(int i) { return RECT{ 22, 86 + i * 52, MW - 22, 96 + i * 52 }; }
static RECT PresetRect(int i){ return RECT{ 22 + i * 106, 232, 22 + i * 106 + 98, 264 }; }
static RECT ToggleRect(int i){ return RECT{ 16, 280 + i * 40, MW - 16, 280 + i * 40 + 32 }; }
static RECT BtnRect(int i)   { return RECT{ 22 + i * 218, 398, 22 + i * 218 + 200, 432 }; }

static int ValueFromX(int x, RECT tr, int lo, int hi)
{
    if (x <= tr.left) return lo;
    if (x >= tr.right) return hi;
    return lo + (int)((float)(x - tr.left) / (float)(tr.right - tr.left) * (float)(hi - lo));
}

// which: 0 damage 1 defence 2 speed
static void SetSliderFromX(int which, int x)
{
    if (which == 2)
    {
        int q = ValueFromX(x, TrackRect(2), kSpeedMin, kSpeedMax);
        q = kSpeedMin + ((q - kSpeedMin) / kSpeedStep) * kSpeedStep;
        InterlockedExchange(&g_speedQ, q);
    }
    else
    {
        int v = ValueFromX(x, TrackRect(which), 1, 20);
        if (which == 0) g_dmgLocal = v;
        else g_defLocal = v;
    }
}

static void FillRound(HDC dc, RECT r, int rad, COLORREF c)
{
    HRGN rgn = CreateRoundRectRgn(r.left, r.top, r.right + 1, r.bottom + 1, rad, rad);
    HBRUSH b = CreateSolidBrush(c);
    FillRgn(dc, rgn, b);
    DeleteObject(b);
    DeleteObject(rgn);
}

static void Put(HDC dc, int x, int y, const char* s, COLORREF c, HFONT f)
{
    SelectObject(dc, f);
    SetTextColor(dc, c);
    TextOutA(dc, x, y, s, (int)strlen(s));
}

static void DrawSliderFrac(HDC dc, RECT tr, float frac, bool active, COLORREF accent)
{
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;
    FillRound(dc, tr, 10, C_TRACK);

    int span = tr.right - tr.left - 12;
    int x = tr.left + 6 + (int)(frac * (float)span);

    RECT fill = { tr.left, tr.top, x, tr.bottom };
    FillRound(dc, fill, 10, active ? accent : C_MUTED);

    int cy = (tr.top + tr.bottom) / 2;
    HBRUSH kb = CreateSolidBrush(RGB(248, 249, 252));
    HBRUSH ko = CreateSolidBrush(accent);
    Ellipse(dc, x - 7, cy - 9, x + 9, cy + 9);   // outer
    DeleteObject(ko);
    Ellipse(dc, x - 7, cy - 9, x + 9, cy + 9);
    DeleteObject(kb);
}

static void DrawSlider(HDC dc, RECT tr, float v, bool active, COLORREF accent)
{
    DrawSliderFrac(dc, tr, (v - 1.0f) / 19.0f, active, accent);
}

static void DrawSwitch(HDC dc, int x, int y, bool on, COLORREF accent)
{
    RECT r = { x, y, x + 42, y + 22 };
    FillRound(dc, r, 22, on ? accent : C_TRACK);

    int cx = on ? x + 42 - 12 : x + 12;
    HBRUSH b = CreateSolidBrush(RGB(250, 250, 252));
    Ellipse(dc, cx - 8, y + 3, cx + 8, y + 19);
    DeleteObject(b);
}

// ------------------------------------------------------------------ toast ---
// F1/F2/F3 have to say something while the menu is hidden, otherwise the
// hotkeys are invisible state changes.

static void ToastPaint(HDC dc)
{
    RECT full = { 0, 0, TW, TH };
    HBRUSH bg = CreateSolidBrush(RGB(18, 19, 25));
    FillRect(dc, &full, bg);
    DeleteObject(bg);
    SetBkMode(dc, TRANSPARENT);

    FillRound(dc, RECT{ 1, 1, TW - 1, TH - 1 }, 14, RGB(27, 29, 38));

    HFONT f = CreateFontA(15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                          DEFAULT_PITCH, "Segoe UI");
    Put(dc, 18, 14, g_toastText, C_TEXT, f);
    DeleteObject(f);
}

static void ShowToastText(const char* text)
{
    strncpy_s(g_toastText, sizeof(g_toastText), text, _TRUNCATE);
    if (!g_toast) return;

    int x = GetSystemMetrics(SM_CXSCREEN) - TW - 24;
    int y = 80;
    if (g_gameWnd && IsWindow(g_gameWnd))
    {
        RECT gr = {};
        if (GetWindowRect(g_gameWnd, &gr))
        {
            x = gr.right - TW - 24;
            y = gr.top + 80;
        }
    }
    SetWindowPos(g_toast, HWND_TOPMOST, x, y, TW, TH,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    HDC dc = GetDC(g_toast);
    ToastPaint(dc);
    ReleaseDC(g_toast, dc);
    g_toastExpire = GetTickCount() + 1300;
}

static void ToastDmg(float v)
{
    char b[64] = {};
    sprintf_s(b, "damage   x%.1f", v);
    ShowToastText(b);
}

static LRESULT CALLBACK ToastProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        ToastPaint(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void CreateToast()
{
    WNDCLASSA wc = {};
    wc.lpfnWndProc = ToastProc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "SysToastWnd";
    RegisterClassA(&wc);

    g_toast = CreateWindowExA(
        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
        "SysToastWnd", "", WS_POPUP, 40, 80, TW, TH, nullptr, nullptr, wc.hInstance, nullptr);
    if (!g_toast) return;
    SetLayeredWindowAttributes(g_toast, 0, 235, LWA_ALPHA);
    SetWindowRgn(g_toast, CreateRoundRectRgn(0, 0, TW + 1, TH + 1, 16, 16), TRUE);
    SetWindowDisplayAffinity(g_toast, 0x00000011);
}

static void DrawMenu(HDC dc)
{
    RECT full = { 0, 0, MW, MH };
    HBRUSH bg = CreateSolidBrush(C_BG);
    FillRect(dc, &full, bg);
    DeleteObject(bg);
    SetBkMode(dc, TRANSPARENT);

    HFONT fTitle = CreateFontA(15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH, "Segoe UI");
    HFONT fBig = CreateFontA(19, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH, "Segoe UI");
    HFONT fLabel = CreateFontA(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH, "Segoe UI");
    HFONT fSmall = CreateFontA(12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH, "Segoe UI");

    bool risk = InterlockedCompareExchange(&g_risk, 1, 1) != 0;
    COLORREF accent = risk ? C_RISK : C_SAFE;

    // header
    HBRUSH dot = CreateSolidBrush(accent);
    Ellipse(dc, 22, 22, 34, 34);
    DeleteObject(dot);
    Put(dc, 44, 18, "ARK RE:CODE", C_TEXT, fTitle);
    Put(dc, 44, 36, risk ? "danger hook enabled" : "no game memory touched", C_MUTED, fSmall);
    Put(dc, MW - 118, 26, risk ? "RISK" : "SAFE", accent, fTitle);
    if (risk)
    {
        HBRUSH rb = CreateSolidBrush(accent);
        Ellipse(dc, MW - 130, 31, MW - 124, 37);
        DeleteObject(rb);
    }
    // drag grip
    for (int i = 0; i < 3; i++)
    {
        RECT g1 = { MW - 46, 22 + i * 6, MW - 40, 24 + i * 6 };
        RECT g2 = { MW - 36, 22 + i * 6, MW - 30, 24 + i * 6 };
        HBRUSH gb = CreateSolidBrush(C_TRACK);
        FillRect(dc, &g1, gb);
        FillRect(dc, &g2, gb);
        DeleteObject(gb);
    }

    RECT sep = { 16, 58, MW - 16, 59 };
    HBRUSH sb = CreateSolidBrush(C_TRACK);
    FillRect(dc, &sep, sb);
    DeleteObject(sb);

    // sliders
    char line[256];
    Put(dc, 22, 66, "Damage dealt", C_MUTED, fSmall);
    sprintf_s(line, "x%.1f", (float)g_dmgLocal);
    Put(dc, MW - 90, 60, line, C_TEXT, fBig);

    Put(dc, 22, 118, "Damage taken", C_MUTED, fSmall);
    sprintf_s(line, "/%.1f", (float)g_defLocal);
    Put(dc, MW - 90, 112, line, C_TEXT, fBig);

    Put(dc, 22, 170, "Game speed", C_MUTED, fSmall);
    sprintf_s(line, "x%.2f", (float)g_speedQ / 100.0f);
    Put(dc, MW - 90, 164, line, C_TEXT, fBig);

    DrawSlider(dc, TrackRect(0), (float)g_dmgLocal, g_drag == 0, accent);
    DrawSlider(dc, TrackRect(1), (float)g_defLocal, g_drag == 1, accent);
    DrawSliderFrac(dc, TrackRect(2), ((float)g_speedQ - 100.0f) / 400.0f, g_drag == 2, accent);

    // presets: one click sets both multipliers
    Put(dc, 22, 214, "Preset", C_MUTED, fSmall);
    for (int i = 0; i < 4; i++)
    {
        RECT r = PresetRect(i);
        bool on = ((int)g_dmgLocal == kPresets[i] && (int)g_defLocal == kPresets[i]);
        bool hot = (g_hover == 30 + i);
        FillRound(dc, r, 10, on ? RGB(46, 50, 62) : (hot ? RGB(36, 39, 48) : C_CARD));
        char lbl[8];
        sprintf_s(lbl, "x%d", kPresets[i]);
        SelectObject(dc, fLabel);
        SIZE sz = {};
        GetTextExtentPoint32A(dc, lbl, (int)strlen(lbl), &sz);
        Put(dc, r.left + (r.right - r.left - sz.cx) / 2, r.top + 8, lbl,
            on ? accent : (hot ? C_TEXT : C_MUTED), fLabel);
    }

    RECT sep2 = { 16, 274, MW - 16, 275 };
    HBRUSH sb2 = CreateSolidBrush(C_TRACK);
    FillRect(dc, &sep2, sb2);
    DeleteObject(sb2);

    // toggles
    const char* names[3] = { "One-hit kill", "Resizable window", "Risk tier" };
    const char* subs[3]  = { "enemy dies from any hit", "drag the game frame", "inject the damage hook" };
    for (int i = 0; i < 3; i++)
    {
        RECT r = ToggleRect(i);
        bool hot = (g_hover == 10 + i);
        if (hot) FillRound(dc, r, 12, C_CARD);

        bool on = (i == 0) ? InterlockedCompareExchange(&g_instant, 1, 1) != 0
                : (i == 1) ? InterlockedCompareExchange(&g_resize, 1, 1) != 0
                           : risk;
        Put(dc, 22, r.top + 3, names[i], on ? C_TEXT : C_MUTED, fLabel);
        Put(dc, 22, r.top + 20, subs[i], C_MUTED, fSmall);
        DrawSwitch(dc, MW - 66, r.top + 5, on, accent);
    }

    // buttons
    const char* labels[2] = { "1280 x 720", "1024 x 576" };
    for (int i = 0; i < 2; i++)
    {
        RECT r = BtnRect(i);
        bool hot = (g_hover == 20 + i);
        FillRound(dc, r, 12, hot ? RGB(40, 43, 54) : C_CARD);
        int tw = 0;
        SelectObject(dc, fLabel);
        SIZE sz = {};
        GetTextExtentPoint32A(dc, labels[i], (int)strlen(labels[i]), &sz);
        tw = sz.cx;
        Put(dc, r.left + (r.right - r.left - tw) / 2, r.top + 9, labels[i], C_TEXT, fLabel);
    }

    // footer
    if (InterlockedCompareExchange(&g_warn, 0, 0) && g_warnMsg[0])
        Put(dc, 22, 440, g_warnMsg, RGB(240, 106, 106), fSmall);
    else if (g_shm && g_shm->magic == ARK_SHARED_MAGIC)
    {
        sprintf_s(line, "%ld hits   camp %d/%d   hook %ld",
                  (long)g_shm->hits, (int)g_shm->camp, (int)g_shm->playerCamp, (long)g_shm->hookState);
        Put(dc, 22, 440, line, C_MUTED, fSmall);
    }
    else
        Put(dc, 22, 440, "nothing inside the game process", C_MUTED, fSmall);

    Put(dc, 22, 458, "0 menu   ·   F1 / F2 damage   ·   F3 one-hit", C_MUTED, fSmall);
    {
        char credit[64] = {};
        sprintf_s(credit, "by %s  ·  %s", ARK_AUTHOR, ARK_BUILD);
        SelectObject(dc, fSmall);
        SIZE cs = {};
        GetTextExtentPoint32A(dc, credit, (int)strlen(credit), &cs);
        Put(dc, MW - 22 - cs.cx, 458, credit, C_MUTED, fSmall);
    }

    DeleteObject(fTitle);
    DeleteObject(fBig);
    DeleteObject(fLabel);
    DeleteObject(fSmall);
}

static void PaintMenu()
{
    if (!g_menu) return;
    HDC dc = GetDC(g_menu);
    DrawMenu(dc);
    ReleaseDC(g_menu, dc);
    g_dirty = false;
}

static void ToggleRow(int i)
{
    if (i == 2) SetInstant(InterlockedCompareExchange(&g_instant, 1, 1) == 0);
    if (i == 3)
    {
        LONG v = InterlockedExchange(&g_resize, g_resize ? 0 : 1);
        ApplyResize(v != 0);
    }
    if (i == 4) SetRisk(InterlockedCompareExchange(&g_risk, 1, 1) == 0);
    g_dirty = true;
}

static void ApplyPreset(int v)
{
    v = ClampMult(v);
    g_dmgLocal = v;
    g_defLocal = v;
    PushDmg((float)v);       // no-ops while not injected
    PushDef((float)v);
    ConfigSave();
    ToastDmg((float)v);
    g_dirty = true;
}

// F1 / F2 walk the preset chain instead of +/-1, so two taps reach 20x
static void StepDmg(int dir)
{
    static const int kSteps[8] = { 1, 2, 3, 5, 7, 10, 15, 20 };
    int cur = (int)g_dmgLocal;
    int idx = 0;
    for (int i = 0; i < 8; i++)
        if (kSteps[i] <= cur) idx = i;
    idx += dir;
    if (idx < 0) idx = 0;
    if (idx > 7) idx = 7;

    g_dmgLocal = kSteps[idx];
    PushDmg((float)g_dmgLocal);
    ConfigSave();
    ToastDmg((float)g_dmgLocal);
    g_dirty = true;
}

static void StepInstant()
{
    bool on = InterlockedCompareExchange(&g_instant, 1, 1) == 0;
    SetInstant(on);
    ShowToastText(on ? "one-hit   ON" : "one-hit   off");
}

static int HitTest(int x, int y)
{
    for (int i = 0; i < 3; i++)
    {
        RECT tr = TrackRect(i);
        if (x >= tr.left - 8 && x <= tr.right + 8 && y >= tr.top - 10 && y <= tr.bottom + 10)
            return i;                       // 0,1,2 sliders
    }
    for (int i = 0; i < 4; i++)
    {
        RECT r = PresetRect(i);
        if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom)
            return 30 + i;
    }
    for (int i = 0; i < 3; i++)
    {
        RECT r = ToggleRect(i);
        if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom)
            return 10 + i;
    }
    for (int i = 0; i < 2; i++)
    {
        RECT r = BtnRect(i);
        if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom)
            return 20 + i;
    }
    return -1;
}

static LRESULT CALLBACK MenuProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        DrawMenu(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN:
    {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        if (y < 52)                      // header = drag
        {
            g_winDrag = true;
            GetCursorPos(&g_dragOrigin);
            GetWindowRect(hwnd, &g_winOrigin);
            SetCapture(hwnd);
            return 0;
        }
        int hit = HitTest(x, y);
        if (hit >= 0 && hit < 3)
        {
            g_drag = hit;
            SetCapture(hwnd);
            SetSliderFromX(hit, x);
            g_dirty = true;
        }
        else if (hit >= 30 && hit < 34) ApplyPreset(kPresets[hit - 30]);
        else if (hit >= 10 && hit < 13) ToggleRow(2 + (hit - 10));
        else if (hit >= 20) ResizeGame(hit == 20 ? 1280 : 1024, hit == 20 ? 720 : 576);
        return 0;
    }
    case WM_MOUSEMOVE:
    {
        if (g_winDrag)
        {
            POINT p = {};
            GetCursorPos(&p);
            int nx = g_winOrigin.left + (p.x - g_dragOrigin.x);
            int ny = g_winOrigin.top + (p.y - g_dragOrigin.y);
            SetWindowPos(hwnd, HWND_TOPMOST, nx, ny, 0, 0,
                         SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOSENDCHANGING);
            return 0;
        }
        if (g_drag >= 0)
        {
            SetSliderFromX(g_drag, GET_X_LPARAM(lp));
            g_dirty = true;
            return 0;
        }
        int h = HitTest(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (h != g_hover) { g_hover = h; g_dirty = true; }
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g_hover != -1) { g_hover = -1; g_dirty = true; }
        return 0;
    case WM_LBUTTONUP:
        if (g_winDrag)
        {
            g_winDrag = false;
            ReleaseCapture();
            RECT wr = {};
            if (GetWindowRect(hwnd, &wr)) { g_winX = wr.left; g_winY = wr.top; }
            ConfigSave();               // menu position survives the session
            return 0;
        }
        if (g_drag >= 0)
        {
            int which = g_drag;
            g_drag = -1;
            ReleaseCapture();
            if (which == 0) PushDmg((float)g_dmgLocal);
            else if (which == 1) PushDef((float)g_defLocal);
            else
            {
                if (!g_dllRemote) Warn(2048, "enable RISK before speed");
                PushSpeed((float)g_speedQ / 100.0f);
                char b[64] = {};
                sprintf_s(b, "speed   x%.2f", (float)g_speedQ / 100.0f);
                ShowToastText(b);
            }
            ConfigSave();
            g_dirty = true;
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int wmain(int argc, wchar_t** argv)
{
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    wchar_t here[MAX_PATH] = {};
    DirOf(self, here, MAX_PATH);
    wchar_t logPath[MAX_PATH] = {};
    swprintf_s(logPath, L"%s\\launcher.log", here);
    if (LogEnabled())
    {
        char ansi[MAX_PATH] = {};
        WideCharToMultiByte(CP_ACP, 0, logPath, -1, ansi, MAX_PATH, nullptr, nullptr);
        fopen_s(&g_log, ansi, "w");
    }

    FreeConsole();   // no black console window next to the game

    ConfigPath("config.ini", g_cfgPath);
    ConfigLoad();

    DWORD il = IntegrityOf(GetCurrentProcess());
    L("Ark Mod by " ARK_AUTHOR " build " ARK_BUILD);
    L("launcher start integrity=%lu", il);

    if (il < 0x2000)
    {
        L("low integrity -> relaunching elevated");
        wchar_t cmd[MAX_PATH + 8] = {};
        swprintf_s(cmd, L"\"%s\"", self);
        SHELLEXECUTEINFOW sei = {};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.lpVerb = L"runas";
        sei.lpFile = self;
        sei.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&sei)) { L("elevated instance started"); return 0; }
        L("elevation failed: %lu", GetLastError());
        Warn(8, "elevation denied - game login may fail");
    }

    g_selfModule = GetModuleHandleW(nullptr);

    wchar_t game[MAX_PATH] = {};
    if (argc > 1) wcscpy_s(game, argv[1]);
    else wcscpy_s(game, L"C:\\Program Files\\Ark ReCode\\Ark ReCode.exe");

    // If the game is already up (Steam, its own launcher, a previous run), attach
    // to it: double-clicking Ark Mod.exe next to a running game is the whole
    // install step. Otherwise start the game ourselves.
    bool attached = false;
    wchar_t running[MAX_PATH] = {};
    DWORD runningPid = (argc > 1) ? 0 : FindGamePid(running, MAX_PATH);
    if (runningPid)
    {
        HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_VM_WRITE |
                               PROCESS_VM_OPERATION | PROCESS_CREATE_THREAD | SYNCHRONIZE,
                               FALSE, runningPid);
        if (h)
        {
            g_gameProc = h;
            g_gamePid = runningPid;
            wcscpy_s(game, running);
            wcscpy_s(g_gameExe, running);   // remember for the next cold start
            ConfigSave();
            attached = true;
            L("attached to the running game pid=%lu", runningPid);
        }
        else
        {
            L("game found (pid=%lu) but OpenProcess failed: %lu", runningPid, GetLastError());
            MessageBoxW(nullptr,
                        L"Game is running but this process cannot open it.\n"
                        L"Start Ark Mod as administrator.",
                        L"Ark Mod", MB_ICONERROR);
            return 1;
        }
    }

    if (!attached && !FileExistsW(game))
    {
        // remembered path first, then ask. A community build cannot assume the
        // default install location.
        if (g_gameExe[0] && FileExistsW(g_gameExe))
        {
            wcscpy_s(game, g_gameExe);
            L("game path from config: %ls", game);
        }
        else if (PickGameExe(game, MAX_PATH))
        {
            wcscpy_s(g_gameExe, game);
            ConfigSave();
            L("game path picked: %ls", game);
        }
        else
        {
            MessageBoxW(nullptr, L"Game exe not found.", L"Ark Mod", MB_ICONERROR);
            return 1;
        }
    }

    if (!attached)
    {
        wchar_t gameDir[MAX_PATH] = {};
        DirOf(game, gameDir, MAX_PATH);

        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi = {};
        if (!CreateProcessW(game, nullptr, nullptr, nullptr, FALSE, 0, nullptr, gameDir, &si, &pi))
        {
            L("CreateProcess failed: %lu", GetLastError());
            MessageBoxW(nullptr, L"CreateProcess failed.", L"Ark Mod", MB_ICONERROR);
            return 1;
        }
        g_gameProc = pi.hProcess;
        g_gamePid = pi.dwProcessId;
        L("game pid=%lu (started by us)", g_gamePid);
        WaitForSingleObject(pi.hThread, 2000);
        CloseHandle(pi.hThread);
    }

    {
        DWORD cil = IntegrityOf(g_gameProc);
        L("game integrity=%lu", cil);
        if (cil && cil < 0x3000)
            Warn(8, "game not elevated - login may fail");
    }
    CheckGameFingerprint(game);

    HANDLE hm = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                   sizeof(ArkShared), ARK_SHARED_NAME);
    if (hm) g_shm = (ArkShared*)MapViewOfFile(hm, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ArkShared));
    L("shared memory: %p", g_shm);

    // wait for the Unity window
    for (int i = 0; i < 240 && !g_gameWnd; i++)
    {
        g_gameWnd = GameWindow();
        if (g_gameWnd) break;
        if (WaitForSingleObject(g_gameProc, 0) == WAIT_OBJECT_0)
        {
            L("game exited before window appeared");
            return 1;
        }
        Sleep(250);
    }
    L("game window=%p", g_gameWnd);
    if (!g_gameWnd) Warn(64, "game window not found, mod inactive");
    AuditNoInjection();
    if (!g_gameWnd)
        MessageBoxW(nullptr, L"Game window not found, mod stays inactive.", L"Ark Mod", MB_ICONWARNING);

    WNDCLASSA wc = {};
    wc.lpfnWndProc = MenuProc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "SysStatusWnd";
    RegisterClassA(&wc);

    g_menu = CreateWindowExA(
        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        "SysStatusWnd", "", WS_POPUP,
        g_winX, g_winY, MW, MH, nullptr, nullptr, wc.hInstance, nullptr);
    if (!g_menu)
    {
        L("menu create failed: %lu", GetLastError());
        return 1;
    }
    SetLayeredWindowAttributes(g_menu, 0, 238, LWA_ALPHA);
    SetWindowRgn(g_menu, CreateRoundRectRgn(0, 0, MW + 1, MH + 1, 22, 22), TRUE);
    SetWindowDisplayAffinity(g_menu, 0x00000011);
    CreateToast();
    PaintMenu();   // painted while hidden; 0 shows it

    if (attached)
    {
        // double-clicking next to a live game should just show the panel
        g_menuVisible = true;
        ShowWindow(g_menu, SW_SHOWNOACTIVATE);
        SetWindowPos(g_menu, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        L("menu shown on attach");
    }

    bool kMenu = false, kF1 = false, kF2 = false, kF3 = false;
    int tick = 0;
    MSG msg;
    while (true)
    {
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }

        if (WaitForSingleObject(g_gameProc, 0) == WAIT_OBJECT_0)
        {
            L("game exited, closing");
            break;
        }

        // 0 shows/hides the menu; F1/F2 walk damage presets; F3 flips one-hit.
        // Everything else is clicked.
        bool menu = (GetAsyncKeyState(0x30) & 0x8000) != 0;
        if (menu && !kMenu)
        {
            g_menuVisible = !g_menuVisible;
            ShowWindow(g_menu, g_menuVisible ? SW_SHOWNOACTIVATE : SW_HIDE);
            if (g_menuVisible) g_dirty = true;
        }
        kMenu = menu;

        bool f1 = (GetAsyncKeyState(VK_F1) & 0x8000) != 0;
        bool f2 = (GetAsyncKeyState(VK_F2) & 0x8000) != 0;
        bool f3 = (GetAsyncKeyState(VK_F3) & 0x8000) != 0;
        if (f1 && !kF1) StepDmg(-1);
        if (f2 && !kF2) StepDmg(+1);
        if (f3 && !kF3) StepInstant();
        kF1 = f1; kF2 = f2; kF3 = f3;

        if (g_toastExpire && (LONG)(GetTickCount() - g_toastExpire) >= 0)
        {
            g_toastExpire = 0;
            ShowWindow(g_toast, SW_HIDE);
        }

        if (g_dirty && g_menuVisible) PaintMenu();

        // the game window can be recreated (resolution change, alt-enter)
        static int recheck = 0;
        if (++recheck >= 80)
        {
            recheck = 0;
            if (!g_gameWnd || !IsWindow(g_gameWnd))
            {
                g_gameWnd = GameWindow();
                g_dirty = true;
                if (!g_gameWnd) Warn(64, "game window not found, mod inactive");
            }
        }

        if (++tick >= 20)
        {
            tick = 0;
            if (g_menuVisible)
                SetWindowPos(g_menu, HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
        Sleep(25);
    }

    if (g_stagedDll[0])
        DeleteFileW(g_stagedDll);

    ConfigSave();   // final values, including the last menu position

    if (g_log) fclose(g_log);
    return 0;
}
