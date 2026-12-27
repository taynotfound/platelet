// start.exe: what run.sh and a few programs of the desktop are on Linux, for Windows.
//
//   start FOLDER                         runs the web engine for the browser that waits behind the file `s` in FOLDER
//   start open WHAT                      hands a link or a file to the program Windows has for it
//   start detach [-p PROFILE] PROGRAM .. starts a program that outlives this one
//   start choose                         asks for a file to open, and prints its path
//
// The engine is Electron with ../media/main.js, which finds the browser by the file `s` by itself. This program gives
// it what it needs and ends it, whatever happens to the browser: all of its processes are in one job, which goes when
// this program does.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <winioctl.h>
#include <tlhelp32.h>

enum { PATH_ROOM = 2048, LINE_ROOM = 32768 };
// Ten pictures of 4096 by 2304, as main.js lays them out.
static const LONGLONG FRAME_BYTES = 4096LL * 2304 * 4 * 10;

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

// The browser that started this program, to see when it ends.
static HANDLE browser(void) {
    HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0), found = NULL;
    if (all == INVALID_HANDLE_VALUE) return NULL;
    PROCESSENTRY32W p = { .dwSize = sizeof p };
    for (BOOL more = Process32FirstW(all, &p); more && !found; more = Process32NextW(all, &p))
        if (p.th32ProcessID == GetCurrentProcessId()) { found = OpenProcess(SYNCHRONIZE, FALSE, p.th32ParentProcessID); break; }
    CloseHandle(all);
    return found;
}

static int run_engine(const wchar_t *folder) {
    wchar_t home[PATH_ROOM], program[PATH_ROOM], script[PATH_ROOM];
    static wchar_t line[LINE_ROOM];
    if (!here(home) || !make_frames(folder)) return 1;
    swprintf(program, PATH_ROOM, L"%ls\\electron\\electron.exe", home);
    swprintf(script, PATH_ROOM, L"%ls\\media", home);
    tell_way(folder);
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

    // The engine goes by itself once the browser has hung up. If the browser is gone, it has a moment for that: it may
    // still have sites to forget.
    HANDLE either[2] = { p.hProcess, browser() };
    if (WaitForMultipleObjects(either[1] ? 2 : 1, either, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) WaitForSingleObject(p.hProcess, 6000);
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
