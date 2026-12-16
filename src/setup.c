/* TaskbarClear - setup.c  (TaskbarClearSetup.exe)
 *
 * Self-contained per-user installer: TaskbarClear.exe and the hook DLL are embedded
 * as resources. No admin rights; installs to %LOCALAPPDATA%\Programs\TaskbarClear,
 * enables autostart, registers an entry in Settings > Apps, and copies itself there
 * as Uninstall.exe.
 *
 *   TaskbarClearSetup.exe [--silent]               install / update
 *   TaskbarClearSetup.exe --uninstall [--silent]   remove
 */
#include "common.h"
#include <commctrl.h>
#include "resource.h"

#ifndef TBC_VERSION
#define TBC_VERSION "1.0.0"
#endif
#define WIDEN2(x) L##x
#define WIDEN(x) WIDEN2(x)
#define VERSION_W WIDEN(TBC_VERSION)

#define RUN_KEY       L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define RUNONCE_KEY   L"Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce"
#define UNINST_KEY    L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\TaskbarClear"
#define APP_NAME      L"TaskbarClear"
#define REPO_URL      L"https://github.com/Thiscesarr/TaskbarClear"

#define BTN_INSTALL   100
#define BTN_UNINSTALL 101

typedef struct {
    const WCHAR *title, *installHead, *updateHead, *body, *btnInstall, *btnUpdate, *btnUninstall,
                *uninstallHead, *uninstallBody, *doneInstall, *doneInstallBody, *doneUninstall,
                *doneUninstallBody, *failed;
} Strings;

static const Strings EN = {
    L"TaskbarClear Setup",
    L"Install TaskbarClear " VERSION_W,
    L"Update TaskbarClear to " VERSION_W,
    L"Makes the Windows 11 taskbar transparent while no window is maximized or fullscreen, "
    L"and brings the normal taskbar back when one is (per monitor). Uses less than 1 MB of RAM.\n\n"
    L"Installs for the current user only (no admin) and starts with Windows.",
    L"Install\nInstall and start TaskbarClear now",
    L"Update / reinstall\nReplace the installed copy and restart it",
    L"Uninstall\nStop TaskbarClear and remove it",
    L"Uninstall TaskbarClear?",
    L"TaskbarClear will stop, the normal taskbar will be restored and it will no longer start with Windows.",
    L"TaskbarClear is running",
    L"The taskbar becomes transparent whenever no window is maximized on its monitor.\n"
    L"To remove it later: Settings > Apps > Installed apps > TaskbarClear.",
    L"TaskbarClear was removed",
    L"The normal taskbar has been restored. Any file Windows still holds open is deleted at your next sign-in.",
    L"Something went wrong",
};

static const Strings PT = {
    L"Instalação do TaskbarClear",
    L"Instalar o TaskbarClear " VERSION_W,
    L"Atualizar o TaskbarClear para " VERSION_W,
    L"Deixa a barra de tarefas do Windows 11 transparente enquanto nenhuma janela estiver maximizada "
    L"ou em tela cheia, e traz a barra normal de volta quando houver (por monitor). Usa menos de 1 MB de RAM.\n\n"
    L"Instala só para o usuário atual (sem administrador) e inicia junto com o Windows.",
    L"Instalar\nInstalar e iniciar o TaskbarClear agora",
    L"Atualizar / reinstalar\nSubstituir a cópia instalada e reiniciar",
    L"Desinstalar\nParar o TaskbarClear e removê-lo",
    L"Desinstalar o TaskbarClear?",
    L"O TaskbarClear será parado, a barra normal será restaurada e ele não iniciará mais com o Windows.",
    L"O TaskbarClear está rodando",
    L"A barra fica transparente sempre que nenhuma janela estiver maximizada no monitor dela.\n"
    L"Para remover depois: Configurações > Aplicativos > Aplicativos instalados > TaskbarClear.",
    L"O TaskbarClear foi removido",
    L"A barra normal foi restaurada. Arquivos que o Windows ainda mantém abertos serão apagados no próximo login.",
    L"Algo deu errado",
};

static const Strings *S = &EN;
static WCHAR g_self[MAX_PATH], g_dir[MAX_PATH], g_exe[MAX_PATH], g_uninst[MAX_PATH];
static BOOL g_silent;
static HICON g_icon;

/* ---------- small helpers ---------- */
static BOOL has_arg(const WCHAR *cl, const WCHAR *a)
{
    int n = lstrlenW(a);
    for (; *cl; cl++) {
        int i = 0;
        while (i < n && cl[i] == a[i]) i++;
        if (i == n && (cl[n] == 0 || cl[n] == L' ')) return TRUE;
    }
    return FALSE;
}

static void path_join(WCHAR *out, const WCHAR *dir, const WCHAR *name)
{
    lstrcpyW(out, dir); lstrcatW(out, L"\\"); lstrcatW(out, name);
}

static int dialog(const WCHAR *head, const WCHAR *body, const TASKDIALOG_BUTTON *btns, UINT nbtn,
                  BOOL cancel, PCWSTR stdIcon)
{
    TASKDIALOGCONFIG c; int pressed = IDCANCEL;
    if (g_silent) return btns ? btns[0].nButtonID : IDOK;
    memset(&c, 0, sizeof c);
    c.cbSize = sizeof c;
    c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW |
                (btns ? TDF_USE_COMMAND_LINKS : 0) | (stdIcon ? 0 : TDF_USE_HICON_MAIN);
    c.pszWindowTitle = S->title;
    if (stdIcon) c.pszMainIcon = stdIcon; else c.hMainIcon = g_icon;
    c.pszMainInstruction = head;
    c.pszContent = body;
    c.pButtons = btns; c.cButtons = nbtn;
    c.dwCommonButtons = btns ? (cancel ? TDCBF_CANCEL_BUTTON : 0) : TDCBF_OK_BUTTON;
    if (FAILED(TaskDialogIndirect(&c, &pressed, NULL, NULL)))
        pressed = MessageBoxW(NULL, body, S->title, MB_OKCANCEL) == IDOK ? (btns ? btns[0].nButtonID : IDOK) : IDCANCEL;
    return pressed;
}

static void fail(const WCHAR *what)
{
    WCHAR msg[512]; DWORD e = GetLastError();
    wsprintfW(msg, L"%s\n\nError %lu", what, e);
    if (g_silent) return;
    dialog(S->failed, msg, NULL, 0, FALSE, TD_ERROR_ICON);
}

/* signal the running instance to stop (restores the taskbar) and wait until it is gone */
static void stop_running(void)
{
    HANDLE e = OpenEventW(EVENT_MODIFY_STATE, FALSE, TBC_STOP_EVENT), m;
    int i;
    if (e) { SetEvent(e); CloseHandle(e); }
    for (i = 0; i < 60; i++) {
        m = OpenMutexW(SYNCHRONIZE, FALSE, TBC_MUTEX);
        if (!m) break;
        CloseHandle(m);
        Sleep(100);
    }
    wait_session_end(10000);      /* the hook inside explorer must be completely finished */
    Sleep(500);
}

static BOOL write_resource(int id, const WCHAR *path)
{
    HRSRC r = FindResourceW(NULL, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA);
    HGLOBAL g = r ? LoadResource(NULL, r) : NULL;
    const void *p = g ? LockResource(g) : NULL;
    DWORD n = r ? SizeofResource(NULL, r) : 0, w = 0;
    HANDLE f;
    if (!p || !n) return FALSE;
    f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    WriteFile(f, p, n, &w, NULL);
    CloseHandle(f);
    return w == n;
}

static void delete_hooks(void)       /* old hook DLLs: locked ones stay until explorer restarts */
{
    WCHAR pat[MAX_PATH], p[MAX_PATH]; WIN32_FIND_DATAW fd; HANDLE h;
    path_join(pat, g_dir, L"TaskbarClearHook*.dll");
    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do { path_join(p, g_dir, fd.cFileName); DeleteFileW(p); } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static void reg_str(HKEY k, const WCHAR *name, const WCHAR *val)
{
    RegSetValueExW(k, name, 0, REG_SZ, (const BYTE *)val, (DWORD)(lstrlenW(val) + 1) * sizeof(WCHAR));
}

static void reg_dword(HKEY k, const WCHAR *name, DWORD v)
{
    RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE *)&v, sizeof v);
}

static BOOL same_path(const WCHAR *a, const WCHAR *b) { return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_EQUAL; }

/* ---------- install / uninstall ---------- */
static BOOL do_install(void)
{
    WCHAR dll[MAX_PATH], name[64], buf[MAX_PATH + 32], parent[MAX_PATH]; SYSTEMTIME t; HKEY k; STARTUPINFOW si;
    PROCESS_INFORMATION pi; int n;

    stop_running();
    lstrcpyW(parent, g_dir);
    for (n = lstrlenW(parent); n && parent[n - 1] != L'\\'; n--) {}
    parent[n ? n - 1 : 0] = 0;
    CreateDirectoryW(parent, NULL);                       /* %LOCALAPPDATA%\Programs */
    if (!CreateDirectoryW(g_dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) { fail(g_dir); return FALSE; }

    delete_hooks();
    GetLocalTime(&t);
    wsprintfW(name, L"TaskbarClearHook-%04u%02u%02u%02u%02u%02u.dll", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    path_join(dll, g_dir, name);
    if (!write_resource(IDR_HOOK, dll)) { fail(dll); return FALSE; }
    if (!write_resource(IDR_APP, g_exe)) { fail(g_exe); return FALSE; }
    if (!same_path(g_self, g_uninst) && !CopyFileW(g_self, g_uninst, FALSE)) { fail(g_uninst); return FALSE; }

    /* cancel a cleanup left by an earlier uninstall, or it would delete this install at sign-in */
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, RUNONCE_KEY, 0, KEY_SET_VALUE, &k)) {
        RegDeleteValueW(k, L"TaskbarClearCleanup"); RegCloseKey(k);
    }
    /* autostart */
    if (!RegCreateKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL)) {
        wsprintfW(buf, L"\"%s\"", g_exe); reg_str(k, APP_NAME, buf); RegCloseKey(k);
    }
    /* Settings > Apps entry */
    if (!RegCreateKeyExW(HKEY_CURRENT_USER, UNINST_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL)) {
        reg_str(k, L"DisplayName", APP_NAME);
        reg_str(k, L"DisplayVersion", VERSION_W);
        reg_str(k, L"Publisher", L"Thiscesarr");
        reg_str(k, L"URLInfoAbout", REPO_URL);
        reg_str(k, L"HelpLink", REPO_URL);
        reg_str(k, L"InstallLocation", g_dir);
        wsprintfW(buf, L"%s,0", g_exe); reg_str(k, L"DisplayIcon", buf);
        wsprintfW(buf, L"\"%s\" --uninstall", g_uninst); reg_str(k, L"UninstallString", buf);
        wsprintfW(buf, L"\"%s\" --uninstall --silent", g_uninst); reg_str(k, L"QuietUninstallString", buf);
        reg_dword(k, L"NoModify", 1); reg_dword(k, L"NoRepair", 1);
        reg_dword(k, L"EstimatedSize", 100);              /* KB */
        RegCloseKey(k);
    }
    /* start it (it hands off to a background copy and exits at once) */
    memset(&si, 0, sizeof si); si.cb = sizeof si; si.dwFlags = STARTF_FORCEOFFFEEDBACK;
    wsprintfW(buf, L"\"%s\"", g_exe);
    if (!CreateProcessW(g_exe, buf, NULL, NULL, FALSE, 0, NULL, g_dir, &si, &pi)) { fail(g_exe); return FALSE; }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return TRUE;
}

static void do_uninstall(void)
{
    WCHAR p[MAX_PATH], cmd[MAX_PATH + 64]; HKEY k; BOOL leftovers = FALSE;
    stop_running();
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE, &k)) { RegDeleteValueW(k, APP_NAME); RegCloseKey(k); }
    RegDeleteKeyW(HKEY_CURRENT_USER, UNINST_KEY);
    delete_hooks();
    if (!DeleteFileW(g_exe) && GetLastError() != ERROR_FILE_NOT_FOUND) leftovers = TRUE;
    path_join(p, g_dir, L"TaskbarClearHook*.dll");
    { WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(p, &fd); if (h != INVALID_HANDLE_VALUE) { leftovers = TRUE; FindClose(h); } }
    if (same_path(g_self, g_uninst)) leftovers = TRUE; else DeleteFileW(g_uninst);
    if (!leftovers) RemoveDirectoryW(g_dir);
    if (GetFileAttributesW(g_dir) != INVALID_FILE_ATTRIBUTES &&
        !RegCreateKeyExW(HKEY_CURRENT_USER, RUNONCE_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL)) {
        /* explorer releases the hook DLL at sign-out: finish the cleanup at next sign-in */
        wsprintfW(cmd, L"cmd.exe /c rmdir /s /q \"%s\"", g_dir);
        reg_str(k, L"TaskbarClearCleanup", cmd);
        RegCloseKey(k);
    }
}

void WINAPI start(void)
{
    const WCHAR *cl = GetCommandLineW();
    WCHAR lad[MAX_PATH]; BOOL installed;
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    if (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_PORTUGUESE) S = &PT;
    g_silent = has_arg(cl, L"--silent") || has_arg(cl, L"/S");
    g_icon = (HICON)LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 32, 32, 0);
    GetModuleFileNameW(NULL, g_self, MAX_PATH);
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", lad, MAX_PATH)) ExitProcess(1);
    path_join(g_dir, lad, L"Programs\\TaskbarClear");
    path_join(g_exe, g_dir, L"TaskbarClear.exe");
    path_join(g_uninst, g_dir, L"Uninstall.exe");
    installed = GetFileAttributesW(g_exe) != INVALID_FILE_ATTRIBUTES;

    if (has_arg(cl, L"--uninstall")) {
        TASKDIALOG_BUTTON b[1] = { { BTN_UNINSTALL, S->btnUninstall } };
        if (dialog(S->uninstallHead, S->uninstallBody, b, 1, TRUE, NULL) != BTN_UNINSTALL) ExitProcess(1);
        do_uninstall();
        dialog(S->doneUninstall, S->doneUninstallBody, NULL, 0, FALSE, TD_INFORMATION_ICON);
        ExitProcess(0);
    } else {
        TASKDIALOG_BUTTON b[2] = { { BTN_INSTALL, installed ? S->btnUpdate : S->btnInstall },
                                   { BTN_UNINSTALL, S->btnUninstall } };
        int r = dialog(installed ? S->updateHead : S->installHead, S->body, b, installed ? 2 : 1, TRUE, NULL);
        if (r == BTN_UNINSTALL) {
            do_uninstall();
            dialog(S->doneUninstall, S->doneUninstallBody, NULL, 0, FALSE, TD_INFORMATION_ICON);
            ExitProcess(0);
        }
        if (r != BTN_INSTALL) ExitProcess(1);
        if (!do_install()) ExitProcess(2);
        dialog(S->doneInstall, S->doneInstallBody, NULL, 0, FALSE, NULL);
        ExitProcess(0);
    }
}
