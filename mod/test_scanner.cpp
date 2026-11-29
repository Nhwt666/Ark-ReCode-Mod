// Offline test of the signature scanner (scan.h) on synthetic PE images.
// Proves the scanner is position- and section-agnostic, which is what keeps
// the mod working after the game moves the function to another section/RVA.

#include "scan.h"
#include <stdio.h>
#include <string.h>

static bool failures = false;

static void check(const char* name, bool ok, unsigned got, unsigned want)
{
    printf("%s  %-42s got=%#x want=%#x\n", ok ? "PASS" : "FAIL", name, got, want);
    if (!ok) failures = true;
}

// Builds a minimal PE64 image in a plain buffer with two sections.
static BYTE* BuildImage(BYTE* buf, SIZE_T size, int* outSectionCount)
{
    memset(buf, 0, size);
    auto* dos = (IMAGE_DOS_HEADER*)buf;
    dos->e_magic = IMAGE_DOS_SIGNATURE;
    dos->e_lfanew = 0x80;

    auto* nt = (IMAGE_NT_HEADERS64*)(buf + dos->e_lfanew);
    nt->Signature = IMAGE_NT_SIGNATURE;
    nt->FileHeader.NumberOfSections = 2;
    nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);

    auto* sec = IMAGE_FIRST_SECTION(nt);
    strcpy_s((char*)sec[0].Name, 8, ".data");
    sec[0].VirtualAddress = 0x1000;
    sec[0].Misc.VirtualSize = 0x1000;

    strcpy_s((char*)sec[1].Name, 8, "il2cpp");
    sec[1].VirtualAddress = 0x2000;
    sec[1].Misc.VirtualSize = 0x100000;

    *outSectionCount = 2;
    return buf;
}

int main()
{
    const SIZE_T SIZE = 0x200000;
    BYTE* buf = (BYTE*)VirtualAlloc(nullptr, SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!buf) { printf("FAIL alloc\n"); return 1; }

    int nsec = 0;
    BuildImage(buf, SIZE, &nsec);

    // no signature yet
    check("empty image -> not found", FindAddHPRvaIn(buf) == 0, FindAddHPRvaIn(buf), 0);

    // signature in a late section (the real layout)
    memcpy(buf + 0x2000 + 0x1234, kArkSignature, sizeof(kArkSignature));
    unsigned rva = FindAddHPRvaIn(buf);
    check("signature in il2cpp section", rva == 0x3234, rva, 0x3234);

    // same signature in the first section: scanner must not care
    memset(buf + 0x2000 + 0x1234, 0, sizeof(kArkSignature));
    memcpy(buf + 0x1000 + 0x10, kArkSignature, sizeof(kArkSignature));
    rva = FindAddHPRvaIn(buf);
    check("signature in first section", rva == 0x1010, rva, 0x1010);

    // truncated image must not crash or read past the end
    memcpy(buf + 0x1010, kArkSignature, sizeof(kArkSignature));
    auto* dos = (IMAGE_DOS_HEADER*)buf;
    auto* nt = (IMAGE_NT_HEADERS64*)(buf + dos->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt);
    sec[0].Misc.VirtualSize = 0x10;      // shorter than the signature
    rva = FindAddHPRvaIn(buf);
    check("short section -> not found", rva == 0, rva, 0);

    // garbage pointer must be handled by SEH
    rva = FindAddHPRvaIn((const BYTE*)0x10);
    check("bad pointer -> 0", rva == 0, rva, 0);

    VirtualFree(buf, 0, MEM_RELEASE);
    printf("\n%s\n", failures ? "FAILED" : "ALL CHECKS PASSED");
    return failures ? 1 : 0;
}
