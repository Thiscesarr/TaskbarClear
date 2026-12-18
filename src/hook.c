/* TaskbarClear - hook.c  (TaskbarClearHook.dll)
 *
 * Loaded into explorer.exe through the documented XAML Diagnostics API
 * (InitializeXamlDiagnosticsEx). It watches the taskbar's XAML tree for the
 * "BackgroundFill" / "BackgroundStroke" rectangles of Taskbar.TaskbarBackground
 * and sets their opacity to 0 while no window is maximized or fullscreen on
 * that taskbar's monitor, restoring the original value otherwise.
 *
 * Window state is tracked with out-of-context WinEvent hooks on one small
 * thread; no polling. Built without the C runtime.
 */
#define COBJMACROS
#define CINTERFACE
#include "common.h"
#include <ole2.h>
#include <ocidl.h>
#include <inspectable.h>
#include <dxgi1_2.h>
#include <initguid.h>
#include <xamlom.h>
#include <dwmapi.h>
#include <stdarg.h>
#include <shellapi.h>

#ifndef TBC_LOG
#define TBC_LOG 0
#endif

#define WM_TBC_APPLY    (WM_APP + 1)
#define WM_TBC_SHUTDOWN (WM_APP + 2)
#define WM_TBC_REEVAL   (WM_APP + 3)
#define EVAL_TIMER      1
#define EVAL_DELAY_MS   15
#define MAX_TARGETS     32
#define MAX_UI_THREADS  8
#define MAX_COVER       32
#define F_TBBG          1u   /* element is inside Taskbar.TaskbarBackground */
#define THEME_TIMER     2
#define THEME_FIRST_MS  250      /* sample the background shortly after going transparent */
#define THEME_EVERY_MS  15000    /* re-sample while transparent (animated / slideshow wallpapers) */
#define KIND_RECT       0        /* BackgroundFill / BackgroundStroke: opacity */
#define KIND_FRAME      1        /* Taskbar.TaskbarFrame: RequestedTheme (text/icon colour) */
#define THEME_LIGHT     1        /* ElementTheme values */
#define THEME_DARK      2
#define WM_TBC_TRAY     (WM_APP + 4)
#define TRAY_TIMER      3
#define ID_PAUSE        1
#define ID_AUTOSTART    2
#define ID_EXIT         3

/* ---------- interfaces not in the mingw headers (layout from Windows.UI.Xaml.winmd) ---------- */
static const IID MY_IID_IUnknown       = { 0x00000000, 0x0000, 0x0000, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const IID MY_IID_IClassFactory  = { 0x00000001, 0x0000, 0x0000, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const IID MY_IID_IObjectWithSite = { 0xfc4801a3, 0x2ba9, 0x11cf, { 0xa2, 0x29, 0x00, 0xaa, 0x00, 0x3d, 0x73, 0x52 } };
static const IID IID_UIElement         = { 0x676d0be9, 0xb65c, 0x41c6, { 0xba, 0x40, 0x58, 0xcf, 0x87, 0xf2, 0x01, 0xc1 } };
static const IID IID_XamlSourceNative  = { 0x3cbcf1bf, 0x2f76, 0x4e9c, { 0x96, 0xab, 0xe8, 0x4b, 0x37, 0x97, 0x25, 0x54 } };

typedef struct UIElem UIElem;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(UIElem *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(UIElem *);
    ULONG   (STDMETHODCALLTYPE *Release)(UIElem *);
    void *GetIids, *GetRuntimeClassName, *GetTrustLevel;
    void *get_DesiredSize, *get_AllowDrop, *put_AllowDrop;
    HRESULT (STDMETHODCALLTYPE *get_Opacity)(UIElem *, DOUBLE *);
    HRESULT (STDMETHODCALLTYPE *put_Opacity)(UIElem *, DOUBLE);
} UIElemVtbl;
struct UIElem { const UIElemVtbl *lpVtbl; };

typedef struct XSNative XSNative;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(XSNative *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(XSNative *);
    ULONG   (STDMETHODCALLTYPE *Release)(XSNative *);
    HRESULT (STDMETHODCALLTYPE *AttachToWindow)(XSNative *, HWND);
    HRESULT (STDMETHODCALLTYPE *get_WindowHandle)(XSNative *, HWND *);
} XSNativeVtbl;
struct XSNative { const XSNativeVtbl *lpVtbl; };

static const IID IID_FrameworkElement2 = { 0xf19104be, 0x422a, 0x4904, { 0xa5, 0x2f, 0xee, 0x72, 0x01, 0x04, 0x29, 0xe5 } };
typedef struct FE2 FE2;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(FE2 *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(FE2 *);
    ULONG   (STDMETHODCALLTYPE *Release)(FE2 *);
    void *GetIids, *GetRuntimeClassName, *GetTrustLevel;
    HRESULT (STDMETHODCALLTYPE *get_RequestedTheme)(FE2 *, int *);
    HRESULT (STDMETHODCALLTYPE *put_RequestedTheme)(FE2 *, int);
} FE2Vtbl;
struct FE2 { const FE2Vtbl *lpVtbl; };

/* ---------- state ---------- */
typedef struct {
    InstanceHandle h, root;
    IUnknown *obj;    /* UIElem* (KIND_RECT) or FE2* (KIND_FRAME) */
    DOUBLE orig;      /* RECT: original opacity */
    int origTheme;    /* FRAME: original RequestedTheme */
    HWND tb;          /* Shell_TrayWnd / Shell_SecondaryTrayWnd hosting it */
    DWORD tid;        /* XAML UI thread that owns the element */
    BYTE kind;
    BYTE want;        /* RECT: 1 = transparent. FRAME: theme to force, 0 = original */
    BYTE applied;     /* same meaning, state currently on the element */
    BYTE clear;       /* FRAME: taskbar is currently transparent (watcher's view) */
    BYTE lastTheme;   /* FRAME: theme picked from the last background sample, 0 = unknown */
} Target;

typedef struct { DWORD tid; HWND wnd; } UiWnd;
typedef struct { HWND w; HMONITOR m; } Cover;
typedef struct { InstanceHandle key, root; UINT32 flags, used; } Node;

static HINSTANCE g_hinst;
static volatile LONG g_active;      /* a watcher session exists */
static volatile LONG g_running;     /* callbacks should do work */
static IXamlDiagnostics *g_diag;
static IVisualTreeService *g_vts;
static HANDLE g_stop;
static HWND g_watch, g_desktop;
static BOOL g_evalPending;
static BOOL g_paused;                      /* tray: show the normal taskbar for now */
static HWND g_tray;                         /* hidden top-level window owning the tray icon */
static HICON g_trayIcon;
static UINT g_msgTaskbarCreated;

static SRWLOCK g_lock = SRWLOCK_INIT;      /* targets + ui windows */
static Target g_t[MAX_TARGETS]; static int g_nt;
static UiWnd g_ui[MAX_UI_THREADS]; static int g_nui;

static SRWLOCK g_mapLock = SRWLOCK_INIT;   /* element -> root map */
static Node *g_map; static UINT32 g_cap, g_cnt;

static Cover g_cov[MAX_COVER]; static int g_ncov;   /* watcher thread only */
static HWINEVENTHOOK g_hooks[5];

/* ---------- optional debug log ---------- */
#if TBC_LOG
static HANDLE g_log = INVALID_HANDLE_VALUE;
static void LOG(const char *fmt, ...)
{
    char buf[1100]; va_list ap; int n; DWORD w;
    if (g_log == INVALID_HANDLE_VALUE) {
        WCHAR p[MAX_PATH]; DWORD k = GetModuleFileNameW(g_hinst, p, MAX_PATH);
        while (k && p[k - 1] != L'\\') k--;
        lstrcpyW(p + k, L"TaskbarClear.log");
        g_log = CreateFileW(p, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
        if (g_log == INVALID_HANDLE_VALUE) return;
    }
    n = wsprintfA(buf, "%lu [%lu] ", GetTickCount(), GetCurrentThreadId());
    va_start(ap, fmt); n += wvsprintfA(buf + n, fmt, ap); va_end(ap);
    buf[n++] = '\r'; buf[n++] = '\n';
    WriteFile(g_log, buf, n, &w, NULL);
}
#define HI(x) ((DWORD)((x) >> 32))
#define LO(x) ((DWORD)(x))
#else
#define LOG(...) ((void)0)
#endif

/* ---------- element -> (root, flags) hash map, linear probing ---------- */
static UINT32 hsh(InstanceHandle k)
{
    k ^= k >> 33; k *= 0xff51afd7ed558ccdULL; k ^= k >> 33;
    return (UINT32)k;
}

static Node *map_find(InstanceHandle k)
{
    UINT32 m, i;
    if (!g_cap) return NULL;
    m = g_cap - 1; i = hsh(k) & m;
    while (g_map[i].used) {
        if (g_map[i].key == k) return &g_map[i];
        i = (i + 1) & m;
    }
    return NULL;
}

static BOOL map_grow(void)
{
    UINT32 ncap = g_cap ? g_cap * 2 : 1024, j;
    Node *n = (Node *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, ncap * sizeof(Node));
    if (!n) return FALSE;
    for (j = 0; j < g_cap; j++) {
        if (g_map[j].used) {
            UINT32 i = hsh(g_map[j].key) & (ncap - 1);
            while (n[i].used) i = (i + 1) & (ncap - 1);
            n[i] = g_map[j];
        }
    }
    if (g_map) HeapFree(GetProcessHeap(), 0, g_map);
    g_map = n; g_cap = ncap;
    return TRUE;
}

static void map_put(InstanceHandle k, InstanceHandle root, UINT32 flags)
{
    UINT32 m, i;
    if ((g_cnt + 1) * 4 > g_cap * 3 && !map_grow()) return;
    m = g_cap - 1; i = hsh(k) & m;
    while (g_map[i].used && g_map[i].key != k) i = (i + 1) & m;
    if (!g_map[i].used) { g_map[i].used = 1; g_map[i].key = k; g_cnt++; }
    g_map[i].root = root; g_map[i].flags = flags;
}

static void map_del(InstanceHandle k)
{
    UINT32 m, i, j, h;
    if (!g_cap) return;
    m = g_cap - 1; i = hsh(k) & m;
    while (g_map[i].used && g_map[i].key != k) i = (i + 1) & m;
    if (!g_map[i].used) return;
    for (j = i;;) {                      /* backward-shift deletion */
        j = (j + 1) & m;
        if (!g_map[j].used) break;
        h = hsh(g_map[j].key) & m;
        if (i <= j ? (i < h && h <= j) : (i < h || h <= j)) continue;
        g_map[i] = g_map[j]; i = j;
    }
    g_map[i].used = 0; g_cnt--;
}

static void map_free(void)
{
    AcquireSRWLockExclusive(&g_mapLock);
    if (g_map) HeapFree(GetProcessHeap(), 0, g_map);
    g_map = NULL; g_cap = g_cnt = 0;
    ReleaseSRWLockExclusive(&g_mapLock);
}

/* ---------- XAML helpers (UI thread) ---------- */
static HWND root_to_taskbar(InstanceHandle root)
{
    IInspectable *insp = NULL; XSNative *nat = NULL; HWND w = NULL;
    if (!root || !g_diag) return NULL;
    if (FAILED(IXamlDiagnostics_GetIInspectableFromHandle(g_diag, root, &insp)) || !insp) return NULL;
    IInspectable_QueryInterface(insp, &IID_XamlSourceNative, (void **)&nat);
    IInspectable_Release(insp);
    if (!nat) return NULL;
    nat->lpVtbl->get_WindowHandle(nat, &w);
    nat->lpVtbl->Release(nat);
    return w ? GetAncestor(w, GA_ROOT) : NULL;
}

static LRESULT CALLBACK ui_proc(HWND, UINT, WPARAM, LPARAM);

static HWND ui_window_for_this_thread(void)   /* caller holds g_lock */
{
    DWORD tid = GetCurrentThreadId(); int i; HWND w;
    WNDCLASSW wc;
    for (i = 0; i < g_nui; i++)
        if (g_ui[i].tid == tid) return g_ui[i].wnd;
    if (g_nui == MAX_UI_THREADS) return NULL;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = ui_proc; wc.hInstance = g_hinst; wc.lpszClassName = L"TaskbarClear.Ui";
    RegisterClassW(&wc);
    w = CreateWindowExW(0, wc.lpszClassName, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, g_hinst, NULL);
    if (w) { g_ui[g_nui].tid = tid; g_ui[g_nui].wnd = w; g_nui++; }
    return w;
}

static void target_add(InstanceHandle h, InstanceHandle root, BYTE kind)
{
    IInspectable *insp = NULL; IUnknown *obj = NULL; DOUBLE orig = 1.0; int theme = 0; HWND tb; int i;
    if (FAILED(IXamlDiagnostics_GetIInspectableFromHandle(g_diag, h, &insp)) || !insp) return;
    IInspectable_QueryInterface(insp, kind == KIND_RECT ? &IID_UIElement : &IID_FrameworkElement2, (void **)&obj);
    IInspectable_Release(insp);
    if (!obj) return;
    if (kind == KIND_RECT) {
        ((UIElem *)obj)->lpVtbl->get_Opacity((UIElem *)obj, &orig);
        if (orig < 0.01) orig = 1.0;          /* left at 0 by an earlier session */
    } else {
        ((FE2 *)obj)->lpVtbl->get_RequestedTheme((FE2 *)obj, &theme);
    }
    tb = root_to_taskbar(root);

    AcquireSRWLockExclusive(&g_lock);
    for (i = 0; i < g_nt && g_t[i].h != h; i++) {}
    if (i == g_nt && g_nt < MAX_TARGETS && ui_window_for_this_thread()) {
        Target *t = &g_t[g_nt++];
        memset(t, 0, sizeof *t);
        t->h = h; t->root = root; t->obj = obj; t->kind = kind; t->orig = orig; t->origTheme = theme;
        t->tb = tb; t->tid = GetCurrentThreadId();
        obj = NULL;
    }
    ReleaseSRWLockExclusive(&g_lock);
    if (obj) IUnknown_Release(obj);
#if TBC_LOG
    LOG("target add kind=%u h=%08lx%08lx taskbar=%p theme=%d", kind, HI(h), LO(h), tb, theme);
#endif
    if (g_watch) PostMessageW(g_watch, WM_TBC_REEVAL, 0, 0);
}

static void target_remove(InstanceHandle h)
{
    IUnknown *obj = NULL; int i;
    AcquireSRWLockExclusive(&g_lock);
    for (i = 0; i < g_nt; i++) {
        if (g_t[i].h == h) { obj = g_t[i].obj; g_t[i] = g_t[--g_nt]; break; }
    }
    ReleaseSRWLockExclusive(&g_lock);
    if (obj) { IUnknown_Release(obj); LOG("target removed"); }
}

/* Apply wanted state to this UI thread's targets. COM calls happen outside the lock. */
static void ui_apply(BOOL shutdown)
{
    struct { IUnknown *obj; BYTE kind; DOUBLE v; int theme; BOOL rel, verify; } todo[MAX_TARGETS];
    InstanceHandle unresolved[MAX_TARGETS];
    int n = 0, nu = 0, i, j; DWORD tid = GetCurrentThreadId(); BOOL resolved = FALSE;

    if (!shutdown) {                          /* late taskbar-window resolution */
        AcquireSRWLockShared(&g_lock);
        for (i = 0; i < g_nt; i++)
            if (g_t[i].tid == tid && !g_t[i].tb) unresolved[nu++] = g_t[i].root;
        ReleaseSRWLockShared(&g_lock);
        for (j = 0; j < nu; j++) {
            HWND tb = root_to_taskbar(unresolved[j]);
            if (!tb) continue;
            AcquireSRWLockExclusive(&g_lock);
            for (i = 0; i < g_nt; i++)
                if (g_t[i].root == unresolved[j] && !g_t[i].tb) { g_t[i].tb = tb; resolved = TRUE; }
            ReleaseSRWLockExclusive(&g_lock);
        }
    }

    AcquireSRWLockExclusive(&g_lock);
    for (i = 0; i < g_nt;) {
        Target *t = &g_t[i];
        BYTE want = shutdown ? 0 : t->want;
        if (t->tid != tid) { i++; continue; }
        /* Forced states are also re-checked on the element itself: explorer sets the taskbar's
         * RequestedTheme on its own (sign-in, theme or colour change, resume), and that would
         * silently undo ours while t->applied still says it is in place. */
        if (want != t->applied || shutdown || want) {
            todo[n].obj = t->obj; todo[n].kind = t->kind; todo[n].rel = shutdown;
            todo[n].v = want ? 0.0 : t->orig;
            todo[n].theme = want ? want : t->origTheme;
            todo[n].verify = !shutdown && want == t->applied;
            n++;
            t->applied = want;
        }
        if (shutdown) g_t[i] = g_t[--g_nt]; else i++;
    }
    ReleaseSRWLockExclusive(&g_lock);

    for (i = 0; i < n; i++) {
        if (todo[i].kind == KIND_RECT) {
            UIElem *e = (UIElem *)todo[i].obj; DOUBLE cur = -1.0;
            if (todo[i].verify) { e->lpVtbl->get_Opacity(e, &cur); if (cur == todo[i].v) continue; }
            e->lpVtbl->put_Opacity(e, todo[i].v);
        } else {
            FE2 *f = (FE2 *)todo[i].obj; int cur = -1;
            if (todo[i].verify) { f->lpVtbl->get_RequestedTheme(f, &cur); if (cur == todo[i].theme) continue; }
            f->lpVtbl->put_RequestedTheme(f, todo[i].theme);
        }
#if TBC_LOG
        if (todo[i].verify) LOG("re-applied kind=%u: explorer had changed it", todo[i].kind);
#endif
        if (todo[i].rel) IUnknown_Release(todo[i].obj);
    }
#if TBC_LOG
    if (n) LOG("applied %d change(s)%s", n, shutdown ? " (restore)" : "");
#endif
    if (resolved && g_watch) PostMessageW(g_watch, WM_TBC_REEVAL, 0, 0);
}

static LRESULT CALLBACK ui_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == WM_TBC_APPLY) { ui_apply(FALSE); return 0; }
    if (m == WM_TBC_SHUTDOWN) { ui_apply(TRUE); DestroyWindow(w); return 0; }
    return DefWindowProcW(w, m, wp, lp);
}

/* ---------- visual tree callback ---------- */
static HRESULT STDMETHODCALLTYPE cb_qi(IVisualTreeServiceCallback2 *This, REFIID riid, void **ppv)
{
    if (guid_eq(riid, &MY_IID_IUnknown) || guid_eq(riid, &IID_IVisualTreeServiceCallback) ||
        guid_eq(riid, &IID_IVisualTreeServiceCallback2)) { *ppv = This; return S_OK; }
    *ppv = NULL; return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE cb_addref(IVisualTreeServiceCallback2 *This) { (void)This; return 2; }
static ULONG STDMETHODCALLTYPE cb_release(IVisualTreeServiceCallback2 *This) { (void)This; return 1; }

static HRESULT STDMETHODCALLTYPE cb_change(IVisualTreeServiceCallback2 *This, ParentChildRelation rel,
                                           VisualElement el, VisualMutationType mt)
{
    (void)This;
    if (!g_running) return S_OK;
    if (mt == Add) {
        InstanceHandle root = el.Handle; UINT32 flags = 0; Node *p;
        AcquireSRWLockExclusive(&g_mapLock);
        if (rel.Parent) {
            p = map_find(rel.Parent);
            if (p) { root = p->root; flags = p->flags; } else root = 0;
        }
        /* the taskbar's own background (not HoverFlyoutBackgroundControl etc.) */
        if (wcs_eq(el.Name, L"BackgroundControl") && wcs_eq(el.Type, L"Taskbar.TaskbarBackground")) flags |= F_TBBG;
        map_put(el.Handle, root, flags);
        ReleaseSRWLockExclusive(&g_mapLock);
#if TBC_LOG >= 2
        LOG("ADD h=%08lx%08lx p=%08lx%08lx r=%08lx%08lx f=%u type=%ls name=%ls", HI(el.Handle), LO(el.Handle),
            HI(rel.Parent), LO(rel.Parent), HI(root), LO(root), flags, el.Type ? el.Type : L"", el.Name ? el.Name : L"");
#endif
        if ((flags & F_TBBG) && (wcs_eq(el.Name, L"BackgroundFill") || wcs_eq(el.Name, L"BackgroundStroke")))
            target_add(el.Handle, root, KIND_RECT);
        else if (wcs_eq(el.Type, L"Taskbar.TaskbarFrame"))
            target_add(el.Handle, root, KIND_FRAME);
    } else {
        AcquireSRWLockExclusive(&g_mapLock);
        map_del(el.Handle);
        ReleaseSRWLockExclusive(&g_mapLock);
        target_remove(el.Handle);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE cb_state(IVisualTreeServiceCallback2 *This, InstanceHandle h,
                                          VisualElementState s, LPCWSTR ctx)
{
    (void)This; (void)h; (void)s; (void)ctx; return S_OK;
}

static IVisualTreeServiceCallback2Vtbl g_cbVtbl = { cb_qi, cb_addref, cb_release, cb_change, cb_state };
static IVisualTreeServiceCallback2 g_cb = { &g_cbVtbl };

/* ---------- window state evaluation (watcher thread) ---------- */
static BOOL fills_monitor(HWND h, HMONITOR *pm)
{
    RECT r; MONITORINFO mi; HMONITOR m;
    if (!GetWindowRect(h, &r)) return FALSE;
    m = MonitorFromRect(&r, MONITOR_DEFAULTTONULL);
    if (!m) return FALSE;
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(m, &mi)) return FALSE;
    if (r.left > mi.rcMonitor.left || r.top > mi.rcMonitor.top ||
        r.right < mi.rcMonitor.right || r.bottom < mi.rcMonitor.bottom) return FALSE;
    *pm = m;
    return TRUE;
}

/* Cheap test used from event callbacks: maximized or fullscreen-sized, by style only. */
static BOOL quick_cover(HWND h, HMONITOR *pm)
{
    LONG ex = GetWindowLongW(h, GWL_EXSTYLE);
    if (ex & WS_EX_TOOLWINDOW) return FALSE;
    if (IsZoomed(h)) { *pm = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST); return TRUE; }
    if (ex & (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE)) return FALSE;
    return fills_monitor(h, pm);
}

static BOOL excluded_class(HWND h)
{
    static const WCHAR *const names[] = {
        L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
        L"XamlExplorerHostIslandWindow", L"Windows.UI.Core.CoreWindow",
        L"ForegroundStaging", L"MultitaskingViewFrame", L"TopLevelWindowForOverflowXamlIsland",
    };
    WCHAR cls[64]; unsigned i;
    if (!GetClassNameW(h, cls, 64)) return TRUE;
    for (i = 0; i < sizeof names / sizeof names[0]; i++)
        if (wcs_eq(cls, names[i])) return TRUE;
    return FALSE;
}

static BOOL CALLBACK enum_cb(HWND h, LPARAM lp)
{
    HMONITOR m = NULL; DWORD cloaked = 0;
    (void)lp;
    if (g_ncov == MAX_COVER) return FALSE;
    if (!IsWindowVisible(h) || IsIconic(h)) return TRUE;
    if (!quick_cover(h, &m) || !m) return TRUE;
    if (!IsZoomed(h) && excluded_class(h)) return TRUE;
#ifdef TBC_TEST   /* test builds only react to a window titled TBC-TEST */
    { WCHAR t[16]; GetWindowTextW(h, t, 16); if (!wcs_eq(t, L"TBC-TEST")) return TRUE; }
#endif
    if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked) return TRUE;
    g_cov[g_ncov].w = h; g_cov[g_ncov].m = m; g_ncov++;
    return TRUE;
}

static void queue_post(HWND *post, int *np, DWORD tid)   /* caller holds g_lock */
{
    int j, k;
    for (j = 0; j < g_nui; j++) {
        if (g_ui[j].tid != tid) continue;
        for (k = 0; k < *np && post[k] != g_ui[j].wnd; k++) {}
        if (k == *np) post[(*np)++] = g_ui[j].wnd;
    }
}

static void evaluate(void)
{
    HWND post[MAX_UI_THREADS]; int np = 0, i, j, k; BOOL anyClear = FALSE;
    g_ncov = 0;
    EnumWindows(enum_cb, 0);

    AcquireSRWLockExclusive(&g_lock);
    for (i = 0; i < g_nt; i++) {
        Target *t = &g_t[i]; BYTE clear;
        if (t->tb && IsWindow(t->tb)) {
            HMONITOR m = MonitorFromWindow(t->tb, MONITOR_DEFAULTTONEAREST);
            clear = 1;
            for (j = 0; j < g_ncov; j++) if (g_cov[j].m == m) { clear = 0; break; }
        } else {
            clear = g_ncov == 0;
        }
        if (g_paused) clear = 0;
        if (clear) anyClear = TRUE;
        if (t->kind == KIND_RECT) t->want = clear;
        else { t->clear = clear; t->want = clear ? t->lastTheme : 0; }  /* reuse last sampled theme at once */
        if (t->want != t->applied) queue_post(post, &np, t->tid);
    }
    ReleaseSRWLockExclusive(&g_lock);
    for (k = 0; k < np; k++) PostMessageW(post[k], WM_TBC_APPLY, 0, 0);
    if (anyClear) SetTimer(g_watch, THEME_TIMER, THEME_FIRST_MS, NULL);
    else KillTimer(g_watch, THEME_TIMER);
#if TBC_LOG
    LOG("eval: %d covering window(s), %d target(s), %d post(s)", g_ncov, g_nt, np);
#endif
}

/* Average luminance (0-255) of the top rows of a taskbar, i.e. of the wallpaper/windows
 * seen through it. The rows above the icons are sampled so the text never feeds back. */
static int sample_luma(HWND tb)
{
    RECT r; HDC scr, mem; HBITMAP bmp; HGDIOBJ old; BITMAPINFO bi; DWORD *px = NULL; int w, i, sum = 0;
    if (!GetWindowRect(tb, &r) || (w = r.right - r.left) < 16 || r.bottom - r.top < 8) return -1;
    scr = GetDC(NULL);
    if (!scr) return -1;
    mem = CreateCompatibleDC(scr);
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = 64; bi.bmiHeader.biHeight = -1;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    bmp = mem ? CreateDIBSection(mem, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0) : NULL;
    if (!bmp || !px) { if (mem) DeleteDC(mem); ReleaseDC(NULL, scr); return -1; }
    old = SelectObject(mem, bmp);
    SetStretchBltMode(mem, HALFTONE); SetBrushOrgEx(mem, 0, 0, NULL);
    StretchBlt(mem, 0, 0, 64, 1, scr, r.left, r.top + 1, w, 3, SRCCOPY);
    GdiFlush();
    for (i = 0; i < 64; i++) {
        DWORD c = px[i];
        sum += (54 * ((c >> 16) & 255) + 183 * ((c >> 8) & 255) + 19 * (c & 255)) >> 8;
    }
    SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem); ReleaseDC(NULL, scr);
    return sum / 64;
}

static BYTE pick_theme(int luma, BYTE last)       /* with hysteresis to avoid flicker */
{
    if (luma < 0) return last ? last : THEME_DARK;
    if (last == THEME_DARK) return luma > 150 ? THEME_LIGHT : THEME_DARK;
    if (last == THEME_LIGHT) return luma < 105 ? THEME_DARK : THEME_LIGHT;
    return luma < 128 ? THEME_DARK : THEME_LIGHT;
}

static void theme_tick(void)
{
    HWND tbs[MAX_TARGETS], post[MAX_UI_THREADS]; int luma[MAX_TARGETS];
    int ntb = 0, np = 0, i, j, k; BOOL anyClear = FALSE, notReady = FALSE;

    AcquireSRWLockShared(&g_lock);
    for (i = 0; i < g_nt; i++) {
        Target *t = &g_t[i]; BOOL ready = TRUE;
        if (t->kind != KIND_FRAME || !t->clear || !t->tb) continue;
        anyClear = TRUE;
        for (j = 0; j < g_nt; j++)                 /* background must already be invisible */
            if (g_t[j].kind == KIND_RECT && g_t[j].tb == t->tb && !g_t[j].applied) ready = FALSE;
        if (!ready) { notReady = TRUE; continue; }
        for (k = 0; k < ntb && tbs[k] != t->tb; k++) {}
        if (k == ntb) tbs[ntb++] = t->tb;
    }
    ReleaseSRWLockShared(&g_lock);

    for (k = 0; k < ntb; k++) luma[k] = sample_luma(tbs[k]);

    AcquireSRWLockExclusive(&g_lock);
    for (i = 0; i < g_nt; i++) {
        Target *t = &g_t[i];
        if (t->kind != KIND_FRAME || !t->clear) continue;
        for (k = 0; k < ntb && tbs[k] != t->tb; k++) {}
        if (k == ntb) continue;
        t->lastTheme = pick_theme(luma[k], t->lastTheme);
        t->want = t->lastTheme;
#if TBC_LOG
        LOG("sample taskbar=%p luma=%d -> theme %u", t->tb, luma[k], t->lastTheme);
#endif
        queue_post(post, &np, t->tid);            /* always: the UI thread re-checks the element */
    }
    ReleaseSRWLockExclusive(&g_lock);
    for (k = 0; k < np; k++) PostMessageW(post[k], WM_TBC_APPLY, 0, 0);
    if (anyClear) SetTimer(g_watch, THEME_TIMER, notReady ? THEME_FIRST_MS : THEME_EVERY_MS, NULL);
    else KillTimer(g_watch, THEME_TIMER);
}

static void schedule_eval(void)
{
    if (g_evalPending) return;
    g_evalPending = TRUE;
    SetTimer(g_watch, EVAL_TIMER, EVAL_DELAY_MS, NULL);
}

static int cover_index(HWND h)
{
    int i;
    for (i = 0; i < g_ncov; i++) if (g_cov[i].w == h) return i;
    return -1;
}

static void CALLBACK on_event(HWINEVENTHOOK hk, DWORD ev, HWND h, LONG obj, LONG child, DWORD tid, DWORD time)
{
    int idx; HMONITOR m = NULL;
    (void)hk; (void)tid; (void)time;
    if (obj != OBJID_WINDOW || child != CHILDID_SELF || !h) return;
    idx = cover_index(h);
    switch (ev) {
    case EVENT_OBJECT_DESTROY: case EVENT_OBJECT_HIDE:
    case EVENT_SYSTEM_MINIMIZESTART: case EVENT_OBJECT_CLOAKED:
        if (idx >= 0) schedule_eval();          /* a covering window went away */
        return;
    default:                                    /* SHOW, MINIMIZEEND, LOCATIONCHANGE, UNCLOAKED, FOREGROUND */
        if (GetAncestor(h, GA_PARENT) != g_desktop) return;
        if (quick_cover(h, &m)) { if (idx < 0 || g_cov[idx].m != m) schedule_eval(); }
        else if (idx >= 0) schedule_eval();
    }
}

/* ---------- tray icon (lives in explorer, so it costs almost nothing) ---------- */
#define RUN_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"

static BOOL is_pt(void) { return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_PORTUGUESE; }

static void app_exe_path(WCHAR *p)          /* TaskbarClear.exe next to this DLL */
{
    DWORD n = GetModuleFileNameW(g_hinst, p, MAX_PATH);
    while (n && p[n - 1] != L'\\') n--;
    lstrcpyW(p + n, L"TaskbarClear.exe");
}

static BOOL autostart_enabled(void)
{
    HKEY k; BOOL on = FALSE;
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_QUERY_VALUE, &k)) {
        on = RegQueryValueExW(k, L"TaskbarClear", NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
        RegCloseKey(k);
    }
    return on;
}

static void autostart_set(BOOL on)
{
    HKEY k; WCHAR exe[MAX_PATH], val[MAX_PATH + 4];
    if (RegCreateKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL)) return;
    if (on) {
        app_exe_path(exe);
        lstrcpyW(val, L"\""); lstrcatW(val, exe); lstrcatW(val, L"\"");
        RegSetValueExW(k, L"TaskbarClear", 0, REG_SZ, (const BYTE *)val, (DWORD)(lstrlenW(val) + 1) * sizeof(WCHAR));
    } else {
        RegDeleteValueW(k, L"TaskbarClear");
    }
    RegCloseKey(k);
}

static void tray_update(DWORD msg)
{
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof nid);
    nid.cbSize = sizeof nid; nid.hWnd = g_tray; nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_TBC_TRAY; nid.hIcon = g_trayIcon;
    lstrcpyW(nid.szTip, g_paused ? (is_pt() ? L"TaskbarClear (pausado)" : L"TaskbarClear (paused)") : L"TaskbarClear");
    if (!Shell_NotifyIconW(msg, &nid) && msg == NIM_ADD)
        SetTimer(g_tray, TRAY_TIMER, 2000, NULL);     /* tray not ready yet (sign-in): retry */
}

static void tray_menu(void)
{
    HMENU m = CreatePopupMenu(); POINT pt; int cmd; BOOL pt_ = is_pt();
    if (!m) return;
    AppendMenuW(m, MF_STRING | MF_GRAYED, 0, L"TaskbarClear");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING | (g_paused ? MF_CHECKED : 0), ID_PAUSE, pt_ ? L"Pausar (barra normal)" : L"Pause (normal taskbar)");
    AppendMenuW(m, MF_STRING | (autostart_enabled() ? MF_CHECKED : 0), ID_AUTOSTART, pt_ ? L"Iniciar com o Windows" : L"Start with Windows");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, ID_EXIT, pt_ ? L"Sair" : L"Exit");
    GetCursorPos(&pt);
    SetForegroundWindow(g_tray);
    cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, g_tray, NULL);
    PostMessageW(g_tray, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (cmd == ID_PAUSE) { g_paused = !g_paused; tray_update(NIM_MODIFY); schedule_eval(); }
    else if (cmd == ID_AUTOSTART) autostart_set(!autostart_enabled());
    else if (cmd == ID_EXIT && g_stop) SetEvent(g_stop);   /* also ends TaskbarClear.exe */
}

static LRESULT CALLBACK tray_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == WM_TBC_TRAY) {
        if (lp == WM_RBUTTONUP || lp == WM_LBUTTONUP) tray_menu();
        return 0;
    }
    if (m == WM_TIMER && wp == TRAY_TIMER) { KillTimer(w, TRAY_TIMER); tray_update(NIM_ADD); return 0; }
    /* explorer re-applies its own taskbar theme on these: re-assert ours shortly after */
    if (m == WM_SETTINGCHANGE || m == WM_THEMECHANGED || m == WM_SYSCOLORCHANGE || m == WM_DWMCOLORIZATIONCOLORCHANGED ||
        (m == WM_POWERBROADCAST && wp == PBT_APMRESUMEAUTOMATIC) || m == WM_DISPLAYCHANGE) {
        if (g_watch) SetTimer(g_watch, THEME_TIMER, 600, NULL);
        if (m == WM_DISPLAYCHANGE && g_watch) PostMessageW(g_watch, WM_TBC_REEVAL, 0, 0);
    }
    if (m == g_msgTaskbarCreated && m) { tray_update(NIM_ADD); return 0; }
    return DefWindowProcW(w, m, wp, lp);
}

static void tray_create(void)
{
    WNDCLASSW wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = tray_proc; wc.hInstance = g_hinst; wc.lpszClassName = L"TaskbarClear.Tray";
    RegisterClassW(&wc);
    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_tray = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"TaskbarClear", WS_POPUP, 0, 0, 0, 0, NULL, NULL, g_hinst, NULL);
    g_trayIcon = (HICON)LoadImageW(g_hinst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    if (g_tray) tray_update(NIM_ADD);
}

static void tray_destroy(void)
{
    if (g_tray) {
        NOTIFYICONDATAW nid;
        memset(&nid, 0, sizeof nid);
        nid.cbSize = sizeof nid; nid.hWnd = g_tray; nid.uID = 1;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        DestroyWindow(g_tray); g_tray = NULL;
    }
    if (g_trayIcon) { DestroyIcon(g_trayIcon); g_trayIcon = NULL; }
    g_paused = FALSE;
}

static LRESULT CALLBACK watch_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == WM_TIMER && wp == EVAL_TIMER) {
        KillTimer(w, EVAL_TIMER);
        g_evalPending = FALSE;
        evaluate();
        return 0;
    }
    if (m == WM_TIMER && wp == THEME_TIMER) { theme_tick(); return 0; }
    if (m == WM_TBC_REEVAL) { schedule_eval(); return 0; }
    return DefWindowProcW(w, m, wp, lp);
}

static DWORD WINAPI watcher_main(LPVOID unused)
{
    static const DWORD ranges[5][2] = {
        { EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND },
        { EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND },
        { EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE },
        { EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE },
        { EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED },
    };
    WNDCLASSW wc; MSG msg; HRESULT hr; int i; HWND ui[MAX_UI_THREADS]; int nui; DWORD w;
    HANDLE session;
    (void)unused;

    /* One session at a time across all loaded copies of this DLL: an update injects a new
     * copy while the old one may still be detaching from XAML diagnostics, and overlapping
     * the two crashes explorer. Wait until the previous session has completely ended. */
    session = CreateMutexW(NULL, FALSE, TBC_SESSION_MUTEX);
    w = session ? WaitForSingleObject(session, 15000) : WAIT_FAILED;
    if (w != WAIT_OBJECT_0 && w != WAIT_ABANDONED) {
        LOG("previous session still running, giving up");
        if (session) CloseHandle(session);
        IVisualTreeService_Release(g_vts); g_vts = NULL;
        IXamlDiagnostics_Release(g_diag); g_diag = NULL;
        InterlockedExchange(&g_active, 0);
        return 0;
    }

    g_stop = CreateEventW(NULL, TRUE, FALSE, TBC_STOP_EVENT);
    g_desktop = GetDesktopWindow();
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = watch_proc; wc.hInstance = g_hinst; wc.lpszClassName = L"TaskbarClear.Watch";
    RegisterClassW(&wc);
    g_watch = CreateWindowExW(0, wc.lpszClassName, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, g_hinst, NULL);

    InterlockedExchange(&g_running, 1);
    /* Must not be called on the thread that delivered SetSite (it would hang). */
    hr = IVisualTreeService_AdviseVisualTreeChange(g_vts, (IVisualTreeServiceCallback *)&g_cb);
    LOG("advise hr=%08lx", hr);

    if (SUCCEEDED(hr) && g_watch && g_stop) {
        for (i = 0; i < 5; i++)
            g_hooks[i] = SetWinEventHook(ranges[i][0], ranges[i][1], NULL, on_event, 0, 0, WINEVENT_OUTOFCONTEXT);
        schedule_eval();
        tray_create();
        for (;;) {
            DWORD r = MsgWaitForMultipleObjectsEx(1, &g_stop, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if (r == WAIT_OBJECT_0) break;
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        }
        LOG("stop requested");
        for (i = 0; i < 5; i++) if (g_hooks[i]) { UnhookWinEvent(g_hooks[i]); g_hooks[i] = NULL; }
    }

    InterlockedExchange(&g_running, 0);
    if (SUCCEEDED(hr)) IVisualTreeService_UnadviseVisualTreeChange(g_vts, (IVisualTreeServiceCallback *)&g_cb);

    /* restore the taskbar on every UI thread and drop our references */
    AcquireSRWLockShared(&g_lock);
    nui = g_nui;
    for (i = 0; i < nui; i++) ui[i] = g_ui[i].wnd;
    ReleaseSRWLockShared(&g_lock);
    for (i = 0; i < nui; i++) SendMessageTimeoutW(ui[i], WM_TBC_SHUTDOWN, 0, 0, SMTO_NORMAL, 5000, NULL);
    AcquireSRWLockExclusive(&g_lock);
    g_nui = 0;
    ReleaseSRWLockExclusive(&g_lock);

    tray_destroy();
    map_free();
    if (g_watch) { DestroyWindow(g_watch); g_watch = NULL; }
    g_evalPending = FALSE;
    IVisualTreeService_Release(g_vts); g_vts = NULL;
    IXamlDiagnostics_Release(g_diag); g_diag = NULL;
    if (g_stop) { CloseHandle(g_stop); g_stop = NULL; }
    LOG("session ended");
    InterlockedExchange(&g_active, 0);
    ReleaseMutex(session);
    CloseHandle(session);
    return 0;
}

/* ---------- TAP object (IObjectWithSite) ---------- */
static HRESULT STDMETHODCALLTYPE tap_qi(IObjectWithSite *This, REFIID riid, void **ppv)
{
    if (guid_eq(riid, &MY_IID_IUnknown) || guid_eq(riid, &MY_IID_IObjectWithSite)) { *ppv = This; return S_OK; }
    *ppv = NULL; return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE tap_addref(IObjectWithSite *This) { (void)This; return 2; }
static ULONG STDMETHODCALLTYPE tap_release(IObjectWithSite *This) { (void)This; return 1; }

static HRESULT STDMETHODCALLTYPE tap_setsite(IObjectWithSite *This, IUnknown *site)
{
    IXamlDiagnostics *diag = NULL; IVisualTreeService *vts = NULL; HANDLE th;
    (void)This;
    if (!site) return S_OK;
    if (InterlockedCompareExchange(&g_active, 1, 0) != 0) { LOG("already active, ignoring new site"); return S_OK; }
    IUnknown_QueryInterface(site, &IID_IXamlDiagnostics, (void **)&diag);
    IUnknown_QueryInterface(site, &IID_IVisualTreeService, (void **)&vts);
    if (!diag || !vts) goto fail;
    g_diag = diag; g_vts = vts;
    th = CreateThread(NULL, 64 * 1024, watcher_main, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!th) { g_diag = NULL; g_vts = NULL; goto fail; }
    CloseHandle(th);
    LOG("site set, watcher started");
    return S_OK;
fail:
    if (diag) IXamlDiagnostics_Release(diag);
    if (vts) IVisualTreeService_Release(vts);
    InterlockedExchange(&g_active, 0);
    return E_FAIL;
}

static HRESULT STDMETHODCALLTYPE tap_getsite(IObjectWithSite *This, REFIID riid, void **ppv)
{
    (void)This; (void)riid; *ppv = NULL; return E_FAIL;
}

static IObjectWithSiteVtbl g_tapVtbl = { tap_qi, tap_addref, tap_release, tap_setsite, tap_getsite };
static IObjectWithSite g_tap = { &g_tapVtbl };

/* ---------- class factory / exports ---------- */
static HRESULT STDMETHODCALLTYPE cf_qi(IClassFactory *This, REFIID riid, void **ppv)
{
    if (guid_eq(riid, &MY_IID_IUnknown) || guid_eq(riid, &MY_IID_IClassFactory)) { *ppv = This; return S_OK; }
    *ppv = NULL; return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE cf_addref(IClassFactory *This) { (void)This; return 2; }
static ULONG STDMETHODCALLTYPE cf_release(IClassFactory *This) { (void)This; return 1; }
static HRESULT STDMETHODCALLTYPE cf_create(IClassFactory *This, IUnknown *outer, REFIID riid, void **ppv)
{
    (void)This;
    if (outer) { *ppv = NULL; return CLASS_E_NOAGGREGATION; }
    return tap_qi(&g_tap, riid, ppv);
}
static HRESULT STDMETHODCALLTYPE cf_lock(IClassFactory *This, BOOL lock) { (void)This; (void)lock; return S_OK; }

static IClassFactoryVtbl g_cfVtbl = { cf_qi, cf_addref, cf_release, cf_create, cf_lock };
static IClassFactory g_cf = { &g_cfVtbl };

__declspec(dllexport) HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID riid, LPVOID *ppv)
{
    if (!guid_eq(clsid, &CLSID_TbcTap)) { *ppv = NULL; return CLASS_E_CLASSNOTAVAILABLE; }
    return cf_qi(&g_cf, riid, ppv);
}

__declspec(dllexport) HRESULT WINAPI DllCanUnloadNow(void)
{
    return S_FALSE;   /* stay loaded: XAML diagnostics may still hold our objects */
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) { g_hinst = h; DisableThreadLibraryCalls(h); }
    return TRUE;
}
