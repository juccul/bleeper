// Bleeper.exe on Windows. Every version has a folder of its own beside this
// program; the file `current` names the one to start. An update adds a folder
// and rewrites that file, so a version is never changed while it runs.
#include <windows.h>
#include <stdio.h>

static wchar_t root[4096], best[64];

static int has(const wchar_t *version) {
    wchar_t p[4400];
    swprintf(p, 4400, L"%s\\%s\\bin\\bleeper.exe", root, version);
    return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
}
static int numbers(const wchar_t *s, unsigned n[3]) { wchar_t rest; return swscanf(s, L"%5u.%5u.%5u%c", &n[0], &n[1], &n[2], &rest) == 3; }
// Without a usable `current` the newest whole version is started.
static void newest(void) {
    wchar_t p[4400];
    swprintf(p, 4400, L"%s\\*", root);
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW(p, &f);
    unsigned top[3] = { 0 };
    for (BOOL more = h != INVALID_HANDLE_VALUE; more; more = FindNextFileW(h, &f)) {
        unsigned n[3];
        if (!numbers(f.cFileName, n) || !has(f.cFileName)) continue;
        int k = n[0] == top[0] ? n[1] == top[1] ? 2 : 1 : 0;
        if (best[0] && n[k] <= top[k]) continue;
        memcpy(top, n, sizeof n);
        wcscpy_s(best, 64, f.cFileName);
    }
}
int main(void) {
    GetModuleFileNameW(NULL, root, 4096);
    *wcsrchr(root, L'\\') = 0;
    wchar_t p[4400];
    swprintf(p, 4400, L"%s\\current", root);
    HANDLE h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    char text[32] = { 0 };
    DWORD got = 0;
    unsigned n[3];
    if (h != INVALID_HANDLE_VALUE) ReadFile(h, text, 31, &got, NULL), CloseHandle(h);
    text[strcspn(text, " \r\n")] = 0;
    MultiByteToWideChar(CP_UTF8, 0, text, -1, best, 64);
    if (!numbers(best, n) || !has(best)) best[0] = 0, newest();
    // What was given to this program goes on as it is.
    const wchar_t *rest = GetCommandLineW();
    if (*rest == L'"') { rest = wcschr(rest + 1, L'"'); rest = rest ? rest + 1 : L""; } else rest += wcscspn(rest, L" \t");
    static wchar_t line[33000];
    swprintf(p, 4400, L"%s\\%s\\bin\\bleeper.exe", root, best);
    _snwprintf_s(line, 33000, _TRUNCATE, L"\"%s\"%s", p, rest);
    STARTUPINFOW s = { .cb = sizeof s };
    PROCESS_INFORMATION made;
    if (!best[0] || !CreateProcessW(p, line, NULL, NULL, FALSE, 0, NULL, NULL, &s, &made)) {
        MessageBoxW(NULL, L"Bleeper's files are missing. Install it again.", L"Bleeper", MB_ICONERROR);
        return 1;
    }
    AllowSetForegroundWindow(made.dwProcessId);
    return 0;
}
