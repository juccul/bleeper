// The private browser window of a Windows sign-in: Microsoft Edge's WebView2 in
// a profile of its own that is gone afterwards. The rules live in Blood; this
// draws, refuses what leaves HTTPS or the provider, and hands cookies over.
#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <stdio.h>
#include <wchar.h>
#include "WebView2.h"

enum { BACK = 3, RELOAD = 4, CONNECT = 1, CANCEL = 2 };
static HWND window, button[5];
static HFONT plain, strong;
static HBRUSH paper;
static COLORREF paper_c, ink, soft, over;
static ICoreWebView2Environment *world;
static ICoreWebView2Controller *frame;
static ICoreWebView2 *view;
static ICoreWebView2CookieManager *jar;
static wchar_t *start, *hint, *origin, profile[MAX_PATH];
static char *cookies, *sites;
static int loaded, pressed, changed, asked, broken, can_go, hot = -1;

static wchar_t *wide(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = calloc((size_t)n + 1, sizeof *w);
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}
static int narrow(const wchar_t *w, char *to, int room) { int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, to, room, NULL, NULL); return n > 0 ? n - 1 : 0; }
static int scaled(int n) { return MulDiv(n, (int)GetDpiForWindow(window), 96); }

// Every callback has the same shape: two arguments of the browser's.
typedef struct Hook { const struct HookTable *table; HRESULT (*run)(void *, void *); } Hook;
struct HookTable {
    HRESULT (STDMETHODCALLTYPE *query)(Hook *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *add)(Hook *);
    ULONG (STDMETHODCALLTYPE *drop)(Hook *);
    HRESULT (STDMETHODCALLTYPE *invoke)(Hook *, void *, void *);
};
static HRESULT STDMETHODCALLTYPE hook_query(Hook *h, REFIID id, void **out) { (void)id; *out = h; return S_OK; }
static ULONG STDMETHODCALLTYPE hook_count(Hook *h) { (void)h; return 1; }
static HRESULT STDMETHODCALLTYPE hook_invoke(Hook *h, void *a, void *b) { return h->run(a, b); }
static const struct HookTable table = { hook_query, hook_count, hook_count, hook_invoke };
#define HOOK(name) static HRESULT name(void *a, void *b); static Hook name##_hook = { &table, name }; static HRESULT name(void *a, void *b)

// The browser gives addresses in their canonical form.
static int https_host(const wchar_t *uri, char *host, int room) {
    if (wcsncmp(uri, L"https://", 8)) return 0;
    size_t n = wcscspn(uri += 8, L"/?#");
    if (!n || n >= 256) return 0;
    wchar_t name[256];
    wmemcpy(name, uri, n), name[n] = 0;
    if (wcspbrk(name, L"@:\\")) return 0;
    return narrow(name, host, room) > 0;
}
static int is_allowed(const char *host) {
    size_t n = strlen(host);
    for (const char *s = sites; *s;) {
        size_t m = strcspn(s, "\n");
        if (n == m && !memcmp(host, s, m) || n > m && host[n - m - 1] == '.' && !memcmp(host + n - m, s, m)) return 1;
        s += m + (s[m] == '\n');
    }
    return 0;
}
HOOK(on_go) {
    (void)a;
    ICoreWebView2NavigationStartingEventArgs *e = b;
    wchar_t *uri = NULL;
    char host[1024];
    ICoreWebView2NavigationStartingEventArgs_get_Uri(e, &uri);
    if (!uri || !https_host(uri, host, sizeof host) || !is_allowed(host)) ICoreWebView2NavigationStartingEventArgs_put_Cancel(e, TRUE);
    else loaded = 0;
    CoTaskMemFree(uri);
    return S_OK;
}
HOOK(on_frame) {
    (void)a;
    ICoreWebView2NavigationStartingEventArgs *e = b;
    wchar_t *uri = NULL;
    char host[1024];
    ICoreWebView2NavigationStartingEventArgs_get_Uri(e, &uri);
    if (!uri || wcscmp(uri, L"about:blank") && wcscmp(uri, L"about:srcdoc") && !https_host(uri, host, sizeof host)) ICoreWebView2NavigationStartingEventArgs_put_Cancel(e, TRUE);
    CoTaskMemFree(uri);
    return S_OK;
}
HOOK(on_done) {
    (void)a;
    ICoreWebView2NavigationCompletedEventArgs *e = b;
    BOOL ok = FALSE;
    COREWEBVIEW2_WEB_ERROR_STATUS why = 0;
    ICoreWebView2NavigationCompletedEventArgs_get_IsSuccess(e, &ok);
    ICoreWebView2NavigationCompletedEventArgs_get_WebErrorStatus(e, &why);
    // A refused link leaves the page as it was; a page may also answer with an error of its own.
    loaded = ok || why == COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED || why == COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN ? 1 : 2;
    changed = 1;
    return S_OK;
}
HOOK(on_window) { (void)a; ICoreWebView2NewWindowRequestedEventArgs_put_Handled((ICoreWebView2NewWindowRequestedEventArgs *)b, TRUE); return S_OK; }
HOOK(on_permission) {
    (void)a;
    ICoreWebView2PermissionRequestedEventArgs_put_State((ICoreWebView2PermissionRequestedEventArgs *)b, COREWEBVIEW2_PERMISSION_STATE_DENY);
    return S_OK;
}
HOOK(on_download) {
    (void)a;
    ICoreWebView2DownloadStartingEventArgs_put_Cancel((ICoreWebView2DownloadStartingEventArgs *)b, TRUE);
    ICoreWebView2DownloadStartingEventArgs_put_Handled((ICoreWebView2DownloadStartingEventArgs *)b, TRUE);
    return S_OK;
}
HOOK(on_failed) { (void)a, (void)b; loaded = 2; return S_OK; }
HOOK(on_key) {
    (void)a;
    ICoreWebView2AcceleratorKeyPressedEventArgs *e = b;
    COREWEBVIEW2_KEY_EVENT_KIND kind = 0;
    UINT key = 0;
    ICoreWebView2AcceleratorKeyPressedEventArgs_get_KeyEventKind(e, &kind);
    ICoreWebView2AcceleratorKeyPressedEventArgs_get_VirtualKey(e, &key);
    if (kind == COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN && (key == VK_ESCAPE || key == 'W' && GetKeyState(VK_CONTROL) < 0)) {
        pressed = CANCEL;
        ICoreWebView2AcceleratorKeyPressedEventArgs_put_Handled(e, TRUE);
    }
    return S_OK;
}
HOOK(on_cookies) {
    asked = 0;
    ICoreWebView2CookieList *list = b;
    UINT n = 0;
    if (FAILED((HRESULT)(LONG_PTR)a) || !list) return S_OK;
    ICoreWebView2CookieList_get_Count(list, &n);
    size_t size = 1, room = 65536;
    char *all = malloc(room);
    all[0] = 0;
    size = 0;
    for (UINT i = 0; i < n; i++) {
        ICoreWebView2Cookie *c = NULL;
        if (FAILED(ICoreWebView2CookieList_GetValueAtIndex(list, i, &c)) || !c) continue;
        wchar_t *part[3] = { 0 };
        ICoreWebView2Cookie_get_Domain(c, &part[0]);
        ICoreWebView2Cookie_get_Name(c, &part[1]);
        ICoreWebView2Cookie_get_Value(c, &part[2]);
        size_t need = 8;
        for (int k = 0; k < 3; k++) need += part[k] ? wcslen(part[k]) * 3 : 0;
        if (size + need > room) all = realloc(all, room = (size + need) * 2);
        // No cookie holds a tab or a line break.
        for (int k = 0; k < 3; k++) {
            if (part[k]) size += (size_t)narrow(part[k], all + size, (int)(room - size));
            all[size++] = k == 2 ? '\n' : '\t';
            CoTaskMemFree(part[k]);
        }
        all[size] = 0;
        ICoreWebView2Cookie_Release(c);
    }
    free(cookies);
    cookies = all;
    return S_OK;
}

static void place_view(void) {
    if (!frame) return;
    RECT r;
    GetClientRect(window, &r);
    r.top += scaled(59), r.bottom -= scaled(60);
    ICoreWebView2Controller_put_Bounds(frame, r);
}
HOOK(on_frame_made) {
    ICoreWebView2Controller *made = b;
    if (FAILED((HRESULT)(LONG_PTR)a) || !made) { broken = 1; return S_OK; }
    frame = made;
    ICoreWebView2Controller_AddRef(frame);
    ICoreWebView2Controller_get_CoreWebView2(frame, &view);
    BOOL secret = FALSE;
    ICoreWebView2_13 *v13 = NULL;
    ICoreWebView2Profile *who = NULL;
    if (SUCCEEDED(ICoreWebView2_QueryInterface(view, &IID_ICoreWebView2_13, (void **)&v13)) && SUCCEEDED(ICoreWebView2_13_get_Profile(v13, &who)))
        ICoreWebView2Profile_get_IsInPrivateModeEnabled(who, &secret);
    ICoreWebView2_2 *v2 = NULL;
    ICoreWebView2_4 *v4 = NULL;
    ICoreWebView2Settings *set = NULL;
    if (!secret || FAILED(ICoreWebView2_QueryInterface(view, &IID_ICoreWebView2_2, (void **)&v2)) || FAILED(ICoreWebView2_2_get_CookieManager(v2, &jar))
        || FAILED(ICoreWebView2_QueryInterface(view, &IID_ICoreWebView2_4, (void **)&v4)) || FAILED(ICoreWebView2_get_Settings(view, &set))) { broken = 1; return S_OK; }
    ICoreWebView2Settings_put_AreDevToolsEnabled(set, FALSE);
    ICoreWebView2Settings_put_AreDefaultContextMenusEnabled(set, FALSE);
    ICoreWebView2Settings_put_AreHostObjectsAllowed(set, FALSE);
    ICoreWebView2Settings_put_IsWebMessageEnabled(set, FALSE);
    ICoreWebView2Settings_put_IsStatusBarEnabled(set, FALSE);
    ICoreWebView2Settings3 *keys = NULL;
    if (SUCCEEDED(ICoreWebView2Settings_QueryInterface(set, &IID_ICoreWebView2Settings3, (void **)&keys))) ICoreWebView2Settings3_put_AreBrowserAcceleratorKeysEnabled(keys, FALSE);
    EventRegistrationToken t;
    HRESULT bad = ICoreWebView2_add_NavigationStarting(view, (void *)&on_go_hook, &t);
    bad |= ICoreWebView2_add_FrameNavigationStarting(view, (void *)&on_frame_hook, &t);
    bad |= ICoreWebView2_add_NavigationCompleted(view, (void *)&on_done_hook, &t);
    bad |= ICoreWebView2_add_NewWindowRequested(view, (void *)&on_window_hook, &t);
    bad |= ICoreWebView2_add_PermissionRequested(view, (void *)&on_permission_hook, &t);
    bad |= ICoreWebView2_add_ProcessFailed(view, (void *)&on_failed_hook, &t);
    bad |= ICoreWebView2_4_add_DownloadStarting(v4, (void *)&on_download_hook, &t);
    bad |= ICoreWebView2Controller_add_AcceleratorKeyPressed(frame, (void *)&on_key_hook, &t);
    if (bad) { broken = 1; return S_OK; }
    place_view();
    ICoreWebView2_Navigate(view, start);
    ICoreWebView2Controller_MoveFocus(frame, COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
    return S_OK;
}
HOOK(on_world) {
    ICoreWebView2Environment10 *ten = NULL;
    ICoreWebView2ControllerOptions *how = NULL;
    if (FAILED((HRESULT)(LONG_PTR)a) || !b || FAILED(ICoreWebView2Environment_QueryInterface((ICoreWebView2Environment *)b, &IID_ICoreWebView2Environment10, (void **)&ten))
        || FAILED(ICoreWebView2Environment10_CreateCoreWebView2ControllerOptions(ten, &how)) || FAILED(ICoreWebView2ControllerOptions_put_IsInPrivateModeEnabled(how, TRUE))) {
        broken = 1;
        return S_OK;
    }
    world = b;
    ICoreWebView2Environment_AddRef(world);
    if (FAILED(ICoreWebView2Environment10_CreateCoreWebView2ControllerWithOptions(ten, window, how, (void *)&on_frame_made_hook))) broken = 1;
    return S_OK;
}

static void set_fonts(void) {
    DeleteObject(plain), DeleteObject(strong);
    plain = CreateFontW(-scaled(13), 0, 0, 0, 400, 0, 0, 0, 0, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    strong = CreateFontW(-scaled(14), 0, 0, 0, 600, 0, 0, 0, 0, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI Semibold");
}
static int width_of(int k) {
    wchar_t t[64];
    int n = GetWindowTextW(button[k], t, 64);
    HDC dc = GetDC(window);
    HGDIOBJ was = SelectObject(dc, plain);
    SIZE s;
    GetTextExtentPoint32W(dc, t, n, &s);
    SelectObject(dc, was);
    ReleaseDC(window, dc);
    return s.cx + scaled(30);
}
static void arrange(void) {
    RECT r;
    GetClientRect(window, &r);
    int h = scaled(34), gap = scaled(8), edge = scaled(12), x = r.right - edge, order[4] = { RELOAD, BACK, CONNECT, CANCEL };
    for (int i = 0; i < 4; i++) {
        if (i == 2) x = r.right - edge;
        int w = width_of(order[i]);
        x -= w;
        MoveWindow(button[order[i]], x, i < 2 ? edge : r.bottom - edge - h, w, h, TRUE);
        x -= gap;
    }
    place_view();
    InvalidateRect(window, NULL, TRUE);
}
static LRESULT CALLBACK on_button(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    (void)data;
    if (m == WM_MOUSEMOVE && hot != (int)id) {
        hot = (int)id;
        TrackMouseEvent(&(TRACKMOUSEEVENT){ sizeof(TRACKMOUSEEVENT), TME_LEAVE, h, 0 });
        InvalidateRect(h, NULL, FALSE);
    }
    if (m == WM_MOUSELEAVE) { hot = -1; InvalidateRect(h, NULL, FALSE); }
    return DefSubclassProc(h, m, w, l);
}
static void draw_button(DRAWITEMSTRUCT *d) {
    int go = d->CtlID == CONNECT;
    COLORREF back = go ? can_go ? RGB(12, 77, 255) : RGB(155, 173, 222) : hot == (int)d->CtlID ? over : soft;
    FillRect(d->hDC, &d->rcItem, paper);
    HBRUSH fill = CreateSolidBrush(back);
    HPEN line = CreatePen(PS_SOLID, scaled(1), d->itemState & ODS_FOCUS && !(d->itemState & ODS_NOFOCUSRECT) ? ink : back);
    HGDIOBJ b = SelectObject(d->hDC, fill), p = SelectObject(d->hDC, line), f = SelectObject(d->hDC, plain);
    RoundRect(d->hDC, d->rcItem.left, d->rcItem.top, d->rcItem.right, d->rcItem.bottom, scaled(16), scaled(16));
    wchar_t t[64];
    int n = GetWindowTextW(d->hwndItem, t, 64);
    SetBkMode(d->hDC, TRANSPARENT);
    SetTextColor(d->hDC, go ? RGB(255, 255, 255) : ink);
    DrawTextW(d->hDC, t, n, &d->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(d->hDC, b), SelectObject(d->hDC, p), SelectObject(d->hDC, f);
    DeleteObject(fill), DeleteObject(line);
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_SIZE: if (window) arrange(); return 0;
    case WM_DPICHANGED: {
        RECT *r = (RECT *)l;
        set_fonts();
        SetWindowPos(h, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_MOVE: if (frame) ICoreWebView2Controller_NotifyParentWindowPositionChanged(frame); return 0;
    case WM_COMMAND: if (HIWORD(w) == BN_CLICKED) pressed = LOWORD(w) == IDCANCEL ? CANCEL : LOWORD(w); return 0;
    case WM_CLOSE: pressed = CANCEL; return 0;
    case WM_DRAWITEM: draw_button((DRAWITEMSTRUCT *)l); return TRUE;
    case WM_ERASEBKGND: { RECT r; GetClientRect(h, &r); FillRect((HDC)w, &r, paper); return 1; }
    case WM_PAINT: {
        PAINTSTRUCT p;
        HDC dc = BeginPaint(h, &p);
        RECT r, b;
        GetClientRect(h, &r);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, ink);
        HGDIOBJ was = SelectObject(dc, strong);
        GetWindowRect(button[BACK], &b), MapWindowPoints(NULL, h, (POINT *)&b, 2);
        RECT t = { scaled(14), scaled(12), b.left - scaled(8), scaled(46) };
        FillRect(dc, &t, paper);
        DrawTextW(dc, origin, -1, &t, DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, plain);
        GetWindowRect(button[CANCEL], &b), MapWindowPoints(NULL, h, (POINT *)&b, 2);
        t = (RECT){ scaled(14), r.bottom - scaled(54), b.left - scaled(8), r.bottom - scaled(4) };
        RECT need = t;
        DrawTextW(dc, hint, -1, &need, DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
        FillRect(dc, &t, paper);
        t.top += max(0, (t.bottom - t.top - need.bottom + need.top) / 2);
        DrawTextW(dc, hint, -1, &t, DT_WORDBREAK | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(dc, was);
        RECT line = { 0, scaled(56), r.right, scaled(59) };
        HBRUSH fill = CreateSolidBrush(loaded == 0 ? RGB(12, 77, 255) : soft);
        FillRect(dc, &line, fill);
        DeleteObject(fill);
        EndPaint(h, &p);
        return 0;
    }
    }
    return DefWindowProcW(h, m, w, l);
}

int bls_open(const char *title, const char *address, const char *first, const char *allowed, const char *connect, int dark) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) return 0;
    paper_c = dark ? RGB(30, 30, 33) : RGB(255, 255, 255), ink = dark ? RGB(245, 245, 246) : RGB(28, 28, 31);
    soft = dark ? RGB(48, 48, 52) : RGB(238, 238, 239), over = dark ? RGB(69, 69, 75) : RGB(222, 222, 225);
    paper = CreateSolidBrush(paper_c);
    start = wide(address), origin = wide(first), hint = wide("Opening a private sign-in window\xe2\x80\xa6"), sites = _strdup(allowed);
    HINSTANCE me = GetModuleHandleW(NULL);
    WNDCLASSW c = { .lpfnWndProc = proc, .hInstance = me, .hIcon = LoadIconW(me, MAKEINTRESOURCEW(1)), .hCursor = LoadCursorW(NULL, IDC_ARROW), .lpszClassName = L"BleeperSignIn" };
    RegisterClassW(&c);
    wchar_t *name = wide(title);
    UINT dpi = GetDpiForSystem();
    RECT area;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    int w = min(MulDiv(690, (int)dpi, 96), area.right - area.left), h = min(MulDiv(800, (int)dpi, 96), area.bottom - area.top);
    HWND made = CreateWindowExW(0, L"BleeperSignIn", name, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, area.left + (area.right - area.left - w) / 2, area.top + (area.bottom - area.top - h) / 2, w, h, NULL, NULL, me, NULL);
    free(name);
    if (!made) return 0;
    BOOL night = dark;
    DwmSetWindowAttribute(made, DWMWA_USE_IMMERSIVE_DARK_MODE, &night, sizeof night);
    const wchar_t *texts[5] = { 0, 0, L"Cancel", L"Back", L"Reload" };
    wchar_t *go = wide(connect);
    texts[CONNECT] = go;
    int order[4] = { BACK, RELOAD, CANCEL, CONNECT };
    for (int i = 0; i < 4; i++) {
        int k = order[i];
        button[k] = CreateWindowW(L"BUTTON", texts[k], WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW | (k == CONNECT ? WS_DISABLED : 0), 0, 0, 0, 0, made, (HMENU)(INT_PTR)k, me, NULL);
        SetWindowSubclass(button[k], on_button, (UINT_PTR)k, 0);
    }
    free(go);
    window = made;
    set_fonts();
    arrange();
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    swprintf(profile, MAX_PATH, L"%sbleeper-signin-%lu", temp, GetCurrentProcessId());
    if (FAILED(CreateCoreWebView2EnvironmentWithOptions(NULL, profile, NULL, (void *)&on_world_hook))) return 0;
    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
    SetTimer(window, 1, 250, NULL);
    return 1;
}
// Waits for something to happen, a quarter of a second at most. The bits say what is new:
// 1 new cookies, 2 the engine went away, 4 it can't be done here, and the button from bit 4.
int bls_turn(void) {
    static ULONGLONG last;
    MSG m;
    if (GetMessageW(&m, NULL, 0, 0) <= 0) return 2;
    do {
        if (m.message == WM_KEYDOWN && (m.wParam == VK_ESCAPE || m.wParam == 'W' && GetKeyState(VK_CONTROL) < 0)) pressed = CANCEL;
        else if (!IsDialogMessageW(window, &m)) TranslateMessage(&m), DispatchMessageW(&m);
    } while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE));
    ULONGLONG now = GetTickCount64();
    if (jar && !asked && (changed || now - last > 700)) {
        last = now, changed = 0, asked = 1;
        if (FAILED(ICoreWebView2CookieManager_GetCookies(jar, L"", (void *)&on_cookies_hook))) asked = 0;
    }
    DWORD left;
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    int out = (cookies ? 1 : 0) | (GetFileType(in) == FILE_TYPE_PIPE && !PeekNamedPipe(in, NULL, 0, NULL, &left, NULL) ? 2 : 0) | (broken ? 4 : 0) | pressed << 4;
    if (pressed == CONNECT && GetForegroundWindow() != window) out &= 15;
    if (pressed == BACK && view) ICoreWebView2_GoBack(view);
    if (pressed == RELOAD && view) ICoreWebView2_Reload(view);
    pressed = 0;
    return out;
}
int bls_loaded(void) { return loaded; }
const char *bls_address(void) {
    static char out[32768];
    out[0] = 0;
    wchar_t *uri = NULL;
    if (view && SUCCEEDED(ICoreWebView2_get_Source(view, &uri)) && uri) { narrow(uri, out, sizeof out); CoTaskMemFree(uri); }
    return strncmp(out, "about:", 6) ? out : "";
}
// Lines of domain, name and value, handed over once.
const char *bls_cookies(void) { static char *given; free(given); given = cookies; cookies = NULL; return given ? given : ""; }
void bls_say(const char *where, const char *what, int go) {
    free(origin), free(hint);
    origin = wide(where), hint = wide(what), can_go = go;
    EnableWindow(button[CONNECT], go);
    InvalidateRect(window, NULL, FALSE);
    InvalidateRect(button[CONNECT], NULL, FALSE);
}
void bls_close(void) {
    ShowWindow(window, SW_HIDE);
    HANDLE browser = NULL;
    UINT32 id = 0;
    if (view && SUCCEEDED(ICoreWebView2_get_BrowserProcessId(view, &id)) && id) browser = OpenProcess(SYNCHRONIZE, FALSE, id);
    if (frame) ICoreWebView2Controller_Close(frame);
    // The browser holds its files until it ended; then the profile goes.
    ULONGLONG until = GetTickCount64() + 5000;
    while (browser && GetTickCount64() < until && MsgWaitForMultipleObjects(1, &browser, FALSE, 200, QS_ALLINPUT) != WAIT_OBJECT_0) {
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    }
    profile[wcslen(profile) + 1] = 0;
    for (int i = 0; i < 10; i++) {
        SHFILEOPSTRUCTW gone = { .wFunc = FO_DELETE, .pFrom = profile, .fFlags = FOF_NO_UI };
        if (!SHFileOperationW(&gone) || GetFileAttributesW(profile) == INVALID_FILE_ATTRIBUTES) break;
        Sleep(100);
    }
}
