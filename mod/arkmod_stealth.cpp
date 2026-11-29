// Ark ReCode — damage / defence mod with stealth layer
// Injected by "Ark Mod.exe" (no file in the game folder is touched).
//
// Hook: GameAssembly.dll!BattleRoleData::AddHP — RVA 0x7391C0
//   48 83 EC 28 44 8B 41 30 48 8B 41 28 44 03 C2   (15 bytes)
// Hook: GameAssembly.dll!GetSkillAttRate — RVA 0x718E70
//   26 bytes; the damage path that actually fires.
// Hook: GameAssembly.dll!UnityEngine.Time::set_timeScale — RVA 0x2B2E690
//   16 bytes; the 2x speed button. Relocated with a RIP fixup.
//
// Stealth measures:
//   * neutral window class / title, WS_EX_TOOLWINDOW (no Alt-Tab entry)
//   * window excluded from screen capture (SetWindowDisplayAffinity)
//   * damage clamped to the target's remaining HP: no overkill anomalies
//   * +/-2% noise so the multiplier never looks like an exact constant
//   * safe cap (10x) while stealth is on
//   * player camp cached, no managed call on every hit
//   * module loaded from a temp-named file, not "ArkMod.dll"

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <windowsx.h>
#include "scan.h"
#include "shared.h"
#include "build_tag.h"
#include "tramp.h"

#define ADDHP_RVA        0x7391C0u
#define GETINSTANCE_RVA  0x55D770u
#define CAMP_OFF         0x40
#define NOWHP_OFF        0x30
#define PLAYERCAMP_OFF   0xB0
#define PROLOGUE_LEN     15
#define ATTRATE_RVA      0x718E70u
#define ATTRATE_LEN      26
#define GETDEF_RVA       0x718480u

// UnityEngine.Time::set_timeScale — the only thing BattleSpeedUIControl calls,
// so this is the whole 2x-speed button in one function.
//   48 83 EC 38                  sub  rsp,38
//   48 8B 05 B5 FB 0F 01         mov  rax,[rip+0x010FFBB5]   <- RIP-relative
//   0F 29 74 24 20               movaps [rsp+20],xmm6        (16 bytes total)
// The RIP-relative load means the trampoline cannot be a raw byte copy: it has
// to live within +/-2GB and the displacement gets rewritten. See AllocNear().
#define TIMESCALE_RVA    0x2B2E690u
#define TIMESCALE_LEN    16
#define TIMESCALE_DISP   7       // offset of the disp32 inside the copied bytes
#define TIMESCALE_NEXT   11      // end of that instruction, relative to the entry

// One-hit kill rides the same hook as the damage multiplier, but it has to be
// independent: no stealth cap, no +/-2% noise, and it must work even when the
// damage slider is switched off. 1000x on the attack rate kills anything the
// normal 20x cap cannot.
#define INSTANT_MULT     1000.0f

static HMODULE g_self = nullptr;
static HMODULE g_gameAsm = nullptr;
static BYTE*   g_trampoline = nullptr;
static BYTE*   g_target = nullptr;

static volatile float g_dmg = 5.0f;
static volatile float g_def = 5.0f;
static volatile LONG  g_dmgOn = 1;
static volatile LONG  g_defOn = 1;
static volatile LONG  g_resizeOn = 0;
static volatile LONG  g_stealth = 1;
static volatile LONG  g_instant = 0;   // one-hit kill
static BYTE*   g_rateTramp = nullptr;
static BYTE*   g_rateTarget = nullptr;
static volatile LONG g_rateHits = 0;
static BYTE*   g_tsTarget = nullptr;      // Time.set_timeScale entry
static BYTE*   g_tsTramp = nullptr;       // relocated prologue + jump back
static volatile float g_speed = 1.0f;     // 1.0 .. 5.0, absolute above 1.0
static volatile float g_lastRequested = 1.0f;  // what the game itself asked for
static volatile LONG g_speedHits = 0;
static DWORD g_addhpRva = 0;
static volatile LONG  g_risk = 0;      // 0 = safe tier, 1 = risk tier (hook active)

#define WARN_RVA_FALLBACK   1
#define WARN_PROLOGUE       2
#define WARN_CODE_MODIFIED  4
#define WARN_INTEGRITY      8
#define WARN_UPDATED       16
static volatile LONG  g_warn = 0;
static ArkShared*     g_shm = nullptr;
static char           g_warnMsg[192] = {0};
static void Warn(int bit, const char* msg);
static volatile LONG  g_hookHits = 0;
static volatile LONG  g_hookState = 0;
static volatile int   g_lastCamp = -99;
static volatile int   g_lastPlayerCamp = -99;
static volatile LONG  g_skipped = 0;

static HWND   g_menu = nullptr;
static int    g_menuVisible = 1;
static int    g_selected = 0;
static bool   g_dirty = true;

static void ApplyRisk(bool on);   // forward
static void MakeResizable(bool on); // forward

// ---------------------------------------------------------------- logging ---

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

static void Log(const char* fmt, ...)
{
    if (!LogEnabled()) return;
    char path[MAX_PATH] = {};
    char base[MAX_PATH] = {};
    if (GetEnvironmentVariableA("LOCALAPPDATA", base, MAX_PATH))
    {
        sprintf_s(path, sizeof(path), "%s\\ArkMod", base);
        CreateDirectoryA(path, nullptr);
        strcat_s(path, MAX_PATH, "\\arkmod.log");
    }
    else
    {
        GetModuleFileNameA(g_self, path, MAX_PATH);
        char* slash = strrchr(path, '\\');
        if (slash) *(slash + 1) = 0;
        strcat_s(path, MAX_PATH, "arkmod.log");
    }

    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);

    SYSTEMTIME st;
    GetLocalTime(&st);
    char line[1200];
    sprintf_s(line, sizeof(line), "[%02d:%02d:%02d] %s\r\n", st.wHour, st.wMinute, st.wSecond, buf);

    HANDLE h = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE)
    {
        DWORD written = 0;
        WriteFile(h, line, (DWORD)strlen(line), &written, nullptr);
        CloseHandle(h);
    }
}

// ------------------------------------------------------------------- hook ---

static int RawPlayerCamp()
{
    if (!g_gameAsm) return -1;
    int result = -1;
    __try
    {
        typedef void* (__fastcall * GetInstanceFn)();
        auto fn = (GetInstanceFn)((BYTE*)g_gameAsm + GETINSTANCE_RVA);
        void* inst = fn();
        if (inst)
            result = *(int*)((BYTE*)inst + PLAYERCAMP_OFF);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        result = -1;
    }
    return result;
}

static int CachedPlayerCamp()
{
    static int cached = -1;
    static DWORD stamp = 0;
    DWORD now = GetTickCount();
    if (cached < 0 || (now - stamp) > 8000)
    {
        cached = RawPlayerCamp();
        stamp = now;
    }
    return cached;
}

static unsigned NoiseSeed = 0x9E3779B9u;

static float Noise()
{
    NoiseSeed = NoiseSeed * 1664525u + 1013904223u;
    int r = (int)((NoiseSeed >> 16) % 5) - 2;      // -2..+2 percent
    return 1.0f + (float)r * 0.01f;
}

static void __fastcall AddHP_Hook(void* self, int delta)
{
    if (delta < 0)
    {
        int rawDelta = delta;
        __try
        {
            int camp = *(int*)((BYTE*)self + CAMP_OFF);
            int playerCamp = CachedPlayerCamp();
            LONG n = InterlockedIncrement(&g_hookHits);
            g_lastCamp = camp;
            g_lastPlayerCamp = playerCamp;
            if (g_shm)
            {
                g_shm->hits = n;
                g_shm->camp = camp;
                g_shm->playerCamp = playerCamp;
            }

            if (n <= 15 || (n % 250) == 0)
                Log("AddHP #%ld delta=%d camp=%d player=%d", (long)n, rawDelta, camp, playerCamp);

            if (playerCamp >= 0)
            {
                if (camp != playerCamp)
                {
                    if (InterlockedCompareExchange(&g_dmgOn, 1, 1))
                    {
                        bool stealth = InterlockedCompareExchange(&g_stealth, 1, 1) != 0;
                        float mult = g_dmg;
                        if (stealth && mult > 10.0f) mult = 10.0f;
                        float scaled = (float)delta * mult;
                        if (stealth) scaled *= Noise();

                        // never deal more than the target has left
                        int hp = *(int*)((BYTE*)self + NOWHP_OFF);
                        if (stealth && hp > 0 && -scaled > (float)hp)
                            scaled = -(float)hp;

                        if (scaled < -2000000000.0f) scaled = -2000000000.0f;
                        if (scaled > -1.0f) scaled = -1.0f;
                        delta = (int)scaled;
                    }
                    else InterlockedIncrement(&g_skipped);

                    if (InterlockedCompareExchange(&g_instant, 1, 1))
                    {
                        int hp = *(int*)((BYTE*)self + NOWHP_OFF);
                        if (hp > 0) delta = -hp;
                        if (g_shm) g_shm->instant = 1;
                    }
                }
                else
                {
                    if (InterlockedCompareExchange(&g_defOn, 1, 1))
                    {
                        float div = g_def;
                        if (InterlockedCompareExchange(&g_stealth, 1, 1) && div > 10.0f) div = 10.0f;
                        int reduced = (int)((float)(-delta) / div);
                        if (reduced < 1) reduced = 1;
                        delta = -reduced;
                    }
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    typedef void (__fastcall * AddHPFn)(void*, int);
    ((AddHPFn)g_trampoline)(self, delta);
}

// ----------------------------------------------------------------- window ---

static BOOL CALLBACK EnumProc(HWND hwnd, LPARAM lp)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId())
        return TRUE;
    char cls[64] = {};
    GetClassNameA(hwnd, cls, 63);
    if (strcmp(cls, "UnityWndClass") == 0)
    {
        *(HWND*)lp = hwnd;
        return FALSE;
    }
    return TRUE;
}

static HWND FindUnityWindow()
{
    HWND found = nullptr;
    EnumWindows(EnumProc, (LPARAM)&found);
    return found;
}

static void MakeResizable(bool on)
{
    HWND h = FindUnityWindow();
    if (!h) return;
    LONG_PTR style = GetWindowLongPtrA(h, GWL_STYLE);
    if (on) style = (style & ~WS_POPUP) | WS_OVERLAPPEDWINDOW;
    SetWindowLongPtrA(h, GWL_STYLE, style);
    SetWindowPos(h, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

static void ResizeGame(int w, int h)
{
    HWND wnd = FindUnityWindow();
    if (!wnd) { Log("Unity window not found"); return; }
    LONG_PTR style = GetWindowLongPtrA(wnd, GWL_STYLE);
    style = (style & ~WS_POPUP) | WS_OVERLAPPEDWINDOW;
    SetWindowLongPtrA(wnd, GWL_STYLE, style);
    SetWindowPos(wnd, HWND_TOP, 80, 80, w, h, SWP_SHOWWINDOW | SWP_FRAMECHANGED);
    Log("resize to %dx%d", w, h);
}

// ------------------------------------------------------------------- menu ---

static const int MENU_W = 400;
static const int MENU_H = 286;

static RECT RowRect(int i) { return RECT{ 10, 54 + i * 28, MENU_W - 10, 54 + i * 28 + 24 }; }
static RECT BtnRect(int i) { return RECT{ 12 + i * 190, 208, 12 + i * 190 + 178, 238 }; }

static void ToggleRow(int i)
{
    if (i == 0) InterlockedExchange(&g_dmgOn, g_dmgOn ? 0 : 1);
    if (i == 1) InterlockedExchange(&g_defOn, g_defOn ? 0 : 1);
    if (i == 2) InterlockedExchange(&g_stealth, g_stealth ? 0 : 1);
    if (i == 3) ApplyRisk(InterlockedCompareExchange(&g_risk, 1, 1) == 0);
    if (i == 4)
    {
        LONG v = InterlockedExchange(&g_resizeOn, g_resizeOn ? 0 : 1);
        MakeResizable(v != 0);
    }
    g_dirty = true;
}

static void AdjustRow(int i, int delta)
{
    if (i == 0) { g_dmg += delta; if (g_dmg < 1) g_dmg = 1; if (g_dmg > 50) g_dmg = 50; }
    if (i == 1) { g_def += delta; if (g_def < 1) g_def = 1; if (g_def > 50) g_def = 50; }
    g_dirty = true;
}

static void DrawMenu(HDC dc)
{
    RECT full = { 0, 0, MENU_W, MENU_H };
    HBRUSH bg = CreateSolidBrush(RGB(12, 13, 18));
    FillRect(dc, &full, bg);
    DeleteObject(bg);
    SetBkMode(dc, TRANSPARENT);

    HFONT fTitle = CreateFontA(18, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH, "Consolas");
    HFONT fText = CreateFontA(17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH, "Consolas");
    HFONT fSmall = CreateFontA(13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH, "Consolas");

    char line[256];
    SetTextColor(dc, RGB(255, 82, 120));
    SelectObject(dc, fTitle);
    TextOutA(dc, 12, 10, "ARK RE:CODE  ::  MOD", 20);

    SelectObject(dc, fSmall);
    SetTextColor(dc, RGB(120, 122, 132));
    const char* state = "waiting GameAssembly...";
    if (g_hookState == 1) state = "hook OK";
    else if (g_hookState == 2) state = "hook MISMATCH - not patched";
    else if (g_hookState == 3) state = "GameAssembly not found";
    else if (g_hookState == 4) state = "hook off";
    sprintf_s(line, "%s  hits %ld  camp %d/%d", state,
              (long)g_hookHits, (int)g_lastCamp, (int)g_lastPlayerCamp);
    TextOutA(dc, 12, 34, line, (int)strlen(line));

    bool riskNow = InterlockedCompareExchange(&g_risk, 1, 1) != 0;
    SetTextColor(dc, riskNow ? RGB(255, 120, 60) : RGB(90, 200, 140));
    TextOutA(dc, MENU_W - 150, 12, riskNow ? "TIER: RISK" : "TIER: SAFE", 10);

    if (InterlockedCompareExchange(&g_warn, 0, 0))
    {
        SetTextColor(dc, RGB(255, 90, 90));
        const char* w = g_warnMsg[0] ? g_warnMsg : "warning";
        TextOutA(dc, 12, MENU_H - 44, w, (int)strlen(w));
    }

    SelectObject(dc, fText);

    {
        bool on = InterlockedCompareExchange(&g_dmgOn, 1, 1) != 0;
        SetTextColor(dc, g_selected == 0 ? RGB(255, 226, 120) : RGB(215, 215, 225));
        sprintf_s(line, "%s  Damage dealt      x%.1f", on ? "[x]" : "[ ]", g_dmg);
        TextOutA(dc, 14, 56, line, (int)strlen(line));
        SetTextColor(dc, RGB(120, 122, 132));
        TextOutA(dc, MENU_W - 62, 56, " < > ", 5);
    }
    {
        bool on = InterlockedCompareExchange(&g_defOn, 1, 1) != 0;
        SetTextColor(dc, g_selected == 1 ? RGB(255, 226, 120) : RGB(215, 215, 225));
        sprintf_s(line, "%s  Damage taken      /%.1f", on ? "[x]" : "[ ]", g_def);
        TextOutA(dc, 14, 84, line, (int)strlen(line));
        SetTextColor(dc, RGB(120, 122, 132));
        TextOutA(dc, MENU_W - 62, 84, " < > ", 5);
    }
    {
        bool on = InterlockedCompareExchange(&g_stealth, 1, 1) != 0;
        SetTextColor(dc, g_selected == 2 ? RGB(255, 226, 120) : RGB(215, 215, 225));
        sprintf_s(line, "%s  Stealth  cap 10x noise 2%% no overkill", on ? "[x]" : "[ ]");
        TextOutA(dc, 14, 112, line, (int)strlen(line));
    }
    {
        bool on = InterlockedCompareExchange(&g_risk, 1, 1) != 0;
        SetTextColor(dc, g_selected == 3 ? RGB(255, 226, 120) : (on ? RGB(255, 150, 90) : RGB(215, 215, 225)));
        sprintf_s(line, "%s  RISK: damage/defence hook", on ? "[x]" : "[ ]");
        TextOutA(dc, 14, 140, line, (int)strlen(line));
    }
    {
        bool on = InterlockedCompareExchange(&g_resizeOn, 1, 1) != 0;
        SetTextColor(dc, g_selected == 4 ? RGB(255, 226, 120) : RGB(215, 215, 225));
        sprintf_s(line, "%s  SAFE: unlock window resize", on ? "[x]" : "[ ]");
        TextOutA(dc, 14, 168, line, (int)strlen(line));
    }

    SelectObject(dc, fSmall);
    const char* labels[2] = { "1280 x 720", "1024 x 576" };
    for (int i = 0; i < 2; i++)
    {
        RECT r = BtnRect(i);
        HBRUSH b = CreateSolidBrush(RGB(38, 40, 52));
        FillRect(dc, &r, b);
        DeleteObject(b);
        SetTextColor(dc, RGB(235, 235, 245));
        TextOutA(dc, r.left + 44, r.top + 8, labels[i], (int)strlen(labels[i]));
    }

    SetTextColor(dc, RGB(100, 102, 112));
    const char* hint = "0 menu  7 risk  8 stealth  9 preset  arrows";
    TextOutA(dc, 12, MENU_H - 22, hint, (int)strlen(hint));

    DeleteObject(fTitle);
    DeleteObject(fText);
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

static void OnMenuClick(int x, int y)
{
    for (int i = 0; i < 5; i++)
    {
        RECT r = RowRect(i);
        if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom)
        {
            if (x > MENU_W - 70 && i < 2)
                AdjustRow(i, x > MENU_W - 40 ? +1 : -1);
            else
                ToggleRow(i);
            g_selected = i;
            return;
        }
    }
    for (int i = 0; i < 2; i++)
    {
        RECT r = BtnRect(i);
        if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom)
        {
            ResizeGame(i == 0 ? 1280 : 1024, i == 0 ? 720 : 576);
            return;
        }
    }
}

static LRESULT CALLBACK MenuProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        DrawMenu(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN:
        OnMenuClick(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    case WM_RBUTTONDOWN:
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static DWORD WINAPI MenuThread(LPVOID)
{
    WNDCLASSA wc = {};
    wc.lpfnWndProc = MenuProc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "SysStatusWnd";
    RegisterClassA(&wc);

    g_menu = CreateWindowExA(
        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        "SysStatusWnd", "", WS_POPUP,
        40, 40, MENU_W, MENU_H, nullptr, nullptr, wc.hInstance, nullptr);

    if (!g_menu)
    {
        Log("menu create failed: %lu", GetLastError());
        return 0;
    }

    SetLayeredWindowAttributes(g_menu, 0, 235, LWA_ALPHA);
    SetWindowDisplayAffinity(g_menu, 0x00000011);   // WDA_EXCLUDEFROMCAPTURE

    ShowWindow(g_menu, SW_SHOWNOACTIVATE);
    SetWindowPos(g_menu, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    PaintMenu();

    bool kMenu = false, kUp = false, kDown = false, kLeft = false, kRight = false;
    bool kSpace = false, kStealth = false, kPreset = false, kRisk = false;
    int lastState = -1, tick = 0;

    MSG msg;
    while (true)
    {
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }

        if ((int)g_hookState != lastState) { lastState = (int)g_hookState; g_dirty = true; }

        bool menu = (GetAsyncKeyState(0x30) & 0x8000) != 0;      // 0
        bool up = (GetAsyncKeyState(VK_UP) & 0x8000) != 0;
        bool down = (GetAsyncKeyState(VK_DOWN) & 0x8000) != 0;
        bool left = (GetAsyncKeyState(VK_LEFT) & 0x8000) != 0;
        bool right = (GetAsyncKeyState(VK_RIGHT) & 0x8000) != 0;
        bool space = (GetAsyncKeyState(VK_SPACE) & 0x8000) != 0;
        bool stealth = (GetAsyncKeyState(0x38) & 0x8000) != 0;   // 8
        bool preset = (GetAsyncKeyState(0x39) & 0x8000) != 0;    // 9
        bool riskKey = (GetAsyncKeyState(0x37) & 0x8000) != 0;   // 7

        if (menu && !kMenu)
        {
            g_menuVisible = !g_menuVisible;
            ShowWindow(g_menu, g_menuVisible ? SW_SHOWNOACTIVATE : SW_HIDE);
        }
        if (stealth && !kStealth) ToggleRow(2);
        if (riskKey && !kRisk) ToggleRow(3);
        if (preset && !kPreset)
        {
            float p = g_dmg;
            if (p < 1.5f) p = 2.0f;
            else if (p < 3.5f) p = 5.0f;
            else if (p < 7.5f) p = 10.0f;
            else p = 1.0f;
            g_dmg = p;
            g_def = p;
            g_dirty = true;
        }
        if (up && !kUp) { g_selected = (g_selected + 4) % 5; g_dirty = true; }
        if (down && !kDown) { g_selected = (g_selected + 1) % 5; g_dirty = true; }
        if (left && !kLeft) AdjustRow(g_selected, -1);
        if (right && !kRight) AdjustRow(g_selected, +1);
        if (space && !kSpace) ToggleRow(g_selected);

        kMenu = menu; kUp = up; kDown = down; kLeft = left; kRight = right;
        kSpace = space; kStealth = stealth; kPreset = preset; kRisk = riskKey;

        if (g_dirty && g_menuVisible)
            PaintMenu();

        if (++tick >= 20)
        {
            tick = 0;
            if (g_menuVisible)
                SetWindowPos(g_menu, HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }

        Sleep(25);
    }
    return 0;
}

// ---------------------------------------------------------------- warnings ---

// The launcher stages this DLL in %TEMP% under a random name, so anything
// persistent must live in a stable place.
static void ConfigPath(const char* name, char* out)
{
    char base[MAX_PATH] = {};
    if (GetEnvironmentVariableA("LOCALAPPDATA", base, MAX_PATH))
    {
        sprintf_s(out, MAX_PATH, "%s\\ArkMod", base);
        CreateDirectoryA(out, nullptr);
        strcat_s(out, MAX_PATH, "\\");
        strcat_s(out, MAX_PATH, name);
        return;
    }
    GetModuleFileNameA(g_self, out, MAX_PATH);
    char* slash = strrchr(out, '\\');
    if (slash) *(slash + 1) = 0;
    strcat_s(out, MAX_PATH, name);
}

static void Warn(int bit, const char* msg)
{
    LONG prev = InterlockedOr(&g_warn, bit);
    if (!(prev & bit))
    {
        strncpy_s(g_warnMsg, sizeof(g_warnMsg), msg, _TRUNCATE);
        if (g_shm)
        {
            g_shm->warn |= bit;
            strncpy_s(g_shm->msg, sizeof(g_shm->msg), msg, _TRUNCATE);
        }
        Log("WARNING [%d]: %s", bit, msg);
    }
}

// Scanner lives in scan.h so the same code can be unit-tested offline.
static DWORD FindAddHPRva()
{
    return FindAddHPRvaIn((const BYTE*)g_gameAsm);
}

static void LogFingerprint()
{
    char path[MAX_PATH] = {};
    GetModuleFileNameA(g_gameAsm, path, MAX_PATH);
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    BYTE head[4096] = {};
    DWORD got = 0;
    ReadFile(h, head, sizeof(head), &got, nullptr);
    LARGE_INTEGER size = {};
    GetFileSizeEx(h, &size);
    CloseHandle(h);

    unsigned hash = 2166136261u;
    for (DWORD i = 0; i < got; i++) { hash ^= head[i]; hash *= 16777619u; }
    DWORD rva = FindAddHPRva();
    if (rva) g_addhpRva = rva;

    char fp[128] = {};
    sprintf_s(fp, sizeof(fp), "size=%lld hash=%08X rva=%08X",
              (long long)size.QuadPart, hash, rva);
    Log("GameAssembly %s", fp);

    char path2[MAX_PATH] = {};
    ConfigPath("fingerprint.txt", path2);
    char oldFp[128] = {};
    FILE* f = nullptr;
    if (fopen_s(&f, path2, "r") == 0 && f)
    {
        if (fgets(oldFp, sizeof(oldFp), f)) {}
        fclose(f);
    }
    if (oldFp[0] && strncmp(oldFp, fp, strlen(fp)) != 0)
        Warn(WARN_UPDATED, "game binary changed since last run");
    if (fopen_s(&f, path2, "w") == 0 && f)
    {
        fprintf(f, "%s\n", fp);
        fclose(f);
    }
}

static DWORD WINAPI SafeGuard(LPVOID)
{
    while (true)
    {
        Sleep(5000);
        if (InterlockedCompareExchange(&g_risk, 1, 1)) continue;   // risk tier: patch is expected
        if (!g_target) continue;
        __try
        {
            if (memcmp(g_target, kArkSignature, PROLOGUE_LEN) != 0)
                Warn(WARN_CODE_MODIFIED, "safe tier but game code is modified");
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    return 0;
}

// -------------------------------------------------------------- installer ---

static const BYTE kPrologue[PROLOGUE_LEN] = {
    0x48, 0x83, 0xEC, 0x28,
    0x44, 0x8B, 0x41, 0x30,
    0x48, 0x8B, 0x41, 0x28,
    0x44, 0x03, 0xC2
};

static const BYTE kAttRatePrologue[ATTRATE_LEN] = {
    0x48, 0x89, 0x5C, 0x24, 0x08,
    0x48, 0x89, 0x6C, 0x24, 0x10,
    0x48, 0x89, 0x74, 0x24, 0x18,
    0x48, 0x89, 0x7C, 0x24, 0x20,
    0x41, 0x56,
    0x48, 0x83, 0xEC, 0x30
};

typedef float (__fastcall * AttRateFn)(void*, void*, void*, void*);

// float GetSkillAttRate(this, BattleRoleData* source, ctx, list)
// Called inside CalculateSkillDamage - the real damage path.
static float __fastcall AttRate_Hook(void* self, void* source, void* ctx, void* list)
{
    float rate = ((AttRateFn)g_rateTramp)(self, source, ctx, list);
    __try
    {
        int camp = *(int*)((BYTE*)source + CAMP_OFF);
        int playerCamp = CachedPlayerCamp();
        LONG n = InterlockedIncrement(&g_rateHits);
        if (g_shm) { g_shm->hits = n; g_shm->camp = camp; g_shm->playerCamp = playerCamp; }

        if (n <= 20 || (n % 200) == 0)
            Log("AttRate #%ld camp=%d player=%d raw=%.3f mult=%.2f inst=%ld", (long)n, camp, playerCamp,
                rate, (double)g_dmg, (long)g_instant);

        if (playerCamp >= 0 && camp == playerCamp)
        {
            bool instant = InterlockedCompareExchange(&g_instant, 1, 1) != 0;
            bool dmgOn = InterlockedCompareExchange(&g_dmgOn, 1, 1) != 0;

            if (instant || dmgOn)
            {
                float out = rate;
                if (instant)
                {
                    // lethal override first: the stealth cap and the noise
                    // must not touch it, or one-hit silently becomes 10x
                    out = rate * INSTANT_MULT;
                    if (g_shm) g_shm->instant = 1;
                }
                else
                {
                    bool stealth = InterlockedCompareExchange(&g_stealth, 1, 1) != 0;
                    float m = g_dmg;
                    if (m > 20.0f) m = 20.0f;
                    if (stealth && m > 50.0f) m = 50.0f;
                    if (stealth) m *= Noise();
                    out = rate * m;
                }

                if (out > 1.0e9f) out = 1.0e9f;
                if (out < -1.0e9f) out = -1.0e9f;
                if (n <= 20 || (n % 200) == 0)
                    Log("AttRate #%ld %s %.3f -> %.3f", (long)n,
                        instant ? "INSTANT" : "scaled", (double)rate, (double)out);
                rate = out;
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    return rate;
}

static void InstallAttRate()
{
    if (!g_gameAsm) return;
    g_rateTarget = (BYTE*)g_gameAsm + ATTRATE_RVA;

    if (g_rateTarget[0] == 0x48 && g_rateTarget[1] == 0xB8 &&
        *(UINT64*)(g_rateTarget + 2) == (UINT64)&AttRate_Hook)
        return;

    if (memcmp(g_rateTarget, kAttRatePrologue, ATTRATE_LEN) != 0)
    {
        Warn(WARN_PROLOGUE, "GetSkillAttRate prologue mismatch (game updated?)");
        return;
    }

    g_rateTramp = (BYTE*)VirtualAlloc(nullptr, 256, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!g_rateTramp) return;

    memcpy(g_rateTramp, g_rateTarget, ATTRATE_LEN);
    EmitJumpBack(g_rateTramp + ATTRATE_LEN, g_rateTarget + ATTRATE_LEN);

    DWORD old = 0;
    if (!VirtualProtect(g_rateTarget, ATTRATE_LEN, PAGE_EXECUTE_READWRITE, &old)) return;

    BYTE patch[ATTRATE_LEN] = {};
    patch[0] = 0x48; patch[1] = 0xB8;
    *(UINT64*)(patch + 2) = (UINT64)&AttRate_Hook;
    patch[10] = 0xFF; patch[11] = 0xE0;
    for (int i = 12; i < ATTRATE_LEN; i++) patch[i] = 0x90;
    memcpy(g_rateTarget, patch, ATTRATE_LEN);

    VirtualProtect(g_rateTarget, ATTRATE_LEN, old, &old);
    FlushInstructionCache(GetCurrentProcess(), g_rateTarget, ATTRATE_LEN);
    Log("AttRate hook installed at %p", g_rateTarget);
}

static void RestoreAttRate()
{
    if (!g_rateTarget) return;
    DWORD old = 0;
    if (!VirtualProtect(g_rateTarget, ATTRATE_LEN, PAGE_EXECUTE_READWRITE, &old)) return;
    memcpy(g_rateTarget, kAttRatePrologue, ATTRATE_LEN);
    VirtualProtect(g_rateTarget, ATTRATE_LEN, old, &old);
    FlushInstructionCache(GetCurrentProcess(), g_rateTarget, ATTRATE_LEN);
    Log("AttRate hook removed");
}

// ------------------------------------------------------------- trampolines ---

// EmitJumpBack lives in tramp.h so the offline test can check the same bytes.

// ----------------------------------------------------------------- speed ---

typedef void (__fastcall * TimeScaleFn)(float);

static const BYTE kTimeScalePrologue[TIMESCALE_LEN] = {
    0x48, 0x83, 0xEC, 0x38,
    0x48, 0x8B, 0x05, 0xB5, 0xFB, 0x0F, 0x01,
    0x0F, 0x29, 0x74, 0x24, 0x20
};

// The copied prologue contains a RIP-relative load, so the trampoline has to
// sit within +/-2GB of the original code. Walk outwards from the target until
// the allocator hands back something usable. (The parameter is not called
// "near": that is a MSVC keyword.)
static BYTE* AllocNear(const BYTE* anchor, SIZE_T size)
{
    SYSTEM_INFO si = {};
    GetSystemInfo(&si);
    UINT64 gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
    UINT64 base = (UINT64)anchor;
    UINT64 lo = (UINT64)si.lpMinimumApplicationAddress;
    UINT64 hi = (UINT64)si.lpMaximumApplicationAddress;

    for (UINT64 step = 0; step < 0x60000000ull; step += gran)
    {
        if (step && base > step)
        {
            UINT64 down = base - step;
            if (down >= lo && down < hi)
            {
                void* p = VirtualAlloc((void*)down, size, MEM_COMMIT | MEM_RESERVE,
                                       PAGE_EXECUTE_READWRITE);
                if (p) return (BYTE*)p;
            }
        }
        if (base + step >= lo && base + step < hi)
        {
            void* p = VirtualAlloc((void*)(base + step), size, MEM_COMMIT | MEM_RESERVE,
                                   PAGE_EXECUTE_READWRITE);
            if (p) return (BYTE*)p;
        }
    }
    return nullptr;
}

// The slider is absolute above 1.0x: if it says 3, the game runs at 3, whatever
// the 2x button asked for. At exactly 1.0x the game keeps control of its own
// button, and a request for 0 (pause / frozen UI) is never overridden.
static void __fastcall TimeScale_Hook(float value)
{
    float out = value;
    __try
    {
        if (value > 0.0f)
        {
            g_lastRequested = value;
            float s = g_speed;
            if (!(s >= 1.0f)) s = 1.0f;
            if (s > 5.0f) s = 5.0f;
            if (s > 1.0f) out = s;

            LONG n = InterlockedIncrement(&g_speedHits);
            if (n <= 10 || (n % 100) == 0)
                Log("TimeScale #%ld game=%.2f out=%.2f", (long)n, (double)value, (double)out);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        out = value;
    }
    ((TimeScaleFn)g_tsTramp)(out);
}

static void InstallTimeScale()
{
    if (!g_gameAsm) return;
    g_tsTarget = (BYTE*)g_gameAsm + TIMESCALE_RVA;

    if (g_tsTarget[0] == 0x48 && g_tsTarget[1] == 0xB8 &&
        *(UINT64*)(g_tsTarget + 2) == (UINT64)&TimeScale_Hook)
        return;   // already patched

    if (memcmp(g_tsTarget, kTimeScalePrologue, TIMESCALE_LEN) != 0)
    {
        Warn(64, "Time.set_timeScale prologue mismatch (speed off)");
        return;
    }

    if (!g_tsTramp)
    {
        g_tsTramp = AllocNear(g_tsTarget, 64);
        if (!g_tsTramp) { Warn(64, "no memory near set_timeScale (speed off)"); return; }

        memcpy(g_tsTramp, kTimeScalePrologue, TIMESCALE_LEN);
        INT32 disp = 0;
        memcpy(&disp, g_tsTramp + TIMESCALE_DISP, 4);
        INT64 abs = (INT64)(g_tsTarget + TIMESCALE_NEXT) + (INT64)disp;
        INT64 rel = abs - (INT64)(g_tsTramp + TIMESCALE_NEXT);
        if (rel < -2147483647LL - 1 || rel > 2147483647LL)
        {
            VirtualFree(g_tsTramp, 0, MEM_RELEASE);
            g_tsTramp = nullptr;
            Warn(64, "speed trampoline out of range (speed off)");
            return;
        }
        INT32 rel32 = (INT32)rel;
        memcpy(g_tsTramp + TIMESCALE_DISP, &rel32, 4);

        EmitJumpBack(g_tsTramp + TIMESCALE_LEN, g_tsTarget + TIMESCALE_LEN);
    }

    DWORD old = 0;
    if (!VirtualProtect(g_tsTarget, TIMESCALE_LEN, PAGE_EXECUTE_READWRITE, &old)) return;

    BYTE patch[TIMESCALE_LEN] = {};
    patch[0] = 0x48; patch[1] = 0xB8;
    *(UINT64*)(patch + 2) = (UINT64)&TimeScale_Hook;
    patch[10] = 0xFF; patch[11] = 0xE0;
    for (int i = 12; i < TIMESCALE_LEN; i++) patch[i] = 0x90;
    memcpy(g_tsTarget, patch, TIMESCALE_LEN);

    VirtualProtect(g_tsTarget, TIMESCALE_LEN, old, &old);
    FlushInstructionCache(GetCurrentProcess(), g_tsTarget, TIMESCALE_LEN);
    Log("TimeScale hook installed at %p tramp=%p", g_tsTarget, g_tsTramp);

    if (g_speed > 1.0f) ((TimeScaleFn)g_tsTramp)(g_speed);
}

static void RestoreTimeScale()
{
    if (!g_tsTarget || !g_tsTramp) return;

    // put the game's own speed back before the detour disappears
    float back = g_lastRequested;
    if (!(back > 0.0f)) back = 1.0f;
    ((TimeScaleFn)g_tsTramp)(back);

    DWORD old = 0;
    if (!VirtualProtect(g_tsTarget, TIMESCALE_LEN, PAGE_EXECUTE_READWRITE, &old)) return;
    memcpy(g_tsTarget, kTimeScalePrologue, TIMESCALE_LEN);
    VirtualProtect(g_tsTarget, TIMESCALE_LEN, old, &old);
    FlushInstructionCache(GetCurrentProcess(), g_tsTarget, TIMESCALE_LEN);
    Log("TimeScale hook removed");
}

static void InstallHook()
{
    BYTE* base = (BYTE*)g_gameAsm;
    DWORD rva = FindAddHPRva();
    if (!rva) rva = g_addhpRva;
    if (!rva)
    {
        rva = ADDHP_RVA;
        Warn(WARN_RVA_FALLBACK, "AddHP signature not found, using fixed RVA");
    }
    g_target = base + rva;

    if (g_target[0] == 0x48 && g_target[1] == 0xB8 &&
        *(UINT64*)(g_target + 2) == (UINT64)&AddHP_Hook)
    {
        Log("hook already installed");
        g_hookState = 1;
        return;
    }

    if (memcmp(g_target, kArkSignature, PROLOGUE_LEN) != 0)
    {
        char got[3 * PROLOGUE_LEN + 1] = {};
        for (int i = 0; i < PROLOGUE_LEN; i++)
            sprintf_s(got + i * 3, 4, "%02X ", g_target[i]);
        Log("PROLOGUE MISMATCH at %p: %s", g_target, got);
        Warn(WARN_PROLOGUE, "hook target prologue mismatch (game updated?)");
        g_hookState = 2;
        return;
    }

    g_trampoline = (BYTE*)VirtualAlloc(nullptr, 128, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!g_trampoline) { Log("VirtualAlloc failed"); g_hookState = 2; return; }

    memcpy(g_trampoline, g_target, PROLOGUE_LEN);
    EmitJumpBack(g_trampoline + PROLOGUE_LEN, g_target + PROLOGUE_LEN);

    DWORD oldProtect = 0;
    if (!VirtualProtect(g_target, PROLOGUE_LEN, PAGE_EXECUTE_READWRITE, &oldProtect))
    { Log("VirtualProtect failed"); g_hookState = 2; return; }

    BYTE patch[PROLOGUE_LEN];
    patch[0] = 0x48; patch[1] = 0xB8;
    *(UINT64*)(patch + 2) = (UINT64)&AddHP_Hook;
    patch[10] = 0xFF; patch[11] = 0xE0;
    patch[12] = 0x90; patch[13] = 0x90; patch[14] = 0x90;
    memcpy(g_target, patch, PROLOGUE_LEN);

    VirtualProtect(g_target, PROLOGUE_LEN, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), g_target, PROLOGUE_LEN);

    Log("hook installed at %p (base %p)", g_target, base);
    g_hookState = 1;
    if (g_shm) g_shm->hookState = 1;
}

static void RestoreHook()
{
    if (!g_target || !g_gameAsm) return;
    DWORD oldProtect = 0;
    if (!VirtualProtect(g_target, PROLOGUE_LEN, PAGE_EXECUTE_READWRITE, &oldProtect))
        return;
    memcpy(g_target, kPrologue, PROLOGUE_LEN);
    VirtualProtect(g_target, PROLOGUE_LEN, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), g_target, PROLOGUE_LEN);
    g_hookState = 4;
    if (g_shm) g_shm->hookState = 4;
    Log("hook removed, code restored");
}

static void ApplyRisk(bool on)
{
    InterlockedExchange(&g_risk, on ? 1 : 0);
    if (g_shm) g_shm->risk = on ? 1 : 0;
    if (!g_gameAsm) { g_hookState = 3; return; }
    if (on) { InstallHook(); InstallAttRate(); InstallTimeScale(); }
    else { RestoreTimeScale(); RestoreAttRate(); RestoreHook(); }
}

// mode.txt next to the DLL: safe (default) | full | hook | menu | none
static int ReadMode()
{
    char path[MAX_PATH] = {};
    ConfigPath("mode.txt", path);

    char buf[32] = {};
    FILE* f = nullptr;
    if (fopen_s(&f, path, "r") == 0 && f)
    {
        if (fgets(buf, sizeof(buf), f)) {}
        fclose(f);
    }
    if (strstr(buf, "none")) return 0;
    if (strstr(buf, "hook")) return 1;
    if (strstr(buf, "menu")) return 2;
    if (strstr(buf, "full")) return 3;
    return 4;   // safe: menu + window only, no game memory touched
}

static DWORD SelfIntegrity()
{
    DWORD rid = 0;
    HANDLE tok = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok))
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

static void OpenShared()
{
    HANDLE h = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                  sizeof(ArkShared), ARK_SHARED_NAME);
    if (!h) return;
    g_shm = (ArkShared*)MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ArkShared));
    if (g_shm)
    {
        g_shm->magic = ARK_SHARED_MAGIC;
        g_shm->hookState = 0;
        Log("shared memory attached");
    }
}

static DWORD BootBody(int mode)
{
    Log("Ark Mod by " ARK_AUTHOR " build " ARK_BUILD);
    Log("ArkMod boot pid=%lu mode=%d", GetCurrentProcessId(), mode);
    OpenShared();

    DWORD il = SelfIntegrity();
    Log("process integrity=%lu", il);
    if (il && il < 0x3000)
        Warn(WARN_INTEGRITY, "game process integrity below high");
    if (mode == 0) return 0;

    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    if (strstr(exe, "UnityCrashHandler")) return 0;

    for (int i = 0; i < 600; i++)
    {
        g_gameAsm = GetModuleHandleA("GameAssembly.dll");
        if (g_gameAsm) break;
        Sleep(100);
    }
    Log("GameAssembly.dll at %p", g_gameAsm);
    if (g_gameAsm) { LogFingerprint(); CreateThread(nullptr, 0, SafeGuard, nullptr, 0, nullptr); }

    if (mode == 1 || mode == 3)
    {
        if (g_gameAsm) { Sleep(1500); ApplyRisk(true); }
        else g_hookState = 3;
    }
    if (mode == 2 || mode == 3 || mode == 4)
    {
        CreateThread(nullptr, 0, MenuThread, nullptr, 0, nullptr);
    }
    return 0;
}

extern "C" __declspec(dllexport) DWORD WINAPI ArkModInit(LPVOID)
{
    return BootBody(ReadMode());
}

// explicit mode: 1 = hook only (no in-game menu), 2 = menu only, 3 = both
extern "C" __declspec(dllexport) DWORD WINAPI ArkModBoot(LPVOID p)
{
    int m = (int)(INT_PTR)p;
    if (m <= 0 || m > 3) m = 1;
    return BootBody(m);
}

// toggle the patched code without unloading: 0 restores the original bytes
extern "C" __declspec(dllexport) DWORD WINAPI ArkModSetRisk(LPVOID p)
{
    ApplyRisk(((INT_PTR)p) != 0);
    return 0;
}

extern "C" __declspec(dllexport) DWORD WINAPI ArkModSetInstant(LPVOID p)
{
    LONG on = ((ULONG_PTR)p) != 0 ? 1 : 0;
    InterlockedExchange(&g_instant, on);
    if (g_shm) g_shm->instant = on;
    Log("one-hit -> %ld (x%.0f rate override)", (long)on, (double)INSTANT_MULT);
    return 0;
}

extern "C" __declspec(dllexport) DWORD WINAPI ArkModSetSpeed(LPVOID p)
{
    DWORD bits = (DWORD)(ULONG_PTR)p;
    float f = 0;
    memcpy(&f, &bits, 4);
    if (!(f >= 1.0f)) f = 1.0f;
    if (f > 5.0f) f = 5.0f;
    g_speed = f;
    Log("SetSpeed %.2f", (double)f);
    // apply right away: waiting for the game's next set_timeScale call would
    // look like the slider does nothing until the 2x button is pressed
    if (g_tsTramp) ((TimeScaleFn)g_tsTramp)(f);
    return 0;
}

extern "C" __declspec(dllexport) DWORD WINAPI ArkModSetDmg(LPVOID p)
{
    DWORD bits = (DWORD)(ULONG_PTR)p;
    float f = 0;
    memcpy(&f, &bits, 4);
    if (!(f >= 1.0f)) f = 1.0f;
    if (f > 20.0f) f = 20.0f;
    g_dmg = f;
    Log("SetDmg %.2f", (double)f);
    return 0;
}

extern "C" __declspec(dllexport) DWORD WINAPI ArkModSetDef(LPVOID p)
{
    DWORD bits = (DWORD)(ULONG_PTR)p;
    float f = 0;
    memcpy(&f, &bits, 4);
    if (!(f >= 1.0f)) f = 1.0f;
    if (f > 20.0f) f = 20.0f;
    g_def = f;
    Log("SetDef %.2f", (double)f);
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        g_self = inst;
        DisableThreadLibraryCalls(inst);
    }
    return TRUE;
}
