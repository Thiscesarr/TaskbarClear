/* TaskbarClear - shared definitions and tiny C-runtime replacements.
 * Both binaries are built with -nostdlib, so the few routines the compiler
 * may emit calls to are provided here. */
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* {6E2A1C47-3B8D-4F61-9A2E-51C70D84B319} */
static const CLSID CLSID_TbcTap = { 0x6e2a1c47, 0x3b8d, 0x4f61, { 0x9a, 0x2e, 0x51, 0xc7, 0x0d, 0x84, 0xb3, 0x19 } };

#define TBC_STOP_EVENT  L"Local\\TaskbarClear.Stop"
#define TBC_MUTEX       L"Local\\TaskbarClear.Instance"

void *memset(void *d, int c, size_t n)
{
    void *r = d;
    __asm__ __volatile__("rep stosb" : "+D"(d), "+c"(n) : "a"(c) : "memory");
    return r;
}

void *memcpy(void *d, const void *s, size_t n)
{
    void *r = d;
    __asm__ __volatile__("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
    return r;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *x = (const unsigned char *)a, *y = (const unsigned char *)b;
    for (; n; n--, x++, y++)
        if (*x != *y) return *x - *y;
    return 0;
}

static inline BOOL guid_eq(const GUID *a, const GUID *b)
{
    const ULONGLONG *x = (const ULONGLONG *)a, *y = (const ULONGLONG *)b;
    return x[0] == y[0] && x[1] == y[1];
}

static inline BOOL wcs_eq(const WCHAR *a, const WCHAR *b)
{
    if (!a || !b) return a == b;
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}

#define TBC_SESSION_MUTEX L"Local\\TaskbarClear.Session"   /* held by the hook while a session runs */

/* Wait until the hook inside explorer has fully finished its session (after a stop request). */
static inline void wait_session_end(DWORD ms)
{
    HANDLE m = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, TBC_SESSION_MUTEX);
    if (m) {
        DWORD r = WaitForSingleObject(m, ms);
        if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED) ReleaseMutex(m);
        CloseHandle(m);
    }
}
