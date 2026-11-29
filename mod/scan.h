#pragma once
// Shared between the DLL and the tests: how the AddHP function is located.

#include <windows.h>

// 19-byte signature: AddHP prologue + the store right after it.
// The function lives in the "il2cpp" section, not .text.
static const BYTE kArkSignature[19] = {
    0x48, 0x83, 0xEC, 0x28,
    0x44, 0x8B, 0x41, 0x30,
    0x48, 0x8B, 0x41, 0x28,
    0x44, 0x03, 0xC2,
    0x44, 0x89, 0x41, 0x30
};

// Scans a mapped PE image for the signature. Returns the RVA, or 0.
// Section layout is not assumed: every section is scanned, because the game
// moved the code from .text into "il2cpp" between builds.
static inline DWORD FindAddHPRvaIn(const BYTE* base)
{
    if (!base) return 0;
    __try
    {
        auto* dos = (const IMAGE_DOS_HEADER*)base;
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
        auto* nt = (const IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;

        auto* sec = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++)
        {
            const BYTE* start = base + sec[i].VirtualAddress;
            SIZE_T len = sec[i].Misc.VirtualSize;
            for (SIZE_T off = 0; off + sizeof(kArkSignature) <= len; off++)
            {
                if (memcmp(start + off, kArkSignature, sizeof(kArkSignature)) == 0)
                    return (DWORD)((start + off) - base);
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    return 0;
}
