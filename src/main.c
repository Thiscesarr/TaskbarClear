/* TaskbarClear - main.c  (TaskbarClear.exe)
 *
 *   TaskbarClear.exe              start in background (used by autostart)
 *   TaskbarClear.exe --install    enable autostart for this exe and start
 *   TaskbarClear.exe --uninstall  disable autostart, stop, restore taskbar
 *   TaskbarClear.exe --stop       stop and restore the taskbar
 *
 * The resident process (--daemon) only links kernel32: it injects the hook
 * through a short-lived child (--inject), then sleeps on explorer's process
 * handle so it can re-inject if explorer restarts. Everything else is loaded
 * dynamically in the short-lived code paths.
 */
#include "common.h"

#define RUN_KEY   L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define RUN_VALUE L"TaskbarClear"

static WCHAR g_exe[MAX_PATH];

static void *imp(const WCHAR *dll, const char *fn)
{
    HMODULE m = LoadLibraryExW(dll, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return m ? (void *)GetProcAddress(m, fn) : NULL;
}

static const WCHAR *args_of(const WCHAR *cl)
{
    if (*cl == L'"') { cl++; while (*cl && *cl != L'"') cl++; if (*cl) cl++; }
    else while (*cl && *cl != L' ' && *cl != L'\t') cl++;
    while (*cl == L' ' || *cl == L'\t') cl++;
    return cl;
}

static BOOL starts_with(const WCHAR *s, const WCHAR *p)
{
    while (*p) if (*s++ != *p++) return FALSE;
    return *s == 0 || *s == L' ';
}

static DWORD spawn_self(const WCHAR *arg, BOOL wait)
{
    STARTUPINFOW si; PROCESS_INFORMATION pi; WCHAR cmd[MAX_PATH + 32]; DWORD code = 0;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_FORCEOFFFEEDBACK;
    lstrcpyW(cmd, L"\""); lstrcatW(cmd, g_exe); lstrcatW(cmd, L"\" "); lstrcatW(cmd, arg);
    if (!CreateProcessW(g_exe, cmd, NULL, NULL, FALSE, NORMAL_PRIORITY_CLASS | CREATE_NO_WINDOW,
                        NULL, NULL, &si, &pi)) return 0;
    if (wait) {
        if (WaitForSingleObject(pi.hProcess, 60000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
        else TerminateProcess(pi.hProcess, 0);
    }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return code == STILL_ACTIVE ? 0 : code;
}

/* --inject: returns explorer's pid on success, 0 otherwise. */
static DWORD do_inject(void)
{
    typedef HRESULT (WINAPI *IXDE)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, CLSID, LPCWSTR);
    HWND (WINAPI *findWindow)(LPCWSTR, LPCWSTR) = imp(L"user32.dll", "FindWindowW");
    DWORD (WINAPI *windowPid)(HWND, LPDWORD) = imp(L"user32.dll", "GetWindowThreadProcessId");
    IXDE ixde; HWND tray; DWORD pid = 0, n; WCHAR dll[MAX_PATH], ep[] = L"VisualDiagConnection1"; int i;

    if (!findWindow || !windowPid) return 0;
    tray = findWindow(L"Shell_TrayWnd", NULL);
    if (!tray || !windowPid(tray, &pid) || !pid) return 0;
    ixde = (IXDE)imp(L"Windows.UI.Xaml.dll", "InitializeXamlDiagnosticsEx");
    if (!ixde) return 0;

    /* newest TaskbarClearHook*.dll next to the exe: updates use a new file name because
     * explorer keeps the previous one loaded (and would reuse it for the same path) */
    lstrcpyW(dll, g_exe);
    n = lstrlenW(dll);
    while (n && dll[n - 1] != L'\\') n--;
    lstrcpyW(dll + n, L"TaskbarClearHook*.dll");
    {
        WIN32_FIND_DATAW fd; FILETIME best = { 0, 0 }; WCHAR name[MAX_PATH]; HANDLE f = FindFirstFileW(dll, &fd);
        if (f == INVALID_HANDLE_VALUE) return 0;
        name[0] = 0;
        do {
            if (CompareFileTime(&fd.ftLastWriteTime, &best) > 0) { best = fd.ftLastWriteTime; lstrcpyW(name, fd.cFileName); }
        } while (FindNextFileW(f, &fd));
        FindClose(f);
        if (!name[0]) return 0;
        lstrcpyW(dll + n, name);
    }

    for (i = 1; i <= 9; i++) {               /* one connection name per TAP; try the next if taken */
        ep[20] = (WCHAR)(L'0' + i);
        if (SUCCEEDED(ixde(ep, pid, L"", dll, CLSID_TbcTap, NULL))) return pid;
    }
    return 0;
}

static void lighten_process(void)
{
    MEMORY_PRIORITY_INFORMATION mp;
    PROCESS_POWER_THROTTLING_STATE pt;
    mp.MemoryPriority = MEMORY_PRIORITY_VERY_LOW;
    SetProcessInformation(GetCurrentProcess(), ProcessMemoryPriority, &mp, sizeof mp);
    memset(&pt, 0, sizeof pt);
    pt.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    pt.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    pt.StateMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;      /* EcoQoS / efficiency mode */
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pt, sizeof pt);
}

static void trim(void)
{
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
}

/* --daemon: resident watchdog */
static UINT run_daemon(void)
{
    HANDLE stop, mutex, proc;
    DWORD pid, injectedAt, r; int attempt, quickDeaths = 0;

    mutex = CreateMutexW(NULL, FALSE, TBC_MUTEX);
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    stop = CreateEventW(NULL, TRUE, FALSE, TBC_STOP_EVENT);
    if (!stop) return 1;
    ResetEvent(stop);
    lighten_process();

    for (;;) {
        /* explorer may still be starting (logon) or restarting: retry patiently */
        for (attempt = 0; !(pid = spawn_self(L"--inject", TRUE)); attempt++) {
            trim();
            if (WaitForSingleObject(stop, attempt < 60 ? 1000 : 5000) == WAIT_OBJECT_0) return 0;
        }
        injectedAt = GetTickCount();
        proc = OpenProcess(SYNCHRONIZE, FALSE, pid);
        trim();
        if (!proc) {
            if (WaitForSingleObject(stop, 5000) == WAIT_OBJECT_0) return 0;
            continue;
        }
        {
            HANDLE hs[2] = { stop, proc };
            r = WaitForMultipleObjects(2, hs, FALSE, INFINITE);
        }
        CloseHandle(proc);
        if (r == WAIT_OBJECT_0) return 0;

        /* explorer exited. Guard against a crash loop: give up after 3 quick deaths. */
        if (GetTickCount() - injectedAt < 60000) { if (++quickDeaths >= 3) return 2; }
        else quickDeaths = 0;
        if (WaitForSingleObject(stop, 2000) == WAIT_OBJECT_0) return 0;
    }
}

static void do_stop(void)
{
    HANDLE e = OpenEventW(EVENT_MODIFY_STATE, FALSE, TBC_STOP_EVENT);
    if (e) { SetEvent(e); CloseHandle(e); }
    wait_session_end(10000);      /* returns once the taskbar is restored */
}

static BOOL set_autostart(BOOL enable)
{
    LSTATUS (WINAPI *regCreate)(HKEY, LPCWSTR, DWORD, LPWSTR, DWORD, REGSAM, const SECURITY_ATTRIBUTES *, PHKEY, LPDWORD)
        = imp(L"advapi32.dll", "RegCreateKeyExW");
    LSTATUS (WINAPI *regSet)(HKEY, LPCWSTR, DWORD, DWORD, const BYTE *, DWORD) = imp(L"advapi32.dll", "RegSetValueExW");
    LSTATUS (WINAPI *regDel)(HKEY, LPCWSTR) = imp(L"advapi32.dll", "RegDeleteValueW");
    LSTATUS (WINAPI *regClose)(HKEY) = imp(L"advapi32.dll", "RegCloseKey");
    HKEY k; WCHAR val[MAX_PATH + 4]; LSTATUS s;

    if (!regCreate || !regSet || !regDel || !regClose) return FALSE;
    if (regCreate(HKEY_CURRENT_USER, RUN_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL)) return FALSE;
    if (enable) {
        lstrcpyW(val, L"\""); lstrcatW(val, g_exe); lstrcatW(val, L"\"");
        s = regSet(k, RUN_VALUE, 0, REG_SZ, (const BYTE *)val, (DWORD)(lstrlenW(val) + 1) * sizeof(WCHAR));
    } else {
        s = regDel(k, RUN_VALUE);
        if (s == ERROR_FILE_NOT_FOUND) s = 0;
    }
    regClose(k);
    return s == 0;
}

void WINAPI start(void)
{
    const WCHAR *a;
    UINT code = 0;

    GetModuleFileNameW(NULL, g_exe, MAX_PATH);
    a = args_of(GetCommandLineW());

    if (starts_with(a, L"--inject"))         code = do_inject();
    else if (starts_with(a, L"--daemon"))    code = run_daemon();
    else if (starts_with(a, L"--stop"))      do_stop();
    else if (starts_with(a, L"--install"))   { code = set_autostart(TRUE) ? 0 : 1; spawn_self(L"--daemon", FALSE); }
    else if (starts_with(a, L"--uninstall")) { code = set_autostart(FALSE) ? 0 : 1; do_stop(); }
    else                                     spawn_self(L"--daemon", FALSE);   /* returns at once: no busy cursor */

    ExitProcess(code);
}
