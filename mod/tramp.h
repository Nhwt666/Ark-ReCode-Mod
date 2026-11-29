#pragma once
// Tail of every trampoline: jump back into the original function body.
//
// It must NOT be "mov rax, imm64 / jmp rax": the copied prologue can leave a
// live value in rax and the next instructions may test it. Time.set_timeScale
// loads its TimeManager pointer into rax and checks it for null *after* the
// copied bytes; clobbering rax there turns the function into an endless
// self-jump, and the second pass crashes on a misaligned movaps.
//
// `jmp qword ptr [rip+0]` touches no register. Kept in a header so the offline
// trampoline test can exercise exactly the bytes the mod installs.

#include <windows.h>

static inline BYTE* EmitJumpBack(BYTE* p, BYTE* dest)
{
    *p++ = 0xFF; *p++ = 0x25;                  // jmp qword ptr [rip+0]
    *p++ = 0x00; *p++ = 0x00; *p++ = 0x00; *p++ = 0x00;
    *(UINT64*)p = (UINT64)dest;
    return p + 8;
}
