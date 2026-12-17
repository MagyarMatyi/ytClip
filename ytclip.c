/*
 * ytclip.c - egyszerű Windows GUI YouTube klip-letöltő (C, Win32 API)
 *
 * Működés: a program a yt-dlp.exe-t hívja meg a háttérben a
 * --download-sections kapcsolóval, így csak a megadott időszakaszt tölti le.
 * Szükséges (az exe mellett vagy a PATH-ban):  yt-dlp.exe  és  ffmpeg.exe
 *
 * Fordítás (MinGW-w64):
 *   gcc -O2 -mwindows -o ytclip.exe ytclip.c -lshell32 -lole32
 * Fordítás (MSVC, Developer Command Prompt):
 *   cl /O2 ytclip.c user32.lib gdi32.lib shell32.lib ole32.lib /link /SUBSYSTEM:WINDOWS
 */
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#define ID_URL     101
#define ID_START   102
#define ID_END     103
#define ID_FOLDER  104
#define ID_BROWSE  105
#define ID_GO      106
#define ID_LOG     107

#define WM_LOGLINE (WM_APP + 1)
#define WM_DONE    (WM_APP + 2)

static HWND g_url, g_start, g_end, g_folder, g_go, g_log;
static HFONT g_font;

/* ---------- segédfüggvények ---------- */

static void append_log(const wchar_t *s)
{
    int len = GetWindowTextLengthW(g_log);
    SendMessageW(g_log, EM_SETSEL, len, len);
    SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)s);
    SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)L"\r\n");
}

static void trim(wchar_t *s)
{
    size_t n = wcslen(s), i = 0;
    while (n > 0 && iswspace(s[n - 1])) s[--n] = 0;
    while (s[i] && iswspace(s[i])) i++;
    if (i) memmove(s, s + i, (wcslen(s + i) + 1) * sizeof(wchar_t));
}

/* Idő ellenőrzése: SS, SS.mmm, MM:SS, HH:MM:SS (üres is lehet) */
static int valid_time(const wchar_t *t)
{
    int colons = 0;
    if (!*t) return 1;
    for (; *t; t++) {
        if (*t == L':') colons++;
        else if (!((*t >= L'0' && *t <= L'9') || *t == L'.')) return 0;
    }
    return colons <= 2;
}

/* ---------- háttérszál: yt-dlp futtatása ---------- */

static void emit_line(HWND hwnd, const char *buf, int len)
{
    if (len <= 0) return;
    int wl = MultiByteToWideChar(CP_UTF8, 0, buf, len, NULL, 0);
    wchar_t *w = (wchar_t *)malloc((wl + 1) * sizeof(wchar_t));
    if (!w) return;
    MultiByteToWideChar(CP_UTF8, 0, buf, len, w, wl);
    w[wl] = 0;
    PostMessageW(hwnd, WM_LOGLINE, 0, (LPARAM)w);   /* a fogadó felszabadítja */
}

typedef struct { HWND hwnd; wchar_t *cmd; } Job;

static DWORD WINAPI worker(LPVOID param)
{
    Job *job = (Job *)param;
    HWND hwnd = job->hwnd;
    DWORD exitCode = (DWORD)-1;

    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE rd = NULL, wr = NULL;
    if (!CreatePipe(&rd, &wr, &sa, 0)) goto done;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             &sa, OPEN_EXISTING, 0, NULL);

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof si);
    ZeroMemory(&pi, sizeof pi);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = nul;
    si.hStdOutput = wr;
    si.hStdError = wr;

    if (!CreateProcessW(NULL, job->cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                        NULL, NULL, &si, &pi)) {
        emit_line(hwnd, "HIBA: nem sikerult elinditani a yt-dlp.exe-t.\n"
                        "Tedd a yt-dlp.exe-t (es az ffmpeg.exe-t) a program melle, vagy a PATH-ba.", 
                  (int)strlen("HIBA: nem sikerult elinditani a yt-dlp.exe-t.\n"
                              "Tedd a yt-dlp.exe-t (es az ffmpeg.exe-t) a program melle, vagy a PATH-ba."));
        CloseHandle(rd); CloseHandle(wr);
        if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
        goto done;
    }
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);

    /* kimenet olvasása soronként (így a UTF-8 karakterek sem szakadnak szét) */
    {
        char chunk[1024], line[8192];
        int ll = 0;
        DWORD n;
        while (ReadFile(rd, chunk, sizeof chunk, &n, NULL) && n > 0) {
            for (DWORD i = 0; i < n; i++) {
                char c = chunk[i];
                if (c == '\n' || c == '\r') {
                    emit_line(hwnd, line, ll);
                    ll = 0;
                } else if (ll < (int)sizeof line - 1) {
                    line[ll++] = c;
                }
            }
        }
        emit_line(hwnd, line, ll);
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(rd);

done:
    free(job->cmd);
    free(job);
    PostMessageW(hwnd, WM_DONE, (WPARAM)exitCode, 0);
    return 0;
}

/* ---------- letöltés indítása ---------- */

static void start_download(HWND hwnd)
{
    wchar_t url[2048], st[64], en[64], folder[MAX_PATH];
    GetWindowTextW(g_url, url, 2048);
    GetWindowTextW(g_start, st, 64);
    GetWindowTextW(g_end, en, 64);
    GetWindowTextW(g_folder, folder, MAX_PATH);
    trim(url); trim(st); trim(en); trim(folder);

    /* végéről a perjelek levágása (különben a záró idézőjelet "escape-elné") */
    size_t fl = wcslen(folder);
    while (fl > 0 && (folder[fl - 1] == L'\\' || folder[fl - 1] == L'/')) folder[--fl] = 0;

    if (wcsncmp(url, L"http://", 7) != 0 && wcsncmp(url, L"https://", 8) != 0) {
        MessageBoxW(hwnd, L"Adj meg egy érvényes linket (http:// vagy https://).",
                    L"Hiba", MB_ICONWARNING);
        return;
    }
    if (wcschr(url, L'"') || wcschr(folder, L'"')) {
        MessageBoxW(hwnd, L"A link és a mappa nem tartalmazhat idézőjelet.",
                    L"Hiba", MB_ICONWARNING);
        return;
    }
    if (!valid_time(st) || !valid_time(en)) {
        MessageBoxW(hwnd, L"Az idő formátuma: SS, MM:SS vagy HH:MM:SS (pl. 1:23 vagy 00:01:23).",
                    L"Hiba", MB_ICONWARNING);
        return;
    }
    if (!folder[0]) {
        MessageBoxW(hwnd, L"Válassz célmappát.", L"Hiba", MB_ICONWARNING);
        return;
    }

    wchar_t section[200] = L"";
    if (st[0] || en[0])
        _snwprintf(section, 200, L" --download-sections \"*%s-%s\" --force-keyframes-at-cuts",
                   st[0] ? st : L"0", en[0] ? en : L"inf");

    size_t cap = 6000;
    wchar_t *cmd = (wchar_t *)malloc(cap * sizeof(wchar_t));
    if (!cmd) return;
    _snwprintf(cmd, cap,
        L"yt-dlp.exe --encoding utf-8 --newline --no-playlist --no-colors"
        L" -f \"bv*+ba/b\" --merge-output-format mp4%s"
        L" -P \"%s\" -o \"%%(title)s [%%(id)s].%%(ext)s\" \"%s\"",
        section, folder, url);
    cmd[cap - 1] = 0;

    Job *job = (Job *)malloc(sizeof *job);
    if (!job) { free(cmd); return; }
    job->hwnd = hwnd;
    job->cmd = cmd;

    SetWindowTextW(g_log, L"");
    append_log(L"Letöltés indul...");
    EnableWindow(g_go, FALSE);

    HANDLE th = CreateThread(NULL, 0, worker, job, 0, NULL);
    if (th) CloseHandle(th);
    else { free(cmd); free(job); EnableWindow(g_go, TRUE); }
}

static void browse_folder(HWND hwnd)
{
    BROWSEINFOW bi;
    ZeroMemory(&bi, sizeof bi);
    bi.hwndOwner = hwnd;
    bi.lpszTitle = L"Válaszd ki a célmappát";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
        wchar_t path[MAX_PATH];
        if (SHGetPathFromIDListW(pidl, path)) SetWindowTextW(g_folder, path);
        CoTaskMemFree(pidl);
    }
}

/* ---------- ablak ---------- */

static HWND make(HWND p, const wchar_t *cls, const wchar_t *txt, DWORD style, DWORD ex,
                 int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowExW(ex, cls, txt, WS_CHILD | WS_VISIBLE | style, x, y, w, h,
                             p, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE);
    return c;
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        g_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        DWORD EDIT = ES_AUTOHSCROLL | WS_TABSTOP;

        make(hwnd, L"STATIC", L"YouTube link:", 0, 0, 12, 14, 120, 18, 0);
        g_url = make(hwnd, L"EDIT", L"", EDIT, WS_EX_CLIENTEDGE, 12, 34, 596, 24, ID_URL);

        make(hwnd, L"STATIC", L"Kezdet (pl. 1:30):", 0, 0, 12, 72, 140, 18, 0);
        g_start = make(hwnd, L"EDIT", L"", EDIT, WS_EX_CLIENTEDGE, 12, 92, 140, 24, ID_START);
        make(hwnd, L"STATIC", L"Vég (pl. 2:45):", 0, 0, 172, 72, 140, 18, 0);
        g_end = make(hwnd, L"EDIT", L"", EDIT, WS_EX_CLIENTEDGE, 172, 92, 140, 24, ID_END);
        make(hwnd, L"STATIC", L"(üresen hagyva: az egész videó)", 0, 0, 330, 96, 280, 18, 0);

        make(hwnd, L"STATIC", L"Célmappa:", 0, 0, 12, 130, 120, 18, 0);
        g_folder = make(hwnd, L"EDIT", L"", EDIT, WS_EX_CLIENTEDGE, 12, 150, 506, 24, ID_FOLDER);
        make(hwnd, L"BUTTON", L"Tallózás...", BS_PUSHBUTTON | WS_TABSTOP, 0, 526, 149, 82, 26, ID_BROWSE);

        g_go = make(hwnd, L"BUTTON", L"Letöltés", BS_DEFPUSHBUTTON | WS_TABSTOP, 0, 12, 190, 596, 32, ID_GO);

        g_log = make(hwnd, L"EDIT", L"",
                     ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL, WS_EX_CLIENTEDGE,
                     12, 234, 596, 230, ID_LOG);

        wchar_t dl[MAX_PATH];
        if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROFILE, NULL, 0, dl))) {
            wcsncat(dl, L"\\Downloads", MAX_PATH - wcslen(dl) - 1);
            SetWindowTextW(g_folder, dl);
        }
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == ID_GO) start_download(hwnd);
        else if (LOWORD(wp) == ID_BROWSE) browse_folder(hwnd);
        return 0;
    case WM_LOGLINE:
        append_log((wchar_t *)lp);
        free((void *)lp);
        return 0;
    case WM_DONE:
        EnableWindow(g_go, TRUE);
        if (wp == 0) append_log(L"=== Kész! ===");
        else {
            wchar_t b[64];
            _snwprintf(b, 64, L"=== Hiba (kilépési kód: %d) ===", (int)wp);
            append_log(b);
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE hp, LPSTR cmd, int show)
{
    (void)hp; (void)cmd;
    CoInitialize(NULL);

    WNDCLASSW wc;
    ZeroMemory(&wc, sizeof wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"YtClipWnd";
    RegisterClassW(&wc);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r = { 0, 0, 620, 476 };
    AdjustWindowRect(&r, style, FALSE);
    HWND w = CreateWindowExW(0, wc.lpszClassName, L"YouTube klip letöltő", style,
                             CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                             NULL, NULL, hi, NULL);
    ShowWindow(w, show);
    UpdateWindow(w);

    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(w, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    CoUninitialize();
    return (int)m.wParam;
}
