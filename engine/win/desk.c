// The Windows desktop for the engine: tray icon, notifications, dialogs, hotkeys,
// colours and location. A thread with a hidden window does it all. It takes and
// gives lines over a socket; fields are parted by \x1f, and \x1e is a line break.
#include <windows.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <initguid.h>
#include <knownfolders.h>
#include <locationapi.h>
#include <roapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <spellcheck.h>
#include <stdint.h>
#include <stdio.h>
#include <wincodec.h>
#include <winstring.h>
#include <windows.data.xml.dom.h>
#include <windows.ui.notifications.h>

wchar_t *bl_wide(const char *s);
char *bl_utf8(const wchar_t *w);
int socketpair(int, int, int, int *);
int64_t send_(int, const void *, size_t, int) __asm__("send");
int64_t recv_(int, void *, size_t, int) __asm__("recv");

// Names no import library carries.
const GUID CLSID_SpellCheckerFactory = { 0x7ab36653, 0x1796, 0x484b, { 0xbd, 0xfa, 0xe7, 0x4f, 0x1d, 0xb7, 0xc1, 0xdc } };
const GUID IID_ISpellCheckerFactory = { 0x8e018a9d, 0x2415, 0x4677, { 0xbf, 0x08, 0x79, 0x4e, 0xa6, 0x1f, 0x94, 0xbb } };
const GUID IID_ILatLongReport = { 0x7fed806d, 0x0ef8, 0x4f07, { 0x80, 0xac, 0x36, 0xa0, 0xbe, 0xae, 0x31, 0x34 } };
const GUID CLSID_Location = { 0xe5b8e079, 0xee6d, 0x4e33, { 0xa4, 0x38, 0xc8, 0x7f, 0x2e, 0x95, 0x92, 0x54 } };
const GUID IID_ILocation = { 0xab2ece69, 0x56d9, 0x4f28, { 0xb5, 0x25, 0xde, 0x1b, 0x0e, 0xe4, 0x42, 0x37 } };

#define APP L"Bleeper"
enum { WM_TRAY = WM_APP + 1, WM_LINE, HOT_FOCUS = 1, HOT_COMMANDS };
static int ours = -1;
static HWND window;
static HICON tray_icon, own_icon;
static int tray_on;
static UINT taskbar_made;
static NOTIFYICONDATAW tray;
static wchar_t *words[2]; // Show and Quit, in the user's language
static SRWLOCK writing = SRWLOCK_INIT;

static void say(const wchar_t *line) {
    char *s = bl_utf8(line);
    size_t n = strlen(s);
    for (size_t i = 0; i < n; i++) if (s[i] == '\n' || s[i] == '\r') s[i] = 0x1e;
    s[n] = '\n';
    AcquireSRWLockExclusive(&writing);
    for (size_t at = 0; at <= n;) { int64_t some = send_(ours, s + at, n + 1 - at, 0); if (some <= 0) break; at += (size_t)some; }
    ReleaseSRWLockExclusive(&writing);
    free(s);
}
static void sayf(const wchar_t *form, ...) {
    va_list a;
    va_start(a, form);
    int n = _vscwprintf(form, a);
    wchar_t *b = malloc(sizeof(wchar_t) * (size_t)(n + 1));
    vswprintf(b, (size_t)n + 1, form, a);
    va_end(a);
    say(b);
    free(b);
}

static int dark(void) {
    DWORD light = 1, size = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &light, &size);
    return !light;
}
static HICON default_icon(int size) { return LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, size, size, 0); }
static HBITMAP canvas(int w, int h, void **bits) {
    BITMAPINFO i = { .bmiHeader = { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB } };
    return CreateDIBSection(NULL, &i, DIB_RGB_COLORS, bits, NULL, 0);
}
static HICON icon_of(HBITMAP colour, int size) {
    HBITMAP mask = CreateBitmap(size, size, 1, 1, NULL);
    ICONINFO i = { TRUE, 0, 0, mask, colour };
    HICON h = CreateIconIndirect(&i);
    DeleteObject(mask);
    return h;
}
static IWICImagingFactory *wic(void) {
    IWICImagingFactory *f = NULL;
    CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&f);
    return f;
}
static HICON picture_icon(const wchar_t *path, int size) {
    IWICImagingFactory *f = wic();
    IWICBitmapDecoder *d = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICBitmapScaler *scaled = NULL;
    IWICFormatConverter *c = NULL;
    HICON made = NULL;
    if (f && SUCCEEDED(IWICImagingFactory_CreateDecoderFromFilename(f, path, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d))
        && SUCCEEDED(IWICBitmapDecoder_GetFrame(d, 0, &frame)) && SUCCEEDED(IWICImagingFactory_CreateBitmapScaler(f, &scaled))
        && SUCCEEDED(IWICBitmapScaler_Initialize(scaled, (IWICBitmapSource *)frame, (UINT)size, (UINT)size, WICBitmapInterpolationModeFant))
        && SUCCEEDED(IWICImagingFactory_CreateFormatConverter(f, &c)) && SUCCEEDED(IWICFormatConverter_Initialize(c, (IWICBitmapSource *)scaled,
            &GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom))) {
        void *bits;
        HBITMAP b = canvas(size, size, &bits);
        IWICFormatConverter_CopyPixels(c, NULL, (UINT)size * 4, (UINT)(size * size * 4), bits);
        made = icon_of(b, size);
        DeleteObject(b);
    }
    if (c) IWICFormatConverter_Release(c);
    if (scaled) IWICBitmapScaler_Release(scaled);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (d) IWICBitmapDecoder_Release(d);
    if (f) IWICImagingFactory_Release(f);
    return made;
}

// Tray.

static void tray_set(void) {
    tray.cbSize = sizeof tray;
    tray.hWnd = window;
    tray.uID = 1;
    tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    tray.uCallbackMessage = WM_TRAY;
    tray.hIcon = tray_icon ? tray_icon : own_icon;
    int ok = Shell_NotifyIconW(tray_on == 2 ? NIM_MODIFY : NIM_ADD, &tray);
    if (ok && tray_on != 2) { tray.uVersion = NOTIFYICON_VERSION_4; Shell_NotifyIconW(NIM_SETVERSION, &tray); tray_on = 2; }
    say(ok ? L"tray\x1fyes" : L"tray\x1fno");
}
static void let_forward(void) { AllowSetForegroundWindow(ASFW_ANY); }
static void tray_menu(void) {
    HMENU m = CreatePopupMenu();
    POINT p;
    AppendMenuW(m, MF_STRING, 1, words[0] ? words[0] : L"Show Bleeper");
    AppendMenuW(m, MF_STRING, 2, words[1] ? words[1] : L"Quit");
    SetMenuDefaultItem(m, 1, FALSE);
    GetCursorPos(&p);
    SetForegroundWindow(window);
    int k = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, p.x, p.y, 0, window, NULL);
    DestroyMenu(m);
    let_forward();
    if (k) say(k == 1 ? L"menu\x1fshow" : L"menu\x1fquit");
}

// The number on the taskbar button. The windows belong to the interface.

struct search { DWORD pid; const wchar_t *title; HWND found; };
static DWORD parent(void) { char *s = getenv("BLEEPER_UI_PID"); return s ? strtoul(s, NULL, 10) : 0; }
static BOOL CALLBACK looking(HWND h, LPARAM data) {
    struct search *s = (struct search *)data;
    DWORD pid;
    wchar_t title[256];
    GetWindowThreadProcessId(h, &pid);
    if (pid != s->pid || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    if (s->title && (!GetWindowTextW(h, title, 256) || wcscmp(title, s->title))) return TRUE;
    s->found = h;
    return FALSE;
}
static HWND window_of(const wchar_t *title) { struct search s = { parent(), title, NULL }; EnumWindows(looking, (LPARAM)&s); return s.found; }
static int badge_count;
static void badge(int n) {
    HWND h = window_of(NULL);
    badge_count = n;
    ITaskbarList3 *bar = NULL;
    HICON icon = NULL;
    if (!h || FAILED(CoCreateInstance(&CLSID_TaskbarList, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskbarList3, (void **)&bar))) return;
    if (n > 0) {
        enum { S = 32 };
        uint32_t *bits;
        HBITMAP b = canvas(S, S, (void **)&bits);
        HDC dc = CreateCompatibleDC(NULL);
        HGDIOBJ old = SelectObject(dc, b);
        HFONT font = CreateFontW(n > 99 ? -15 : n > 9 ? -19 : -23, 0, 0, 0, FW_BOLD, 0, 0, 0, 0, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI");
        HGDIOBJ was = SelectObject(dc, font);
        wchar_t text[8];
        swprintf(text, 8, n > 99 ? L"99+" : L"%d", n);
        RECT all = { 0, 0, S, S };
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, 0xffffff);
        DrawTextW(dc, text, -1, &all, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        GdiFlush();
        // White letters on black say how much of each pixel is text.
        for (int y = 0; y < S; y++) for (int x = 0; x < S; x++) {
            uint32_t t = bits[y * S + x] & 255;
            double d = 15.5 - __builtin_sqrt((x - 15.5) * (x - 15.5) + (y - 15.5) * (y - 15.5));
            uint32_t a = d <= 0 ? 0 : d >= 1 ? 255 : (uint32_t)(d * 255);
            uint32_t r = 0xe5 + (0xff - 0xe5) * t / 255, g = 0x34 + (0xff - 0x34) * t / 255, bl = 0x3d + (0xff - 0x3d) * t / 255;
            bits[y * S + x] = a << 24 | r << 16 | g << 8 | bl;
        }
        SelectObject(dc, was), SelectObject(dc, old);
        DeleteObject(font), DeleteDC(dc);
        icon = icon_of(b, S);
        DeleteObject(b);
    }
    ITaskbarList3_HrInit(bar);
    ITaskbarList3_SetOverlayIcon(bar, h, icon, L"Unread");
    ITaskbarList3_Release(bar);
    if (icon) DestroyIcon(icon);
}
// A window that just appeared gets our icon, and the number once its taskbar button is there.
enum { NEW_WINDOW = 7 };
static void CALLBACK appeared(HWINEVENTHOOK hook, DWORD event, HWND h, LONG object, LONG child, DWORD thread, DWORD time) {
    (void)hook, (void)event, (void)thread, (void)time;
    if (object != OBJID_WINDOW || child || GetAncestor(h, GA_ROOT) != h) return;
    HINSTANCE me = GetModuleHandleW(NULL);
    PostMessageW(h, WM_SETICON, ICON_SMALL, (LPARAM)LoadImageW(me, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    PostMessageW(h, WM_SETICON, ICON_BIG, (LPARAM)LoadImageW(me, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED));
    SetTimer(window, NEW_WINDOW, 500, NULL);
}

// Notifications.

#define N(x) __x_ABI_CWindows_CUI_CNotifications_C##x
#define X(x) __x_ABI_CWindows_CData_CXml_CDom_C##x
static const GUID IToastNotificationManagerStatics_ID = { 0x50ac103f, 0xd235, 0x4598, { 0xbb, 0xef, 0x98, 0xfe, 0x4d, 0x1a, 0x3a, 0xd4 } };
static const GUID IToastNotificationManagerStatics2_ID = { 0x7ab93c52, 0x0e48, 0x4750, { 0xba, 0x9d, 0x1a, 0x41, 0x13, 0x98, 0x18, 0x47 } };
static const GUID IToastNotificationFactory_ID = { 0x04124b20, 0x82c6, 0x4229, { 0xb1, 0x09, 0xfd, 0x9e, 0xd4, 0x66, 0x2b, 0x53 } };
static const GUID IToastNotification2_ID = { 0x9dfb9fd1, 0x143a, 0x490e, { 0x90, 0xbf, 0xb9, 0xfb, 0xa7, 0x13, 0x2d, 0xe7 } };
static const GUID IToastActivatedEventArgs_ID = { 0xe3bf92f3, 0xc197, 0x436f, { 0x82, 0x65, 0x06, 0x25, 0x82, 0x4f, 0x8d, 0xac } };
static const GUID IToastDismissedEventArgs_ID = { 0x3f89d935, 0xd9cb, 0x4538, { 0xa0, 0xf0, 0xff, 0xe7, 0x65, 0x99, 0x38, 0xf8 } };
static const GUID IXmlDocumentIO_ID = { 0x6cd0e74e, 0xee65, 0x4489, { 0x9e, 0xbf, 0xca, 0x43, 0xe8, 0x7b, 0xa6, 0x37 } };
static const GUID IXmlDocument_ID = { 0xf7f3a506, 0x1e87, 0x42d6, { 0xbc, 0xfb, 0xb8, 0xc8, 0x09, 0xfa, 0x54, 0x94 } };
static const GUID ACTIVATED_ID = { 0xab54de2d, 0x97d9, 0x5528, { 0xb6, 0xad, 0x10, 0x5a, 0xfe, 0x15, 0x65, 0x30 } };
static const GUID DISMISSED_ID = { 0x61c2402f, 0x0ed0, 0x5a18, { 0xab, 0x69, 0x59, 0xf4, 0xaa, 0x99, 0xa3, 0x68 } };
struct heard { void *table; LONG refs; int closes; wchar_t key[24]; };
static HRESULT STDMETHODCALLTYPE heard_query(struct heard *h, REFIID id, void **out) {
    if (IsEqualGUID(id, &IID_IUnknown) || IsEqualGUID(id, &IID_IAgileObject) || IsEqualGUID(id, h->closes ? &DISMISSED_ID : &ACTIVATED_ID)) {
        *out = h;
        InterlockedIncrement(&h->refs);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE heard_keep(struct heard *h) { return (ULONG)InterlockedIncrement(&h->refs); }
static ULONG STDMETHODCALLTYPE heard_drop(struct heard *h) { LONG n = InterlockedDecrement(&h->refs); if (!n) free(h); return (ULONG)n; }
static HRESULT STDMETHODCALLTYPE heard_call(struct heard *h, N(IToastNotification) *from, IInspectable *what) {
    (void)from;
    if (h->closes) {
        N(IToastDismissedEventArgs) *a = NULL;
        N(ToastDismissalReason) why = 0;
        if (what && SUCCEEDED(what->lpVtbl->QueryInterface(what, &IToastDismissedEventArgs_ID, (void **)&a))) {
            a->lpVtbl->get_Reason(a, &why);
            a->lpVtbl->Release(a);
        }
        if (why == 0) sayf(L"closed\x1f%ls", h->key);
        return S_OK;
    }
    N(IToastActivatedEventArgs) *a = NULL;
    if (what && SUCCEEDED(what->lpVtbl->QueryInterface(what, &IToastActivatedEventArgs_ID, (void **)&a))) {
        HSTRING s = NULL;
        a->lpVtbl->get_Arguments(a, &s);
        let_forward();
        sayf(L"note\x1f%ls\x1f%ls", h->key, WindowsGetStringRawBuffer(s, NULL));
        WindowsDeleteString(s);
        a->lpVtbl->Release(a);
    }
    return S_OK;
}
static struct { void *query, *keep, *drop, *call; } heard_table = { heard_query, heard_keep, heard_drop, heard_call };
static struct heard *hear(const wchar_t *key, int closes) {
    struct heard *h = calloc(1, sizeof *h);
    h->table = &heard_table;
    h->refs = 1;
    h->closes = closes;
    wcsncpy(h->key, key, 23);
    return h;
}
static HSTRING text(const wchar_t *s) { HSTRING h = NULL; WindowsCreateString(s, (UINT32)wcslen(s), &h); return h; }
static N(IToastNotificationManagerStatics) *manager(void) {
    static N(IToastNotificationManagerStatics) *m;
    if (!m) {
        HSTRING n = text(L"Windows.UI.Notifications.ToastNotificationManager");
        RoGetActivationFactory(n, &IToastNotificationManagerStatics_ID, (void **)&m);
        WindowsDeleteString(n);
    }
    return m;
}
/// Names the app for Windows, which shows notifications only for apps it knows.
static void introduce(void) {
    HKEY k;
    wchar_t exe[MAX_PATH];
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\AppUserModelId\\" APP, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL)) return;
    RegSetValueExW(k, L"DisplayName", 0, REG_SZ, (const BYTE *)L"Bleeper", sizeof L"Bleeper");
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    wchar_t *cut = wcsrchr(exe, '\\');
    if (cut) { wcscpy(cut, L"\\bleeper.png"); RegSetValueExW(k, L"IconUri", 0, REG_SZ, (const BYTE *)exe, (DWORD)((wcslen(exe) + 1) * sizeof(wchar_t))); }
    RegCloseKey(k);
}
static int show_note(const wchar_t *key, const wchar_t *xml) {
    HRESULT ok = E_FAIL;
    IInspectable *made = NULL;
    X(IXmlDocumentIO) *io = NULL;
    X(IXmlDocument) *doc = NULL;
    N(IToastNotificationFactory) *factory = NULL;
    N(IToastNotification) *toast = NULL;
    N(IToastNotification2) *named = NULL;
    N(IToastNotifier) *shower = NULL;
    HSTRING kind = text(L"Windows.Data.Xml.Dom.XmlDocument"), toast_kind = text(L"Windows.UI.Notifications.ToastNotification"), app = text(APP), all = text(xml),
        tag = text(key);
    if (manager() && SUCCEEDED(RoActivateInstance(kind, &made)) && SUCCEEDED(made->lpVtbl->QueryInterface(made, &IXmlDocumentIO_ID, (void **)&io))
        && SUCCEEDED(io->lpVtbl->LoadXml(io, all)) && SUCCEEDED(made->lpVtbl->QueryInterface(made, &IXmlDocument_ID, (void **)&doc))
        && SUCCEEDED(RoGetActivationFactory(toast_kind, &IToastNotificationFactory_ID, (void **)&factory))
        && SUCCEEDED(factory->lpVtbl->CreateToastNotification(factory, doc, &toast))) {
        EventRegistrationToken t;
        struct heard *a = hear(key, 0), *b = hear(key, 1);
        toast->lpVtbl->add_Activated(toast, (void *)a, &t);
        toast->lpVtbl->add_Dismissed(toast, (void *)b, &t);
        heard_drop(a), heard_drop(b);
        if (SUCCEEDED(toast->lpVtbl->QueryInterface(toast, &IToastNotification2_ID, (void **)&named))) {
            named->lpVtbl->put_Tag(named, tag);
            named->lpVtbl->Release(named);
        }
        ok = manager()->lpVtbl->CreateToastNotifierWithId(manager(), app, &shower);
        if (SUCCEEDED(ok)) ok = shower->lpVtbl->Show(shower, toast);
    }
    if (shower) shower->lpVtbl->Release(shower);
    if (toast) toast->lpVtbl->Release(toast);
    if (factory) factory->lpVtbl->Release(factory);
    if (doc) doc->lpVtbl->Release(doc);
    if (io) io->lpVtbl->Release(io);
    if (made) made->lpVtbl->Release(made);
    WindowsDeleteString(kind), WindowsDeleteString(toast_kind), WindowsDeleteString(app), WindowsDeleteString(all), WindowsDeleteString(tag);
    return SUCCEEDED(ok);
}
static void close_note(const wchar_t *key) {
    N(IToastNotificationManagerStatics2) *m = NULL;
    N(IToastNotificationHistory) *past = NULL;
    HSTRING tag = text(key), none = text(L""), app = text(APP);
    if (manager() && SUCCEEDED(manager()->lpVtbl->QueryInterface(manager(), &IToastNotificationManagerStatics2_ID, (void **)&m))
        && SUCCEEDED(m->lpVtbl->get_History(m, &past))) past->lpVtbl->RemoveGroupedTagWithId(past, tag, none, app);
    if (past) past->lpVtbl->Release(past);
    if (m) m->lpVtbl->Release(m);
    WindowsDeleteString(tag), WindowsDeleteString(none), WindowsDeleteString(app);
}

// Dialogs each get a thread, so that the rest goes on.

struct asked { int n; wchar_t *f[8]; wchar_t *all; };
static void slashes(wchar_t *s) { for (; *s; s++) if (*s == '\\') *s = '/'; }
static DWORD WINAPI choose(void *data) { // choose id mode title filter folder name
    struct asked *q = data;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    int save = !wcscmp(q->f[2], L"save"), many = !wcscmp(q->f[2], L"many");
    IFileDialog *d = NULL;
    wchar_t *found = calloc(1, 2);
    if (SUCCEEDED(CoCreateInstance(save ? &CLSID_FileSaveDialog : &CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileDialog, (void **)&d))) {
        COMDLG_FILTERSPEC specs[16];
        wchar_t globs[16][512];
        UINT n = 0;
        DWORD o = 0;
        IFileDialog_GetOptions(d, &o);
        o |= FOS_FORCEFILESYSTEM | (many ? FOS_ALLOWMULTISELECT : 0) | (!wcscmp(q->f[2], L"folder") ? FOS_PICKFOLDERS : 0);
        IFileDialog_SetOptions(d, o);
        if (*q->f[3]) IFileDialog_SetTitle(d, q->f[3]);
        // "Images (*.png *.jpg);;All files (*)"
        for (wchar_t *at = q->f[4]; *at && n < 16;) {
            wchar_t *next = wcsstr(at, L";;"), *open = wcsstr(at, L" (");
            if (next) *next = 0;
            if (open && (!next || open < next)) {
                *open = 0;
                wcsncpy(globs[n], open + 2, 511);
                globs[n][511] = 0;
                wchar_t *end = wcschr(globs[n], ')');
                if (end) *end = 0;
                for (wchar_t *c = globs[n]; *c; c++) if (*c == ' ') *c = ';';
                if (!wcscmp(globs[n], L"*")) wcscpy(globs[n], L"*.*");
                specs[n] = (COMDLG_FILTERSPEC){ at, globs[n] };
                n++;
            }
            if (!next) break;
            at = next + 2;
        }
        if (n) IFileDialog_SetFileTypes(d, n, specs);
        for (wchar_t *c = q->f[5]; *c; c++) if (*c == '/') *c = '\\';
        IShellItem *folder = NULL;
        if (*q->f[5] && SUCCEEDED(SHCreateItemFromParsingName(q->f[5], NULL, &IID_IShellItem, (void **)&folder))) {
            IFileDialog_SetFolder(d, folder);
            IShellItem_Release(folder);
        }
        if (*q->f[6]) IFileDialog_SetFileName(d, q->f[6]);
        IShellItemArray *list = NULL;
        IFileOpenDialog *od = NULL;
        IShellItem *one = NULL;
        if (SUCCEEDED(IFileDialog_Show(d, window_of(NULL)))) {
            DWORD count = 1;
            if (!save && SUCCEEDED(IFileDialog_QueryInterface(d, &IID_IFileOpenDialog, (void **)&od)) && SUCCEEDED(IFileOpenDialog_GetResults(od, &list)))
                IShellItemArray_GetCount(list, &count);
            for (DWORD i = 0; i < count; i++) {
                wchar_t *path = NULL;
                one = NULL;
                if (list) IShellItemArray_GetItemAt(list, i, &one); else IFileDialog_GetResult(d, &one);
                if (one && SUCCEEDED(IShellItem_GetDisplayName(one, SIGDN_FILESYSPATH, &path))) {
                    found = realloc(found, (wcslen(found) + wcslen(path) + 2) * sizeof *found);
                    wcscat(found, L"\x1f");
                    wcscat(found, path);
                    CoTaskMemFree(path);
                }
                if (one) IShellItem_Release(one);
            }
        }
        if (list) IShellItemArray_Release(list);
        if (od) IFileOpenDialog_Release(od);
        IFileDialog_Release(d);
    }
    slashes(found);
    sayf(L"files\x1f%ls%ls", q->f[1], found);
    free(found), free(q->all), free(q);
    CoUninitialize();
    return 0;
}
static DWORD WINAPI colour(void *data) { // colour id #rrggbb
    struct asked *q = data;
    static COLORREF own[16];
    unsigned c = (unsigned)wcstoul(*q->f[2] ? q->f[2] + 1 : L"0c4dff", NULL, 16);
    CHOOSECOLORW w = { .lStructSize = sizeof w, .hwndOwner = window_of(NULL), .rgbResult = RGB(c >> 16 & 255, c >> 8 & 255, c & 255), .lpCustColors = own,
        .Flags = CC_FULLOPEN | CC_RGBINIT };
    if (ChooseColorW(&w)) sayf(L"files\x1f%ls\x1f#%02x%02x%02x", q->f[1], GetRValue(w.rgbResult), GetGValue(w.rgbResult), GetBValue(w.rgbResult));
    else sayf(L"files\x1f%ls", q->f[1]);
    free(q->all), free(q);
    return 0;
}
static DWORD WINAPI locate(void *data) {
    (void)data;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    ILocation *l = NULL;
    ILocationReport *r = NULL;
    ILatLongReport *p = NULL;
    IID kind = IID_ILatLongReport;
    double x = 0, y = 0;
    int ok = 0;
    HRESULT why = CoCreateInstance(&CLSID_Location, NULL, CLSCTX_INPROC_SERVER, &IID_ILocation, (void **)&l);
    if (SUCCEEDED(why)) {
        why = ILocation_RequestPermissions(l, window_of(NULL), &kind, 1, TRUE);
        for (int k = 0; k < 24 && !ok && why != E_ACCESSDENIED; k++) {
            if (SUCCEEDED(why = ILocation_GetReport(l, &IID_ILatLongReport, &r)) && SUCCEEDED(ILocationReport_QueryInterface(r, &IID_ILatLongReport, (void **)&p)))
                ok = SUCCEEDED(ILatLongReport_GetLatitude(p, &x)) && SUCCEEDED(ILatLongReport_GetLongitude(p, &y));
            if (p) ILatLongReport_Release(p), p = NULL;
            if (r) ILocationReport_Release(r), r = NULL;
            if (!ok) Sleep(500);
        }
        ILocation_Release(l);
    }
    if (ok) sayf(L"place\x1f%.7f\x1f%.7f", x, y);
    else say(why == E_ACCESSDENIED ? L"place\x1f" L"denied" : L"place");
    CoUninitialize();
    return 0;
}

// Lines from the engine.

static void obey(char *line) {
    struct asked q = { 0 };
    q.all = bl_wide(line);
    for (wchar_t *at = q.all; q.n < 8;) {
        q.f[q.n++] = at;
        at = wcschr(at, 0x1f);
        if (!at) break;
        *at++ = 0;
    }
    for (int i = 0; i < q.n; i++) for (wchar_t *c = q.f[i]; *c; c++) if (*c == 0x1e) *c = '\n';
    const wchar_t *what = q.f[0];
    LPTHREAD_START_ROUTINE slow = !wcscmp(what, L"choose") && q.n > 6 ? choose : !wcscmp(what, L"colour") && q.n > 2 ? colour : !wcscmp(what, L"locate") ? locate : NULL;
    if (slow) {
        struct asked *copy = malloc(sizeof q);
        *copy = q;
        CloseHandle(CreateThread(NULL, 0, slow, copy, 0, NULL));
        return;
    }
    if (!wcscmp(what, L"tray") && q.n > 5) { // tray on tip icon show quit
        if (*q.f[1] == '1') {
            HICON old = tray_icon;
            tray_icon = *q.f[3] ? picture_icon(q.f[3], GetSystemMetrics(SM_CXSMICON) * 2) : NULL;
            wcsncpy(tray.szTip, q.f[2], 127);
            for (int i = 0; i < 2; i++) { free(words[i]); words[i] = _wcsdup(q.f[4 + i]); }
            if (!tray_on) tray_on = 1;
            tray_set();
            if (old) DestroyIcon(old);
        } else if (tray_on) { Shell_NotifyIconW(NIM_DELETE, &tray); tray_on = 0; }
    } else if (!wcscmp(what, L"badge") && q.n > 1) badge(_wtoi(q.f[1]));
    else if (!wcscmp(what, L"note") && q.n > 2) { if (!show_note(q.f[1], q.f[2])) sayf(L"unshown\x1f%ls", q.f[1]); }
    else if (!wcscmp(what, L"close") && q.n > 1) close_note(q.f[1]);
    else if (!wcscmp(what, L"hotkeys") && q.n > 1) {
        UnregisterHotKey(window, HOT_FOCUS), UnregisterHotKey(window, HOT_COMMANDS);
        if (*q.f[1] == '1' && (!RegisterHotKey(window, HOT_FOCUS, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'B')
                || !RegisterHotKey(window, HOT_COMMANDS, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'J'))) {
            UnregisterHotKey(window, HOT_FOCUS), UnregisterHotKey(window, HOT_COMMANDS);
            say(L"nohotkeys");
        }
    } else if (!wcscmp(what, L"above") && q.n > 1) {
        HWND h = window_of(q.f[1]);
        if (h) SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    free(q.all);
}
static LRESULT CALLBACK on_message(HWND h, UINT m, WPARAM w, LPARAM l) {
    static int was = -1;
    if (was < 0) was = dark();
    if (m == WM_LINE) { obey((char *)l); free((char *)l); return 0; }
    if (m == WM_TRAY) {
        if (LOWORD(l) == NIN_SELECT || LOWORD(l) == NIN_KEYSELECT) { let_forward(); say(L"menu\x1fshow"); }
        if (LOWORD(l) == WM_CONTEXTMENU) tray_menu();
        return 0;
    }
    if (m == WM_HOTKEY) { let_forward(); say(w == HOT_FOCUS ? L"hotkey\x1f" L"focus" : L"hotkey\x1f" L"commands"); return 0; }
    if (m == WM_SETTINGCHANGE && was != dark()) { was = !was; say(was ? L"scheme\x1f" L"1" : L"scheme\x1f" L"0"); }
    if (m == WM_TIMER && w == NEW_WINDOW) { KillTimer(h, w); if (badge_count) badge(badge_count); return 0; }
    if (m == WM_ENDSESSION && w) say(L"menu\x1fquit");
    // Explorer started again without our icon.
    if (m == taskbar_made && m && tray_on) { tray_on = 1; tray_set(); }
    return DefWindowProcW(h, m, w, l);
}
static DWORD WINAPI reader(void *data) {
    (void)data;
    size_t have = 0, room = 65536;
    char *b = malloc(room);
    int64_t n;
    while ((n = recv_(ours, b + have, room - have - 1, 0)) > 0) {
        have += (size_t)n;
        char *from = b, *end;
        b[have] = 0;
        while ((end = strchr(from, '\n'))) { *end = 0; PostMessageW(window, WM_LINE, 0, (LPARAM)_strdup(from)); from = end + 1; }
        have -= (size_t)(from - b);
        memmove(b, from, have);
        if (have + 1 >= room) b = realloc(b, room *= 2);
    }
    PostMessageW(window, WM_QUIT, 0, 0);
    return 0;
}
static HANDLE started;
static DWORD WINAPI desk(void *data) {
    (void)data;
    RoInitialize(RO_INIT_SINGLETHREADED);
    introduce();
    WNDCLASSW c = { .lpfnWndProc = on_message, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"BleeperDesk" };
    RegisterClassW(&c);
    taskbar_made = RegisterWindowMessageW(L"TaskbarCreated");
    own_icon = default_icon(32);
    // Hidden, but a real window: message-only ones miss broadcasts.
    window = CreateWindowExW(WS_EX_TOOLWINDOW, c.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, NULL, NULL, c.hInstance, NULL);
    CloseHandle(CreateThread(NULL, 65536, reader, NULL, 0, NULL));
    SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, NULL, appeared, parent(), 0, WINEVENT_OUTOFCONTEXT);
    SetEvent(started);
    say(dark() ? L"scheme\x1f" L"1" : L"scheme\x1f" L"0");
    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    if (tray_on) Shell_NotifyIconW(NIM_DELETE, &tray);
    return 0;
}
static HANDLE desk_thread;
int bl_desk_open(void) {
    int ends[2];
    if (ours >= 0 || socketpair(1, 1, 0, ends)) return -1;
    ours = ends[1];
    started = CreateEventW(NULL, TRUE, FALSE, NULL);
    desk_thread = CreateThread(NULL, 0, desk, NULL, 0, NULL);
    WaitForSingleObject(started, 5000);
    return ends[0];
}
/// Waits until the tray icon is gone. The socket has been closed by now.
int bl_desk_end(void) { return desk_thread && WaitForSingleObject(desk_thread, 2000) == WAIT_OBJECT_0; }

// Answers at once.

int bl_forward(void) { return AllowSetForegroundWindow(ASFW_ANY); }
int bl_dark(void) { return dark(); }
/// Opens a file or link in the program meant for it.
int bl_open(const char *what) {
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    wchar_t *w = bl_wide(what);
    if (w[0] && w[1] == ':') for (wchar_t *c = w; *c; c++) if (*c == '/') *c = '\\';
    let_forward();
    int ok = (INT_PTR)ShellExecuteW(NULL, NULL, w, NULL, NULL, SW_SHOWNORMAL) > 32;
    free(w);
    return ok;
}
#define RUN L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
int bl_autostart(void) { return RegGetValueW(HKEY_CURRENT_USER, RUN, APP, RRF_RT_REG_SZ, NULL, NULL, NULL) == ERROR_SUCCESS; }
int bl_set_autostart(const char *program) {
    if (!*program) { LSTATUS s = RegDeleteKeyValueW(HKEY_CURRENT_USER, RUN, APP); return s == ERROR_SUCCESS || s == ERROR_FILE_NOT_FOUND; }
    wchar_t *w = bl_wide(program), line[1024];
    for (wchar_t *c = w; *c; c++) if (*c == '/') *c = '\\';
    int n = swprintf(line, 1024, L"\"%ls\"", w);
    free(w);
    return n > 0 && RegSetKeyValueW(HKEY_CURRENT_USER, RUN, APP, REG_SZ, line, (DWORD)(n + 1) * sizeof(wchar_t)) == ERROR_SUCCESS;
}
/// A folder Windows names: 0 downloads, 1 local data, 2 temporary files.
int bl_folder(int which, char *out, size_t room) {
    wchar_t *w = NULL, temp[MAX_PATH + 1];
    if (which == 2) { if (!GetTempPathW(MAX_PATH + 1, temp)) return 0; w = temp; }
    else if (FAILED(SHGetKnownFolderPath(which ? &FOLDERID_LocalAppData : &FOLDERID_Downloads, KF_FLAG_DEFAULT, NULL, &w))) return 0;
    slashes(w);
    size_t n = wcslen(w);
    if (n && w[n - 1] == '/') w[n - 1] = 0;
    int ok = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)room, NULL, NULL);
    if (w != temp) CoTaskMemFree(w);
    return ok;
}
/// The time zone by its IANA name, which Windows' copy of ICU knows.
int bl_zone(char *out, size_t room) {
    HMODULE icu = LoadLibraryExW(L"icu.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    int32_t (*zone)(wchar_t *, int32_t, int *) = icu ? (void *)GetProcAddress(icu, "ucal_getDefaultTimeZone") : NULL;
    wchar_t w[128];
    int why = 0;
    if (!zone || zone(w, 128, &why) <= 0 || why > 0) return 0;
    return WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)room, NULL, NULL);
}

static int clipboard(void) { for (int k = 0; k < 10; k++) { if (OpenClipboard(window)) return 1; Sleep(20); } return 0; }
static void put(UINT kind, const void *data, size_t n) {
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, n);
    memcpy(GlobalLock(g), data, n);
    GlobalUnlock(g);
    if (!SetClipboardData(kind, g)) GlobalFree(g);
}
/// Copies text. A secret stays out of the clipboard's history.
int bl_copy_text(const char *s, int secret) {
    if (!clipboard()) return 0;
    wchar_t *w = bl_wide(s);
    DWORD no = 0;
    EmptyClipboard();
    put(CF_UNICODETEXT, w, (wcslen(w) + 1) * sizeof *w);
    if (secret) {
        put(RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing"), &no, sizeof no);
        put(RegisterClipboardFormatW(L"CanIncludeInClipboardHistory"), &no, sizeof no);
        put(RegisterClipboardFormatW(L"CanUploadToCloudClipboard"), &no, sizeof no);
    }
    CloseClipboard();
    free(w);
    return 1;
}
/// Empties the clipboard if it still holds this text.
int bl_drop_text(const char *s) {
    if (!clipboard()) return 0;
    wchar_t *w = bl_wide(s);
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    const wchar_t *have = h ? GlobalLock(h) : NULL;
    int same = have && !wcscmp(have, w);
    if (have) GlobalUnlock(h);
    if (same) EmptyClipboard();
    CloseClipboard();
    free(w);
    return same;
}
static int save_png(IWICImagingFactory *f, IWICBitmapSource *from, const wchar_t *path) {
    IWICStream *out = NULL;
    IWICBitmapEncoder *e = NULL;
    IWICBitmapFrameEncode *frame = NULL;
    int ok = SUCCEEDED(IWICImagingFactory_CreateStream(f, &out)) && SUCCEEDED(IWICStream_InitializeFromFilename(out, path, GENERIC_WRITE))
        && SUCCEEDED(IWICImagingFactory_CreateEncoder(f, &GUID_ContainerFormatPng, NULL, &e))
        && SUCCEEDED(IWICBitmapEncoder_Initialize(e, (IStream *)out, WICBitmapEncoderNoCache)) && SUCCEEDED(IWICBitmapEncoder_CreateNewFrame(e, &frame, NULL))
        && SUCCEEDED(IWICBitmapFrameEncode_Initialize(frame, NULL)) && SUCCEEDED(IWICBitmapFrameEncode_WriteSource(frame, from, NULL))
        && SUCCEEDED(IWICBitmapFrameEncode_Commit(frame)) && SUCCEEDED(IWICBitmapEncoder_Commit(e));
    if (frame) IWICBitmapFrameEncode_Release(frame);
    if (e) IWICBitmapEncoder_Release(e);
    if (out) IWICStream_Release(out);
    return ok;
}
/// The files on the clipboard, one per line, or the page it holds.
int bl_paste_text(int html, char *out, size_t room) {
    size_t n = 0;
    if (!room || !clipboard()) return 0;
    HANDLE h = GetClipboardData(html ? RegisterClipboardFormatW(L"HTML Format") : CF_HDROP);
    if (h && html) {
        const char *s = GlobalLock(h);
        if (s) { n = strnlen(s, min(GlobalSize(h), room - 1)); memcpy(out, s, n); GlobalUnlock(h); }
    } else if (h) {
        for (UINT i = 0, count = DragQueryFileW(h, 0xffffffff, NULL, 0); i < count; i++) {
            UINT len = DragQueryFileW(h, i, NULL, 0) + 1;
            wchar_t *w = calloc(len, sizeof *w);
            DragQueryFileW(h, i, w, len);
            char *s = bl_utf8(w);
            size_t some = strlen(s);
            if (n + some + 2 <= room) { memcpy(out + n, s, some); n += some; out[n++] = '\n'; }
            free(s), free(w);
        }
    }
    CloseClipboard();
    out[n] = 0;
    return n > 0;
}
/// Puts a file itself on the clipboard.
int bl_copy_file(const char *path) {
    wchar_t *w = bl_wide(path);
    size_t n = (wcslen(w) + 2) * sizeof *w; // the list ends with an empty name
    for (wchar_t *c = w; *c; c++) if (*c == '/') *c = '\\';
    DROPFILES *d = calloc(1, sizeof *d + n);
    d->pFiles = sizeof *d;
    d->fWide = TRUE;
    memcpy(d + 1, w, n - sizeof *w);
    int ok = clipboard();
    if (ok) { EmptyClipboard(); put(CF_HDROP, d, sizeof *d + n); CloseClipboard(); }
    free(d), free(w);
    return ok;
}
/// Writes the clipboard's picture to a file: a GIF as it is, or a PNG.
int bl_paste_picture(const char *path, int gif) {
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (!clipboard()) return 0;
    wchar_t *w = bl_wide(path);
    int ok = 0;
    HANDLE h = GetClipboardData(RegisterClipboardFormatW(gif ? L"image/gif" : L"PNG"));
    void *data = h ? GlobalLock(h) : NULL;
    if (data) {
        HANDLE file = CreateFileW(w, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        DWORD n = 0;
        ok = file != INVALID_HANDLE_VALUE && WriteFile(file, data, (DWORD)GlobalSize(h), &n, NULL) && n;
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        GlobalUnlock(h);
    } else if (!gif && (h = GetClipboardData(CF_BITMAP))) {
        IWICImagingFactory *f = wic();
        IWICBitmap *b = NULL;
        ok = f && SUCCEEDED(IWICImagingFactory_CreateBitmapFromHBITMAP(f, h, NULL, WICBitmapIgnoreAlpha, &b)) && save_png(f, (IWICBitmapSource *)b, w);
        if (b) IWICBitmap_Release(b);
        if (f) IWICImagingFactory_Release(f);
    }
    CloseClipboard();
    free(w);
    return ok;
}
/// Puts a PNG file on the clipboard, also as the plain bitmap old programs take.
int bl_copy_picture(const char *path) {
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    wchar_t *w = bl_wide(path);
    IWICImagingFactory *f = wic();
    IWICBitmapDecoder *d = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *c = NULL;
    UINT x = 0, y = 0;
    char *dib = NULL;
    size_t n = 0;
    if (f && SUCCEEDED(IWICImagingFactory_CreateDecoderFromFilename(f, w, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d))
        && SUCCEEDED(IWICBitmapDecoder_GetFrame(d, 0, &frame)) && SUCCEEDED(IWICImagingFactory_CreateFormatConverter(f, &c))
        && SUCCEEDED(IWICFormatConverter_Initialize(c, (IWICBitmapSource *)frame, &GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, NULL, 0,
            WICBitmapPaletteTypeCustom)) && SUCCEEDED(IWICFormatConverter_GetSize(c, &x, &y)) && (uint64_t)x * y < 1 << 28) {
        n = sizeof(BITMAPV5HEADER) + (size_t)x * y * 4;
        dib = calloc(1, n);
        *(BITMAPV5HEADER *)dib = (BITMAPV5HEADER){ .bV5Size = sizeof(BITMAPV5HEADER), .bV5Width = (LONG)x, .bV5Height = (LONG)y, .bV5Planes = 1, .bV5BitCount = 32,
            .bV5Compression = BI_BITFIELDS, .bV5RedMask = 0xff0000, .bV5GreenMask = 0xff00, .bV5BlueMask = 0xff, .bV5AlphaMask = 0xff000000,
            .bV5CSType = LCS_sRGB };
        char *rows = dib + sizeof(BITMAPV5HEADER);
        for (UINT k = 0; k < y; k++) { // bottom row first
            WICRect r = { 0, (INT)(y - 1 - k), (INT)x, 1 };
            IWICFormatConverter_CopyPixels(c, &r, x * 4, x * 4, (BYTE *)rows + (size_t)k * x * 4);
        }
    }
    if (c) IWICFormatConverter_Release(c);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (d) IWICBitmapDecoder_Release(d);
    if (f) IWICImagingFactory_Release(f);
    int ok = dib && clipboard();
    if (ok) {
        EmptyClipboard();
        HANDLE file = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        DWORD size = file == INVALID_HANDLE_VALUE ? 0 : GetFileSize(file, NULL), got = 0;
        char *png = size ? malloc(size) : NULL;
        if (png && ReadFile(file, png, size, &got, NULL) && got == size) put(RegisterClipboardFormatW(L"PNG"), png, size);
        free(png);
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        put(CF_DIBV5, dib, n);
        CloseClipboard();
    }
    free(dib), free(w);
    return ok;
}

// Spelling, by Windows' own checker, behind the calls of the enchant library.

void *enchant_broker_init(void) {
    ISpellCheckerFactory *f = NULL;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    CoCreateInstance(&CLSID_SpellCheckerFactory, NULL, CLSCTX_INPROC_SERVER, &IID_ISpellCheckerFactory, (void **)&f);
    return f;
}
void *enchant_broker_request_dict(ISpellCheckerFactory *f, const char *tag) {
    ISpellChecker *c = NULL;
    BOOL has = FALSE;
    wchar_t *w = bl_wide(tag), own[LOCALE_NAME_MAX_LENGTH];
    for (wchar_t *k = w; *k; k++) if (*k == '_') *k = '-';
    // An empty name asks for the user's language.
    if (!*w && GetUserDefaultLocaleName(own, LOCALE_NAME_MAX_LENGTH)) { free(w); w = _wcsdup(own); }
    if (SUCCEEDED(ISpellCheckerFactory_IsSupported(f, w, &has)) && has) ISpellCheckerFactory_CreateSpellChecker(f, w, &c);
    free(w);
    return c;
}
static wchar_t *word_of(const char *s, size_t n) {
    char *z = malloc(n + 1);
    memcpy(z, s, n);
    z[n] = 0;
    wchar_t *w = bl_wide(z);
    free(z);
    return w;
}
int enchant_dict_check(ISpellChecker *c, const char *s, size_t n) {
    IEnumSpellingError *all = NULL;
    ISpellingError *one = NULL;
    wchar_t *w = word_of(s, n);
    int bad = 0;
    if (SUCCEEDED(ISpellChecker_Check(c, w, &all))) {
        bad = IEnumSpellingError_Next(all, &one) == S_OK;
        if (one) ISpellingError_Release(one);
        IEnumSpellingError_Release(all);
    }
    free(w);
    return bad;
}
char **enchant_dict_suggest(ISpellChecker *c, const char *s, size_t n, size_t *count) {
    IEnumString *all = NULL;
    wchar_t *w = word_of(s, n), *one = NULL;
    char **out = calloc(17, sizeof *out);
    size_t k = 0;
    if (SUCCEEDED(ISpellChecker_Suggest(c, w, &all))) {
        while (k < 16 && IEnumString_Next(all, 1, &one, NULL) == S_OK) { out[k++] = bl_utf8(one); CoTaskMemFree(one); }
        IEnumString_Release(all);
    }
    free(w);
    *count = k;
    return out;
}
void enchant_dict_free_string_list(ISpellChecker *c, char **list) { (void)c; for (char **s = list; *s; s++) free(*s); free(list); }
