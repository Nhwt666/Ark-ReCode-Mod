#pragma once
// Shared memory between the injected DLL (RISK tier) and the launcher menu.
// In SAFE tier nothing creates it: the launcher runs alone.

#include <windows.h>

#define ARK_SHARED_NAME  "Local\\ArkModShared"
#define ARK_SHARED_MAGIC 0x41524B31L

#pragma pack(push, 1)
struct ArkShared
{
    volatile LONG magic;
    volatile LONG risk;
    volatile LONG hits;
    volatile LONG warn;
    volatile LONG hookState;
    volatile LONG camp;
    volatile LONG playerCamp;
    volatile LONG instant;
    char          msg[192];
};
#pragma pack(pop)
