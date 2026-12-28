// The Unix calls Bleeper's programs are written against, on Windows. Sockets are
// Winsock handles that never block by themselves, files are C runtime descriptors
// marked with FILE_BIT, and a child's pipes are pumped into a socket so that one
// poll waits for everything. Constants are Linux's, as the callers pass them.
#include <winsock2.h>
#include <afunix.h>
#include <windows.h>
#include <shobjidl.h>
#include <fcntl.h>
#include <io.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILE_BIT 0x40000000
enum { L_DONTWAIT = 64, L_IN = 1, L_OUT = 4, L_ERR = 8, L_HUP = 16, L_NVAL = 32 };

// Our functions carry Winsock's names, so the originals are looked up.
static struct {
    int(WSAAPI *bind)(SOCKET, const struct sockaddr *, int);
    int(WSAAPI *connect)(SOCKET, const struct sockaddr *, int);
    int(WSAAPI *listen)(SOCKET, int);
    int(WSAAPI *shutdown)(SOCKET, int);
    int(WSAAPI *recv)(SOCKET, char *, int, int);
    int(WSAAPI *send)(SOCKET, const char *, int, int);
    SOCKET(WSAAPI *accept)(SOCKET, struct sockaddr *, int *);
} ws;
static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK begin(PINIT_ONCE o, void *a, void **b) {
    (void)o, (void)a, (void)b;
    WSADATA d;
    WSAStartup(MAKEWORD(2, 2), &d);
    HMODULE m = GetModuleHandleW(L"ws2_32.dll");
    ws.bind = (void *)GetProcAddress(m, "bind");
    ws.connect = (void *)GetProcAddress(m, "connect");
    ws.listen = (void *)GetProcAddress(m, "listen");
    ws.shutdown = (void *)GetProcAddress(m, "shutdown");
    ws.recv = (void *)GetProcAddress(m, "recv");
    ws.send = (void *)GetProcAddress(m, "send");
    ws.accept = (void *)GetProcAddress(m, "accept");
    // Windows, the taskbar and the start menu's entry belong together by this name.
    SetCurrentProcessExplicitAppUserModelID(L"Bleeper");
    return TRUE;
}
static void ready(void) { InitOnceExecuteOnce(&once, begin, NULL, NULL); }

wchar_t *bl_wide(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = malloc(sizeof(wchar_t) * (size_t)(n > 0 ? n : 1));
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n); else w[0] = 0;
    return w;
}
char *bl_utf8(const wchar_t *w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = malloc((size_t)(n > 0 ? n : 1));
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL); else s[0] = 0;
    return s;
}

// Sockets.

static int free_running(SOCKET s) {
    if (s == INVALID_SOCKET) return -1;
    u_long on = 1;
    ioctlsocket(s, FIONBIO, &on);
    SetHandleInformation((HANDLE)s, HANDLE_FLAG_INHERIT, 0);
    return (int)s;
}
static int wait_one(SOCKET s, short what, int ms) {
    WSAPOLLFD p = { s, what, 0 };
    return WSAPoll(&p, 1, ms) > 0 ? p.revents : 0;
}
static SOCKET fresh(void) { ready(); return WSASocketW(AF_UNIX, SOCK_STREAM, 0, NULL, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT); }
static int address_of(struct sockaddr_un *to, const void *from, uint32_t len) {
    memset(to, 0, sizeof *to);
    memcpy(to, from, len < sizeof *to ? len : sizeof *to);
    to->sun_family = AF_UNIX;
    return sizeof *to;
}
int socket_(int domain, int kind, int protocol) __asm__("socket");
int socket_(int domain, int kind, int protocol) { (void)domain, (void)kind, (void)protocol; return (int)fresh(); }
// Callers pass (address, size_t) or (address, u32); both arrive in the same register.
int connect_(int fd, const void *address, uint64_t len) __asm__("connect");
int connect_(int fd, const void *address, uint64_t len) {
    struct sockaddr_un a;
    int n = address_of(&a, address, (uint32_t)len);
    if (ws.connect((SOCKET)fd, (struct sockaddr *)&a, n)) return -1;
    free_running((SOCKET)fd);
    return 0;
}
int bind_(int fd, const void *address, uint32_t len) __asm__("bind");
int bind_(int fd, const void *address, uint32_t len) {
    struct sockaddr_un a;
    int n = address_of(&a, address, len);
    return ws.bind((SOCKET)fd, (struct sockaddr *)&a, n) ? -1 : 0;
}
int listen_(int fd, int backlog) __asm__("listen");
int listen_(int fd, int backlog) {
    if (ws.listen((SOCKET)fd, backlog)) return -1;
    free_running((SOCKET)fd);
    return 0;
}
int accept4(int fd, void *address, void *len, int flags) {
    (void)address, (void)len, (void)flags;
    return fd < 0 ? -1 : free_running(ws.accept((SOCKET)fd, NULL, NULL));
}
int socketpair(int domain, int kind, int protocol, int *out) {
    (void)domain, (void)kind, (void)protocol;
    static volatile LONG serial;
    out[0] = out[1] = -1;
    char dir[MAX_PATH], *folder;
    wchar_t wide[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, wide)) return -1;
    folder = bl_utf8(wide);
    snprintf(dir, sizeof dir, "%sbl%lx-%lx.s", folder, GetCurrentProcessId(), InterlockedIncrement(&serial));
    free(folder);
    struct sockaddr_un a = { AF_UNIX, { 0 } };
    if (strlen(dir) >= sizeof a.sun_path) return -1;
    strcpy(a.sun_path, dir);
    wchar_t *name = bl_wide(dir);
    DeleteFileW(name);
    SOCKET door = fresh(), near_ = fresh(), far_ = INVALID_SOCKET;
    if (!ws.bind(door, (struct sockaddr *)&a, sizeof a) && !ws.listen(door, 1) && !ws.connect(near_, (struct sockaddr *)&a, sizeof a))
        far_ = ws.accept(door, NULL, NULL);
    closesocket(door);
    DeleteFileW(name);
    free(name);
    if (far_ == INVALID_SOCKET) { closesocket(near_); return -1; }
    out[0] = free_running(near_);
    out[1] = free_running(far_);
    return 0;
}

struct pump { SOCKET s; HANDLE pipe; };
static DWORD WINAPI pump_in(void *data) { // socket to pipe
    struct pump p = *(struct pump *)data;
    free(data);
    char *b = malloc(65536);
    for (;;) {
        int n = ws.recv(p.s, b, 65536, 0);
        if (n < 0 && WSAGetLastError() == WSAEWOULDBLOCK) { wait_one(p.s, POLLRDNORM, -1); continue; }
        if (n <= 0) break;
        DWORD at = 0, some = 0;
        while (at < (DWORD)n && WriteFile(p.pipe, b + at, (DWORD)n - at, &some, NULL)) at += some;
        if (at < (DWORD)n) break;
    }
    free(b);
    CloseHandle(p.pipe);
    closesocket(p.s);
    return 0;
}
static DWORD WINAPI pump_out(void *data) { // pipe to socket
    struct pump p = *(struct pump *)data;
    free(data);
    char *b = malloc(65536);
    DWORD n;
    while (ReadFile(p.pipe, b, 65536, &n, NULL)) {
        DWORD at = 0;
        while (at < n) {
            int some = ws.send(p.s, b + at, (int)(n - at), 0);
            if (some > 0) at += (DWORD)some;
            else if (WSAGetLastError() == WSAEWOULDBLOCK) wait_one(p.s, POLLWRNORM, -1);
            else goto end;
        }
    }
end:
    ws.shutdown(p.s, SD_SEND);
    free(b);
    CloseHandle(p.pipe);
    closesocket(p.s);
    return 0;
}
static SOCKET again(SOCKET s) {
    WSAPROTOCOL_INFOW info;
    if (WSADuplicateSocketW(s, GetCurrentProcessId(), &info)) return INVALID_SOCKET;
    SOCKET d = WSASocketW(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, &info, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    free_running(d);
    return d;
}
static void pump(LPTHREAD_START_ROUTINE how, SOCKET s, HANDLE pipe) {
    struct pump *p = malloc(sizeof *p);
    *p = (struct pump){ s, pipe };
    CloseHandle(CreateThread(NULL, 65536, how, p, 0, NULL));
}
// Descriptor 0 of a helper is its standard input and output as one socket.
static SOCKET standard = INVALID_SOCKET;
static INIT_ONCE standard_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK open_standard(PINIT_ONCE o, void *a, void **b) {
    (void)o, (void)a, (void)b;
    int ends[2];
    if (socketpair(1, 1, 0, ends)) return TRUE;
    pump(pump_out, again((SOCKET)ends[1]), GetStdHandle(STD_INPUT_HANDLE));
    pump(pump_in, (SOCKET)ends[1], GetStdHandle(STD_OUTPUT_HANDLE));
    standard = (SOCKET)ends[0];
    return TRUE;
}
static SOCKET sock(int fd) {
    ready();
    if (fd == 0) { InitOnceExecuteOnce(&standard_once, open_standard, NULL, NULL); return standard; }
    return fd < 0 ? INVALID_SOCKET : (SOCKET)fd;
}

int64_t recv_(int fd, void *to, size_t n, int flags) __asm__("recv");
int64_t recv_(int fd, void *to, size_t n, int flags) {
    SOCKET s = sock(fd);
    for (;;) {
        int got = ws.recv(s, to, n > 1 << 30 ? 1 << 30 : (int)n, 0);
        if (got >= 0) return got;
        // A peer that went away reads as an end, the way a Unix socket ends.
        if (WSAGetLastError() != WSAEWOULDBLOCK) return 0;
        if (flags & L_DONTWAIT) return -1;
        wait_one(s, POLLRDNORM, -1);
    }
}
int64_t send_(int fd, const void *from, size_t n, int flags) __asm__("send");
int64_t send_(int fd, const void *from, size_t n, int flags) {
    SOCKET s = sock(fd);
    for (;;) {
        int put = ws.send(s, from, n > 1 << 30 ? 1 << 30 : (int)n, 0);
        if (put >= 0) return put;
        if (WSAGetLastError() != WSAEWOULDBLOCK || flags & L_DONTWAIT) return -1;
        wait_one(s, POLLWRNORM, -1);
    }
}
int shutdown_(int fd, int how) __asm__("shutdown");
int shutdown_(int fd, int how) { return ws.shutdown(sock(fd), how) ? -1 : 0; }

struct wanted { int fd; short events, revents; };
int poll(struct wanted *all, uint64_t count, int ms) {
    WSAPOLLFD few[64], *p = count > 64 ? malloc(count * sizeof *p) : few;
    ULONG n = 0;
    ready();
    for (uint64_t i = 0; i < count; i++) {
        all[i].revents = 0;
        if (all[i].fd < 0) continue;
        p[n++] = (WSAPOLLFD){ sock(all[i].fd), (SHORT)((all[i].events & L_IN ? POLLRDNORM : 0) | (all[i].events & L_OUT ? POLLWRNORM : 0)), 0 };
    }
    int got = 0;
    if (!n) Sleep(ms < 0 ? INFINITE : (DWORD)ms);
    else if (WSAPoll(p, n, ms) > 0) {
        for (uint64_t i = 0, k = 0; i < count; i++) {
            if (all[i].fd < 0) continue;
            SHORT r = p[k++].revents;
            all[i].revents = (short)((r & POLLRDNORM ? L_IN : 0) | (r & POLLWRNORM ? L_OUT : 0) | (r & POLLERR ? L_ERR : 0) | (r & POLLHUP ? L_HUP : 0)
                | (r & POLLNVAL ? L_NVAL : 0));
            got += r != 0;
        }
    }
    if (p != few) free(p);
    return got;
}

// Files.

int open_(const char *path, int flags, unsigned mode) __asm__("open");
int open_(const char *path, int flags, unsigned mode) {
    (void)mode;
    int way = flags & 3, make = flags & 64, cut = flags & 512;
    wchar_t *w = bl_wide(path);
    DWORD access = way == 0 ? GENERIC_READ : way == 1 ? GENERIC_WRITE : GENERIC_READ | GENERIC_WRITE;
    // Files can be replaced and removed while someone reads them.
    HANDLE h = CreateFileW(w, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
        make ? cut ? CREATE_ALWAYS : OPEN_ALWAYS : cut ? TRUNCATE_EXISTING : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return -1;
    if (GetFileType(h) != FILE_TYPE_DISK) { CloseHandle(h); return -1; }
    int fd = _open_osfhandle((intptr_t)h, _O_BINARY | (way == 0 ? _O_RDONLY : 0));
    return fd < 0 ? -1 : fd | FILE_BIT;
}
int64_t read_(int fd, void *to, size_t n) __asm__("read");
int64_t read_(int fd, void *to, size_t n) { return _read(fd & ~FILE_BIT, to, n > 1 << 30 ? 1 << 30 : (unsigned)n); }
int64_t write_(int fd, const void *from, size_t n) __asm__("write");
int64_t write_(int fd, const void *from, size_t n) { return _write(fd & ~FILE_BIT, from, n > 1 << 30 ? 1 << 30 : (unsigned)n); }
int close_(int fd) __asm__("close");
int close_(int fd) {
    if (fd < 0) return -1;
    if (fd & FILE_BIT) return _close(fd & ~FILE_BIT);
    return fd == 0 || closesocket((SOCKET)fd) ? -1 : 0;
}
int flock(int fd, int how) {
    OVERLAPPED at = { 0 };
    HANDLE h = (HANDLE)_get_osfhandle(fd & ~FILE_BIT);
    return LockFileEx(h, (how & 2 ? LOCKFILE_EXCLUSIVE_LOCK : 0) | (how & 4 ? LOCKFILE_FAIL_IMMEDIATELY : 0), 0, 1, 0, &at) ? 0 : -1;
}
char *realpath(const char *path, char *out) {
    wchar_t *w = bl_wide(path), full[4096];
    HANDLE h = CreateFileW(w, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD n = GetFinalPathNameByHandleW(h, full, 4096, 0);
    CloseHandle(h);
    if (!n || n >= 4096) return NULL;
    wchar_t *at = full;
    if (!wcsncmp(at, L"\\\\?\\UNC\\", 8)) { at += 6; at[0] = '\\'; }
    else if (!wcsncmp(at, L"\\\\?\\", 4)) at += 4;
    for (wchar_t *c = at; *c; c++) if (*c == '\\') *c = '/';
    return WideCharToMultiByte(CP_UTF8, 0, at, -1, out, 4096, NULL, NULL) ? out : NULL;
}
int rename_(const char *from, const char *to) __asm__("rename");
int rename_(const char *from, const char *to) {
    wchar_t *a = bl_wide(from), *b = bl_wide(to);
    BOOL ok = MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED);
    free(a), free(b);
    return ok ? 0 : -1;
}
int rmdir_(const char *path) __asm__("rmdir");
int rmdir_(const char *path) { wchar_t *w = bl_wide(path); BOOL ok = RemoveDirectoryW(w); free(w); return ok ? 0 : -1; }
int mkdir_(const char *path, unsigned mode) __asm__("mkdir");
int mkdir_(const char *path, unsigned mode) { (void)mode; wchar_t *w = bl_wide(path); BOOL ok = CreateDirectoryW(w, NULL); free(w); return ok ? 0 : -1; }
// The profile's folders already belong to this user alone.
int chmod_(const char *path, unsigned mode) __asm__("chmod");
int chmod_(const char *path, unsigned mode) {
    (void)mode;
    wchar_t *w = bl_wide(path);
    DWORD a = GetFileAttributesW(w);
    free(w);
    return a == INVALID_FILE_ATTRIBUTES ? -1 : 0;
}
int memfd_create(const char *name, unsigned flags) { (void)name, (void)flags; return -1; }
unsigned getuid(void) { return 0; }
int getpid_(void) __asm__("getpid");
int getpid_(void) { return (int)GetCurrentProcessId(); }
int mallopt(int what, int value) { (void)what, (void)value; return 1; }
int malloc_trim(size_t keep) { (void)keep; _heapmin(); return 1; }
int madvise(void *at, size_t len, int how) { (void)at, (void)len, (void)how; return -1; }

// Programs.

struct actions { int fd; int nothing; char folder[240]; };
int posix_spawn_file_actions_init(struct actions *a) { memset(a, 0, sizeof *a); a->fd = -1; return 0; }
int posix_spawn_file_actions_adddup2(struct actions *a, int fd, int to) { (void)to; a->fd = fd; return 0; }
int posix_spawn_file_actions_addopen(struct actions *a, int fd, const char *path, int flags, unsigned mode) {
    (void)a, (void)fd, (void)path, (void)flags, (void)mode;
    return 0;
}
int posix_spawn_file_actions_addchdir_np(struct actions *a, const char *path) {
    if (strlen(path) >= sizeof a->folder) return -1;
    strcpy(a->folder, path);
    return 0;
}
int posix_spawn_file_actions_destroy(struct actions *a) { (void)a; return 0; }

static SRWLOCK lock = SRWLOCK_INIT;
static struct { int pid; HANDLE h; } kids[128];
static HANDLE kid(int pid, int forget) {
    HANDLE h = NULL;
    AcquireSRWLockExclusive(&lock);
    for (int i = 0; i < 128; i++) if (kids[i].h && kids[i].pid == pid) { h = kids[i].h; if (forget) kids[i].h = NULL; break; }
    ReleaseSRWLockExclusive(&lock);
    return h;
}
static wchar_t *quote(wchar_t *to, const wchar_t *s) {
    *to++ = '"';
    for (;; s++) {
        size_t slashes = 0;
        while (*s == '\\') s++, slashes++;
        if (!*s) { while (slashes--) *to++ = '\\', *to++ = '\\'; break; }
        if (*s == '"') { while (slashes--) *to++ = '\\', *to++ = '\\'; *to++ = '\\'; }
        else while (slashes--) *to++ = '\\';
        *to++ = *s;
    }
    *to++ = '"';
    return to;
}
int posix_spawnp(int *pid, const char *file, struct actions *a, void *attr, char *const *argv, char *const *env) {
    (void)attr;
    ready();
    wchar_t program[MAX_PATH * 4], *name = bl_wide(file);
    for (wchar_t *c = name; *c; c++) if (*c == '/') *c = '\\';
    BOOL found = SearchPathW(NULL, name, L".exe", MAX_PATH * 4, program, NULL) != 0;
    free(name);
    if (!found) return 2;
    size_t size = 1;
    for (int i = 0; argv[i]; i++) size += strlen(argv[i]) * 2 + 3;
    wchar_t *line = malloc(size * sizeof *line), *at = line;
    for (int i = 0; argv[i]; i++) {
        wchar_t *w = bl_wide(argv[i]);
        if (i) *at++ = ' ';
        at = quote(at, w);
        free(w);
    }
    *at = 0;
    size = 2;
    for (int i = 0; env[i]; i++) size += strlen(env[i]) + 1;
    wchar_t *vars = malloc(size * sizeof *vars), *v = vars;
    for (int i = 0; env[i]; i++) { int n = MultiByteToWideChar(CP_UTF8, 0, env[i], -1, v, (int)strlen(env[i]) + 1); if (n > 1) v += n; }
    if (v == vars) *v++ = 0;
    *v = 0;

    SECURITY_ATTRIBUTES open = { sizeof open, NULL, TRUE };
    HANDLE in_far = NULL, in_near = NULL, out_far = NULL, out_near = NULL, nowhere = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, &open, OPEN_EXISTING, 0, NULL);
    SOCKET one = INVALID_SOCKET, two = INVALID_SOCKET;
    if (a->fd >= 0) {
        CreatePipe(&in_far, &in_near, &open, 65536);
        CreatePipe(&out_near, &out_far, &open, 65536);
        SetHandleInformation(in_near, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(out_near, HANDLE_FLAG_INHERIT, 0);
        one = again((SOCKET)a->fd), two = again((SOCKET)a->fd);
    }
    // Only these three handles reach the child.
    HANDLE given[3] = { in_far ? in_far : nowhere, out_far ? out_far : nowhere, nowhere };
    SIZE_T room = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &room);
    STARTUPINFOEXW s = { .StartupInfo = { .cb = sizeof s, .dwFlags = STARTF_USESTDHANDLES, .hStdInput = given[0], .hStdOutput = given[1], .hStdError = nowhere },
        .lpAttributeList = malloc(room) };
    InitializeProcThreadAttributeList(s.lpAttributeList, 1, 0, &room);
    UpdateProcThreadAttribute(s.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, in_far ? given : &nowhere, in_far ? sizeof given : sizeof nowhere, NULL, NULL);
    wchar_t *folder = a->folder[0] ? bl_wide(a->folder) : NULL;
    PROCESS_INFORMATION p = { 0 };
    BOOL ok = CreateProcessW(program, line, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, vars, folder,
        &s.StartupInfo, &p);
    DeleteProcThreadAttributeList(s.lpAttributeList);
    free(s.lpAttributeList), free(line), free(vars), free(folder);
    CloseHandle(nowhere);
    if (in_far) CloseHandle(in_far), CloseHandle(out_far);
    if (!ok) {
        if (in_near) CloseHandle(in_near), CloseHandle(out_near), closesocket(one), closesocket(two);
        return 2;
    }
    if (in_near) pump(pump_in, one, in_near), pump(pump_out, two, out_near);
    CloseHandle(p.hThread);
    *pid = (int)p.dwProcessId;
    AcquireSRWLockExclusive(&lock);
    int i = 0;
    while (i < 128 && kids[i].h) i++;
    if (i < 128) kids[i].pid = *pid, kids[i].h = p.hProcess; else CloseHandle(p.hProcess);
    ReleaseSRWLockExclusive(&lock);
    return 0;
}
int waitpid(int pid, int *status, int options) {
    HANDLE h = kid(pid, 0);
    if (!h) return -1;
    if (WaitForSingleObject(h, options & 1 ? 0 : INFINITE) != WAIT_OBJECT_0) return 0;
    DWORD code = 1;
    GetExitCodeProcess(h, &code);
    if (status) *status = (int)(code > 255 ? 255 : code) << 8;
    kid(pid, 1);
    CloseHandle(h);
    return pid;
}
int kill(int pid, int signal) {
    HANDLE h = kid(pid, 0);
    return h && (!signal || TerminateProcess(h, 1)) ? 0 : -1;
}
