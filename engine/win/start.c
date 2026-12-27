// start.exe: what run.sh and a few programs of the desktop are on Linux, for Windows.
//
//   start FOLDER                         runs the web engine for the browser that listens at the socket `s` in FOLDER
//   start open WHAT                      hands a link or a file to the program Windows has for it
//   start detach [-p PROFILE] PROGRAM .. starts a program that outlives this one
//   start choose                         asks for a file to open, and prints its path
//
// The engine is Electron with ../media/main.js. Node can only open named pipes on Windows, and Blood only Unix
// sockets, so this program sits between the two and passes the lines on. It also ends the engine, whatever happens
// to the browser: all of its processes are in one job, which goes when this program does.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>
#include <commdlg.h>
#include <sddl.h>
#include <shellapi.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <winioctl.h>

// afunix.h is not in every set of headers.
struct sockaddr_unix { ADDRESS_FAMILY family; char path[108]; };

enum { PATH_ROOM = 2048, LINE_ROOM = 32768 };
// Ten pictures of 4096 by 2304, as main.js lays them out.
static const LONGLONG FRAME_BYTES = 4096LL * 2304 * 4 * 10;

static SOCKET wire = INVALID_SOCKET;
static HANDLE tube = INVALID_HANDLE_VALUE;

// Adds one argument the way CommandLineToArgvW and the C runtime take it apart again.
static bool add_word(wchar_t *line, size_t room, const wchar_t *word) {
    size_t n = wcslen(line);
#define PUT(c) do { if (n + 2 > room) return false; line[n++] = (c); } while (0)
    if (n) PUT(L' ');
    PUT(L'"');
    for (const wchar_t *p = word;; p++) {
        size_t slashes = 0;
        while (*p == L'\\') { p++; slashes++; }
        // Before a quotation mark, and before the one that ends the word, each backslash counts twice.
        for (size_t i = 0; i < (!*p || *p == L'"' ? slashes * 2 : slashes); i++) PUT(L'\\');
        if (!*p) break;
        if (*p == L'"') PUT(L'\\');
        PUT(*p);
    }
    PUT(L'"');
#undef PUT
    line[n] = 0;
    return true;
}

static bool send_all(const char *p, int n) {
    while (n > 0) {
        int k = send(wire, p, n, 0);
        if (k <= 0) return false;
        p += k; n -= k;
    }
    return true;
}

// The pipe is read and written at the same time, so both have to be overlapped: otherwise one waits for the other.
static DWORD pipe_io(bool out, char *p, DWORD n) {
    OVERLAPPED o = { .hEvent = CreateEventW(NULL, TRUE, FALSE, NULL) };
    DWORD done = 0;
    if (!o.hEvent) return 0;
    BOOL ok = out ? WriteFile(tube, p, n, NULL, &o) : ReadFile(tube, p, n, NULL, &o);
    if (ok || GetLastError() == ERROR_IO_PENDING) { if (!GetOverlappedResult(tube, &o, &done, TRUE)) done = 0; }
    CloseHandle(o.hEvent);
    return done;
}

static DWORD WINAPI to_engine(void *unused) {
    (void)unused;
    static char part[65536];
    for (int n; (n = recv(wire, part, sizeof part, 0)) > 0;)
        for (DWORD at = 0; at < (DWORD)n;) {
            DWORD k = pipe_io(true, part + at, (DWORD)n - at);
            if (!k) return 0;
            at += k;
        }
    return 0;
}

static DWORD WINAPI to_browser(void *unused) {
    (void)unused;
    static char part[65536];
    for (DWORD n; (n = pipe_io(false, part, sizeof part)) > 0;) if (!send_all(part, (int)n)) break;
    return 0;
}

static bool connect_browser(const wchar_t *folder) {
    WSADATA w;
    struct sockaddr_unix to = { .family = AF_UNIX };
    char at[108];
    if (WSAStartup(MAKEWORD(2, 2), &w)) return false;
    int n = WideCharToMultiByte(CP_UTF8, 0, folder, -1, at, sizeof at, NULL, NULL);
    if (n <= 0 || snprintf(to.path, sizeof to.path, "%s/s", at) >= (int)sizeof to.path) return false;
    wire = socket(AF_UNIX, SOCK_STREAM, 0);
    return wire != INVALID_SOCKET && !connect(wire, (struct sockaddr *)&to, sizeof to);
}

// The pictures. The file is kept in memory where there is room, and what was never written takes no space.
static bool make_frames(const wchar_t *folder) {
    wchar_t at[PATH_ROOM];
    if (swprintf(at, PATH_ROOM, L"%ls/frames", folder) < 0) return false;
    HANDLE f = CreateFileW(at, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD got;
    (void)DeviceIoControl(f, FSCTL_SET_SPARSE, NULL, 0, NULL, 0, &got, NULL);
    LARGE_INTEGER end = { .QuadPart = FRAME_BYTES };
    bool ok = SetFilePointerEx(f, end, NULL, FILE_BEGIN) && SetEndOfFile(f);
    CloseHandle(f);
    return ok;
}

// A pipe with a name nobody can guess, for this user only and not from other computers.
static bool make_pipe(wchar_t *name, size_t room) {
    unsigned char r[16];
    if (BCryptGenRandom(NULL, r, sizeof r, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) return false;
    int n = swprintf(name, room, L"\\\\.\\pipe\\platelet-");
    for (size_t i = 0; i < sizeof r; i++) n += swprintf(name + n, room - (size_t)n, L"%02x", r[i]);
    SECURITY_ATTRIBUTES who = { .nLength = sizeof who };
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;OW)", SDDL_REVISION_1, &who.lpSecurityDescriptor, NULL)) return false;
    tube = CreateNamedPipeW(name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                            PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 16, 1 << 16, 0, &who);
    LocalFree(who.lpSecurityDescriptor);
    return tube != INVALID_HANDLE_VALUE;
}

static bool there(const wchar_t *name, wchar_t *out, DWORD room) {
    DWORD n = GetEnvironmentVariableW(name, out, room);
    return n && n < room;
}

// What the settings say about the way out has to hold from the first connection on.
static void tell_way(const wchar_t *folder) {
    wchar_t at[PATH_ROOM], base[PATH_ROOM], who[256];
    char line[4096];
    char way[4096] = "", names[4096] = "";
    bool named = there(L"PLATELET_PROFILE", who, 256);
    if (!there(L"XDG_CONFIG_HOME", base, PATH_ROOM) && !there(L"APPDATA", base, PATH_ROOM)) base[0] = 0;
    swprintf(at, PATH_ROOM, L"%ls/platelet%ls%ls/settings", base, named ? L"-" : L"", named ? who : L"");
    FILE *f = _wfopen(at, L"rb");
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "proxy ", 6)) strcpy(way, line + 6);
        if (!strncmp(line, "dns ", 4)) strcpy(names, line + 4);
    }
    if (f) fclose(f);
    // An extension handles the connection. The browser says where its relay is; until then nothing is to go out.
    swprintf(at, PATH_ROOM, L"%ls/way", folder);
    if (!way[0] && (f = _wfopen(at, L"rb"))) { size_t n = fread(way, 1, sizeof way - 1, f); way[n] = 0; way[strcspn(way, "\r\n")] = 0; fclose(f); }
    SetEnvironmentVariableA("PLATELET_PROXY", way[0] ? way : NULL);
    SetEnvironmentVariableA("PLATELET_DNS", names[0] ? names : NULL);
}

static bool here(wchar_t *out) {
    DWORD n = GetModuleFileNameW(NULL, out, PATH_ROOM);
    if (!n || n >= PATH_ROOM) return false;
    wchar_t *cut = wcsrchr(out, L'\\');
    if (!cut) return false;
    *cut = 0;
    return true;
}

// Ends this program, and with it the engine, if the engine no longer listens.
static DWORD WINAPI give_up(void *unused) {
    (void)unused;
    Sleep(8000);
    ExitProcess(0);
}

static int run_engine(const wchar_t *folder) {
    wchar_t home[PATH_ROOM], program[PATH_ROOM], script[PATH_ROOM], name[128];
    static wchar_t line[LINE_ROOM];
    if (!here(home) || !connect_browser(folder) || !make_frames(folder) || !make_pipe(name, 128)) return 1;
    swprintf(program, PATH_ROOM, L"%ls\\electron\\electron.exe", home);
    swprintf(script, PATH_ROOM, L"%ls\\media", home);
    tell_way(folder);
    SetEnvironmentVariableW(L"PLATELET_PIPE", name);
    // This would make Electron a plain Node.
    SetEnvironmentVariableW(L"ELECTRON_RUN_AS_NODE", NULL);
    if (!add_word(line, LINE_ROOM, program)) return 1;
    // Wine has nothing that Chromium could build its sandbox from, and it would not start. Windows always has it.
    if (GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") && !add_word(line, LINE_ROOM, L"--no-sandbox")) return 1;
    if (!add_word(line, LINE_ROOM, script) || !add_word(line, LINE_ROOM, folder)) return 1;

    HANDLE job = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION rule = { .BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE };
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &rule, sizeof rule)) return 1;
    STARTUPINFOW si = { .cb = sizeof si };
    PROCESS_INFORMATION p;
    if (!CreateProcessW(program, line, NULL, NULL, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, NULL, home, &si, &p)) return 1;
    if (!AssignProcessToJobObject(job, p.hProcess)) { TerminateProcess(p.hProcess, 1); return 1; }
    ResumeThread(p.hThread);

    OVERLAPPED o = { .hEvent = CreateEventW(NULL, TRUE, FALSE, NULL) };
    if (!ConnectNamedPipe(tube, &o) && GetLastError() == ERROR_IO_PENDING) {
        HANDLE either[2] = { o.hEvent, p.hProcess };
        if (WaitForMultipleObjects(2, either, FALSE, 60000) != WAIT_OBJECT_0) return 1;
    } else if (GetLastError() != ERROR_PIPE_CONNECTED) return 1;
    HANDLE ways[2] = { CreateThread(NULL, 0, to_engine, NULL, 0, NULL), CreateThread(NULL, 0, to_browser, NULL, 0, NULL) };
    if (!ways[0] || !ways[1]) return 1;
    // Whoever hangs up first: the engine may still forget sites after the browser has gone, and has a moment for it.
    if (WaitForMultipleObjects(2, ways, FALSE, INFINITE) == WAIT_OBJECT_0) {
        CreateThread(NULL, 0, give_up, NULL, 0, NULL);
        // Closing the pipe would lose what was said last.
        FlushFileBuffers(tube);
        CancelIoEx(tube, NULL);
        DisconnectNamedPipe(tube);
        WaitForSingleObject(p.hProcess, 6000);
    }
    return 0;
}

static int open_it(wchar_t *what) {
    // The browser writes its paths with plain strokes, which not every program takes.
    if (what[0] && what[1] == L':') for (wchar_t *p = what; *p; p++) if (*p == L'/') *p = L'\\';
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    SHELLEXECUTEINFOW s = { .cbSize = sizeof s, .fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI, .lpFile = what, .nShow = SW_SHOWNORMAL };
    return ShellExecuteExW(&s) ? 0 : 1;
}

static int detach(int n, wchar_t **words) {
    static wchar_t line[LINE_ROOM];
    if (n > 2 && !wcscmp(words[0], L"-p")) { SetEnvironmentVariableW(L"PLATELET_PROFILE", words[1]); n -= 2; words += 2; }
    if (n < 1) return 2;
    for (int i = 0; i < n; i++) if (!add_word(line, LINE_ROOM, words[i])) return 1;
    STARTUPINFOW si = { .cb = sizeof si };
    PROCESS_INFORMATION p;
    return CreateProcessW(words[0], line, NULL, NULL, FALSE, DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, NULL, NULL, &si, &p) ? 0 : 1;
}

static int choose(void) {
    static wchar_t path[LINE_ROOM];
    static char out[LINE_ROOM * 3];
    OPENFILENAMEW o = { .lStructSize = sizeof o, .lpstrFile = path, .nMaxFile = LINE_ROOM, .lpstrTitle = L"Open file",
        .lpstrFilter = L"Web pages, pictures and documents\0*.html;*.htm;*.xhtml;*.mhtml;*.svg;*.pdf;*.txt;*.md;*.png;*.jpg;*.jpeg;*.gif;*.webp;*.avif;*.mp4;*.webm;*.mp3;*.ogg\0All files\0*.*\0",
        .Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER };
    if (!GetOpenFileNameW(&o)) return 1;
    int n = WideCharToMultiByte(CP_UTF8, 0, path, -1, out, sizeof out, NULL, NULL);
    DWORD done;
    return n > 1 && WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), out, (DWORD)n - 1, &done, NULL) ? 0 : 1;
}

int WINAPI wWinMain(HINSTANCE a, HINSTANCE b, wchar_t *c, int d) {
    (void)a; (void)b; (void)c; (void)d;
    int n = 0;
    wchar_t **words = CommandLineToArgvW(GetCommandLineW(), &n);
    if (!words || n < 2) return 2;
    if (!wcscmp(words[1], L"open") && n == 3) return open_it(words[2]);
    if (!wcscmp(words[1], L"detach")) return detach(n - 2, words + 2);
    if (!wcscmp(words[1], L"choose") && n == 2) return choose();
    // The rest of what run.sh can do, such as fetching through a proxy, is not here yet.
    return n == 2 ? run_engine(words[1]) : 2;
}
