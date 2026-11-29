// Offline test of the hook mechanics, no game required.
//
// Case 1: synthetic function with the exact AddHP prologue. Applies the same
// 15-byte patch + trampoline the mod uses and calls through the hook. The old
// 14-byte copy bug would crash here; the 15-byte version passes.
//
// Case 2: synthetic function shaped like Time.set_timeScale - its prologue
// loads a pointer into rax and the code *after* the copied bytes tests rax.
// The tail must therefore not touch rax. The real crash of out29 was exactly
// this: "mov rax,imm64 / jmp rax" overwrote the TimeManager pointer, the
// function jumped to itself and the second pass faulted on a misaligned movaps
// at GameAssembly+0x2B2E6BE.

#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "tramp.h"

typedef void (__fastcall *Fn)(void*, int);

static Fn   g_tramp = nullptr;
static int  g_calls = 0;

static void __fastcall Hook(void* self, int delta)
{
    g_calls++;
    g_tramp(self, delta);
}

static volatile UINT64 g_marker = 0x1122334455667788ull;

// NOTE: the synthetic function below loads its pointer with a RIP-relative
// operand, exactly like the real Time.set_timeScale. That only works when the
// data lives within 2GB of the code, so the marker is placed inside the same
// allocation - this is also why the real hook has to allocate its trampoline
// near GameAssembly instead of anywhere in the process.

static BYTE* AllocCode(SIZE_T n)
{
    return (BYTE*)VirtualAlloc(nullptr, n, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
}

int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    bool ok = true;

    // ---------------------------------------------------------------- case 1
    static const BYTE prologue[15] = {
        0x48, 0x83, 0xEC, 0x28,
        0x44, 0x8B, 0x41, 0x30,
        0x48, 0x8B, 0x41, 0x28,
        0x44, 0x03, 0xC2
    };
    static const BYTE body[] = {
        0x44, 0x89, 0x41, 0x30,     // mov [rcx+30h], r8d
        0x48, 0x83, 0xC4, 0x28,     // add rsp, 28h
        0xC3                        // ret
    };

    BYTE* code = AllocCode(4096);
    if (!code) { printf("FAIL alloc\n"); return 1; }
    memcpy(code, prologue, sizeof(prologue));
    memcpy(code + sizeof(prologue), body, sizeof(body));

    g_tramp = (Fn)AllocCode(4096);
    if (!g_tramp) { printf("FAIL alloc tramp\n"); return 1; }
    memcpy(g_tramp, code, 15);
    EmitJumpBack((BYTE*)g_tramp + 15, code + 15);

    BYTE patch[15] = { 0x48, 0xB8 };
    *(UINT64*)(patch + 2) = (UINT64)&Hook;
    patch[10] = 0xFF; patch[11] = 0xE0;
    patch[12] = 0x90; patch[13] = 0x90; patch[14] = 0x90;

    DWORD old = 0;
    VirtualProtect(code, 15, PAGE_EXECUTE_READWRITE, &old);
    memcpy(code, patch, 15);
    VirtualProtect(code, 15, old, &old);
    FlushInstructionCache(GetCurrentProcess(), code, 15);

    struct { BYTE pad[0x30]; int hp; } s = {};
    s.hp = 100;

    ((Fn)code)(&s, -30);

    ok = (s.hp == 70) && (g_calls == 1);
    printf("hp=%d (expected 70) calls=%d (expected 1) -> %s\n", s.hp, g_calls, ok ? "PASS" : "FAIL");

    ((Fn)code)(&s, -20);
    ok = ok && (s.hp == 50) && (g_calls == 2);
    printf("hp=%d (expected 50) calls=%d (expected 2) -> %s\n", s.hp, g_calls, ok ? "PASS" : "FAIL");

    // ---------------------------------------------------------------- case 2
    // sub rsp,28 / mov rax,[rip+marker] / mov [rsp+20],rcx / test rax,rax
    // / jne +2 / xor eax,eax / add rsp,30 / ret
    BYTE* ts = AllocCode(4096);
    if (!ts) { printf("FAIL alloc ts\n"); return 1; }

    int i = 0;
    ts[i++] = 0x48; ts[i++] = 0x83; ts[i++] = 0xEC; ts[i++] = 0x28;   // sub rsp,28
    ts[i++] = 0x48; ts[i++] = 0x8B; ts[i++] = 0x05;                   // mov rax,[rip+disp]
    int disp_at = i;
    i += 4;
    ts[i++] = 0x48; ts[i++] = 0x89; ts[i++] = 0x4C; ts[i++] = 0x24; ts[i++] = 0x20;
    ts[i++] = 0x48; ts[i++] = 0x85; ts[i++] = 0xC0;                   // test rax,rax
    ts[i++] = 0x75; ts[i++] = 0x02;                                   // jne +2 (skip xor)
    ts[i++] = 0x31; ts[i++] = 0xC0;                                   // xor eax,eax
    ts[i++] = 0x48; ts[i++] = 0x83; ts[i++] = 0xC4; ts[i++] = 0x28;   // add rsp,28
    ts[i++] = 0xC3;                                                   // ret

    // marker and trampolines live in the same page as the code, because the
    // RIP-relative load can only reach data within 2GB (same reason the mod
    // allocates its trampoline next to GameAssembly).
    UINT64* marker = (UINT64*)(ts + 2048);
    *marker = g_marker;
    BYTE* tsTramp = ts + 512;
    BYTE* badTramp = ts + 1024;

    INT32 disp = (INT32)((BYTE*)marker - (ts + disp_at + 4));
    memcpy(ts + disp_at, &disp, 4);

    const int TS_LEN = 16;   // 4 + 7 + 5, same boundary as the real 16 bytes
    memcpy(tsTramp, ts, TS_LEN);

    // rewrite the RIP displacement for the new location
    INT32 orig = 0;
    memcpy(&orig, tsTramp + disp_at, 4);
    INT64 abs = (INT64)(ts + disp_at + 4) + orig;
    INT64 rel = abs - (INT64)(tsTramp + disp_at + 4);
    INT32 rel32 = (INT32)rel;
    memcpy(tsTramp + disp_at, &rel32, 4);
    EmitJumpBack(tsTramp + TS_LEN, ts + TS_LEN);
    FlushInstructionCache(GetCurrentProcess(), tsTramp, 64);

    UINT64 got = ((UINT64 (*)(void))tsTramp)();
    bool rax_ok = (got == g_marker);
    printf("trampoline keeps rax: %016llx %s\n", (unsigned long long)got,
           rax_ok ? "PASS" : "FAIL");
    ok = ok && rax_ok;

    // the tail must be jmp [rip+0], never mov rax / jmp rax
    BYTE tail[14] = {};
    EmitJumpBack(tail, ts + TS_LEN);
    bool tail_ok = tail[0] == 0xFF && tail[1] == 0x25 &&
                   tail[2] == 0 && tail[3] == 0 && tail[4] == 0 && tail[5] == 0;
    printf("tail is jmp [rip+0] -> %s\n", tail_ok ? "PASS" : "FAIL");
    ok = ok && tail_ok;

    // negative control: the old tail clobbers rax, so the function returns the
    // jump target instead of the marker. This is the out29 crash in one line.
    memcpy(badTramp, ts, TS_LEN);
    {
        INT32 d0 = 0;
        memcpy(&d0, badTramp + disp_at, 4);
        INT64 a2 = (INT64)(ts + disp_at + 4) + d0;
        INT32 r2 = (INT32)(a2 - (INT64)(badTramp + disp_at + 4));
        memcpy(badTramp + disp_at, &r2, 4);
    }
    BYTE* q = badTramp + TS_LEN;
    *q++ = 0x48; *q++ = 0xB8;
    *(UINT64*)q = (UINT64)(ts + TS_LEN); q += 8;
    *q++ = 0xFF; *q++ = 0xE0;
    FlushInstructionCache(GetCurrentProcess(), badTramp, 64);
    UINT64 bad = ((UINT64 (*)(void))badTramp)();
    bool bad_ok = (bad != g_marker);
    printf("old tail clobbers rax: %016llx %s\n", (unsigned long long)bad,
           bad_ok ? "PASS (bug reproduced)" : "FAIL");
    ok = ok && bad_ok;

    return ok ? 0 : 1;
}
