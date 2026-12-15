// TeKComps Punisher.exe: the one program the player starts (TeKComps, Dec 8, 2026; RecompLauncher rules).
//
// There is no separate installer. This program:
//  - plays: when the game is built (<data>\setup\built.json + <data>\game\The Punisher (TeKComps).exe), it starts the
//    game with the same arguments (e.g. --settings), waits for it and returns its exit code;
//  - sets up, the first time (or when Shift is held while it starts): asks for the player's own disc image (.iso or
//    .chd; or --game <path>), checks it (serial, game program, Redump), asks before downloading the compiler (size and
//    time shown), builds with a progress window, then plays;
//  - --prepare [--game <path>] [--data <dir>] [--allow-download] [...]: RecompLauncher's `prepare` step. No window,
//    never asks: it runs tools\installer\setup.py and passes its "progress 0.4 ..." lines and exit code through.
// <data> = RECOMPLAUNCHER_DATA, or --data, or <this program's folder>\recompdata. Nothing is written anywhere else.
// No admin rights (the manifest says asInvoker), no registry writes (it only reads the PC's CPU and graphics driver for
// the log), no update check (the game skips its own when
// RECOMPLAUNCHER=1).
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

static const wchar_t *kTitle = L"TeKComps: The Punisher";
static const wchar_t *kGameExe = L"The Punisher (TeKComps).exe";

static std::wstring g_install, g_data, g_python, g_setup;

// ---- small helpers ------------------------------------------------------------------------------------------------
// Dec 9 (v1.0.4): tests set TEK_MONITOR=<n> (and TEK_WINDOW_NO_FOCUS=1) for the game; the launcher's own boxes follow
// them too, so a test never puts a box on the main screen. Screen order is the game's: the main screen is 1, then the
// others as Windows lists them. Players never set these, and then nothing here runs.
static RECT g_testScreen{};
static bool g_testScreenSet = false, g_testNoFocus = false;
static HHOOK g_testHook = nullptr;

static BOOL CALLBACK addMonitor(HMONITOR m, HDC, LPRECT, LPARAM list)
{
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(m, &mi))
    {
        auto &v = *reinterpret_cast<std::vector<MONITORINFO> *>(list);
        if (mi.dwFlags & MONITORINFOF_PRIMARY)
            v.insert(v.begin(), mi);
        else
            v.push_back(mi);
    }
    return TRUE;
}

static LRESULT CALLBACK testWindowHook(int code, WPARAM w, LPARAM l)
{
    if (code == HCBT_ACTIVATE && g_testScreenSet)
    {
        HWND h = reinterpret_cast<HWND>(w);
        if (!GetParent(h) && !GetPropW(h, L"tekPlaced"))
        {
            SetPropW(h, L"tekPlaced", reinterpret_cast<HANDLE>(1));
            RECT wr;
            GetWindowRect(h, &wr);
            const int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
            SetWindowPos(h, nullptr, g_testScreen.left + (g_testScreen.right - g_testScreen.left - ww) / 2,
                         g_testScreen.top + (g_testScreen.bottom - g_testScreen.top - wh) / 2, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (g_testNoFocus)
            return 1; // not activated: it stays behind whatever has the focus
    }
    return CallNextHookEx(g_testHook, code, w, l);
}

static void placeTestWindows()
{
    wchar_t v[16];
    if (GetEnvironmentVariableW(L"TEK_WINDOW_NO_FOCUS", v, 16) && v[0] && v[0] != L'0')
        g_testNoFocus = true;
    if (GetEnvironmentVariableW(L"TEK_MONITOR", v, 16) && v[0])
    {
        std::vector<MONITORINFO> screens;
        EnumDisplayMonitors(nullptr, nullptr, addMonitor, reinterpret_cast<LPARAM>(&screens));
        const int n = _wtoi(v) - 1;
        if (n >= 0 && n < (int)screens.size())
        {
            g_testScreen = screens[n].rcWork;
            g_testScreenSet = true;
        }
    }
    if (g_testScreenSet || g_testNoFocus)
        g_testHook = SetWindowsHookExW(WH_CBT, testWindowHook, nullptr, GetCurrentThreadId());
}

// v1.0.11 (Dec 15, 2026): players' first-start boxes (pick the disc image, the one-time build, the questions) opened on
// the main screen even when the game plays on another one (README Known issues). Now they go where the game goes: the
// game's own screen setting (settings.toml "monitor", older "screen"), or on a first start (no settings yet) the
// screen the mouse is on (where the player started it). The tests' TEK_MONITOR still wins. Nothing moves on one screen.
static void placePlayerWindows(const std::wstring &settingsFile)
{
    if (g_testScreenSet)
        return;
    std::vector<MONITORINFO> screens;
    EnumDisplayMonitors(nullptr, nullptr, addMonitor, reinterpret_cast<LPARAM>(&screens));
    if (screens.size() < 2)
        return;
    int want = 0; // 1-based, the game's order (main screen first)
    if (FILE *f = _wfopen(settingsFile.c_str(), L"rb"))
    {
        char line[512];
        while (fgets(line, sizeof(line), f))
        {
            const char *q = line;
            while (*q == ' ' || *q == '\t')
                ++q;
            for (const char *key : {"monitor", "screen"})
            {
                const size_t n = strlen(key);
                if (strncmp(q, key, n) == 0 && (q[n] == ' ' || q[n] == '=' || q[n] == '\t'))
                {
                    const char *e = strchr(q, '=');
                    if (e && !want)
                        want = atoi(e + 1);
                }
            }
        }
        fclose(f);
    }
    if (want < 1)
    {
        POINT pt{};
        GetCursorPos(&pt);
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY), &mi))
            for (size_t i = 0; i < screens.size(); ++i)
                if (EqualRect(&screens[i].rcMonitor, &mi.rcMonitor))
                    want = (int)i + 1;
    }
    if (want < 2 || want > (int)screens.size())
        return; // the main screen: Windows puts the boxes there anyway
    g_testScreen = screens[want - 1].rcWork;
    g_testScreenSet = true;
    if (!g_testHook)
        g_testHook = SetWindowsHookExW(WH_CBT, testWindowHook, nullptr, GetCurrentThreadId());
}

static std::wstring exeFolder()
{
    std::wstring p(32768, L'\0');
    p.resize(GetModuleFileNameW(nullptr, &p[0], (DWORD)p.size()));
    return p.substr(0, p.find_last_of(L"\\/"));
}

static bool fileExists(const std::wstring &p)
{
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static std::wstring quoteArg(const std::wstring &a)
{
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos)
        return a;
    std::wstring o = L"\"";
    size_t bs = 0;
    for (wchar_t c : a)
    {
        if (c == L'\\') { ++bs; continue; }
        if (c == L'"') { o.append(bs * 2 + 1, L'\\'); o += c; bs = 0; continue; }
        o.append(bs, L'\\'); bs = 0; o += c;
    }
    o.append(bs * 2, L'\\');
    return o + L"\"";
}

static std::wstring joinArgs(const std::vector<std::wstring> &args)
{
    std::wstring s;
    for (const auto &a : args) { if (!s.empty()) s += L' '; s += quoteArg(a); }
    return s;
}

static std::wstring utf8ToWide(const std::string &s)
{
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

// a tiny reader for setup.py's flat JSON lines ("@@{...}"): string and number fields by name
static std::string jsonField(const std::string &j, const std::string &key)
{
    const std::string k = "\"" + key + "\":";
    size_t p = j.find(k);
    if (p == std::string::npos) return {};
    p += k.size();
    while (p < j.size() && j[p] == ' ') ++p;
    if (p >= j.size()) return {};
    if (j[p] != '"')
    {
        size_t e = j.find_first_of(",}", p);
        return j.substr(p, e - p);
    }
    std::string out;
    for (++p; p < j.size() && j[p] != '"'; ++p)
    {
        if (j[p] != '\\' || p + 1 >= j.size()) { out += j[p]; continue; }
        const char c = j[++p];
        if (c == 'n') out += '\n';
        else if (c == 't') out += '\t';
        else if (c == 'u' && p + 4 < j.size())
        {
            unsigned v = std::stoul(j.substr(p + 1, 4), nullptr, 16);
            p += 4;
            if (v < 0x80) out += (char)v;
            else if (v < 0x800) { out += (char)(0xC0 | (v >> 6)); out += (char)(0x80 | (v & 0x3F)); }
            else { out += (char)(0xE0 | (v >> 12)); out += (char)(0x80 | ((v >> 6) & 0x3F)); out += (char)(0x80 | (v & 0x3F)); }
        }
        else out += c;
    }
    return out;
}

static std::wstring jsonTips(const std::string &j)
{
    // "tips": ["a", "b"]
    std::wstring out;
    size_t p = j.find("\"tips\":");
    if (p == std::string::npos) return out;
    p = j.find('[', p);
    size_t e = j.find(']', p);
    while (p != std::string::npos && p < e)
    {
        size_t s = j.find('"', p);
        if (s == std::string::npos || s > e) break;
        std::string item = jsonField("{\"x\":" + j.substr(s), "x");
        out += L"\n• " + utf8ToWide(item);
        size_t q = s + 1;
        while (q < j.size() && !(j[q] == '"' && j[q - 1] != '\\')) ++q;
        p = q + 1;
    }
    return out;
}

// ---- running setup.py -----------------------------------------------------------------------------------------------
struct Child
{
    PROCESS_INFORMATION pi{};
    HANDLE out = nullptr;
    HANDLE job = nullptr;
};

static bool startSetup(const std::vector<std::wstring> &args, bool capture, Child &c, bool inheritStd)
{
    std::wstring cmd = quoteArg(g_python) + L" -I " + quoteArg(g_setup) + L" " + joinArgs(args);
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    HANDLE wr = nullptr;
    if (capture)
    {
        CreatePipe(&c.out, &wr, &sa, 0);
        SetHandleInformation(c.out, HANDLE_FLAG_INHERIT, 0);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = wr;
        si.hStdError = wr;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    }
    else if (inheritStd)
    {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
        si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    }
    // a job: Cancel (or this program closing) ends setup.py and the compilers it started
    c.job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(c.job, JobObjectExtendedLimitInformation, &li, sizeof(li));
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(0);
    const BOOL ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                                   nullptr, g_install.c_str(), &si, &c.pi);
    if (wr) CloseHandle(wr);
    if (!ok) return false;
    AssignProcessToJobObject(c.job, c.pi.hProcess);
    ResumeThread(c.pi.hThread);
    return true;
}

static DWORD waitChild(Child &c)
{
    WaitForSingleObject(c.pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(c.pi.hProcess, &code);
    CloseHandle(c.pi.hProcess);
    CloseHandle(c.pi.hThread);
    if (c.out) CloseHandle(c.out);
    if (c.job) CloseHandle(c.job);
    c = Child{};
    return code;
}

// runs setup.py --json <args> to the end; returns the last result/error line
static std::string runSetupJson(const std::vector<std::wstring> &args, DWORD &code)
{
    Child c;
    std::vector<std::wstring> a = {L"--json"};
    a.insert(a.end(), args.begin(), args.end());
    if (!startSetup(a, true, c, false)) { code = 9009; return {}; }
    std::string all, last;
    char buf[4096];
    DWORD n;
    while (ReadFile(c.out, buf, sizeof(buf), &n, nullptr) && n) all.append(buf, n);
    code = waitChild(c);
    size_t p = 0;
    while ((p = all.find("@@", p)) != std::string::npos)
    {
        size_t e = all.find('\n', p);
        std::string line = all.substr(p + 2, e == std::string::npos ? std::string::npos : e - p - 2);
        const std::string t = jsonField(line, "type");
        if (t == "result" || t == "error") last = line;
        p = e == std::string::npos ? all.size() : e;
    }
    return last;
}

// ---- the progress window ------------------------------------------------------------------------------------------
enum { WM_SETUP_LINE = WM_APP + 1, WM_SETUP_END, ID_CANCEL = 100 };
struct Progress
{
    HWND wnd = nullptr, step = nullptr, text = nullptr, bar = nullptr, cancel = nullptr;
    Child child;
    std::string error;
    bool done = false, cancelled = false;
    DWORD code = 0;
};
static Progress *g_prog = nullptr;

static DWORD WINAPI readerThread(void *)
{
    std::string pending;
    char buf[4096];
    DWORD n;
    while (ReadFile(g_prog->child.out, buf, sizeof(buf), &n, nullptr) && n)
    {
        pending.append(buf, n);
        size_t e;
        while ((e = pending.find('\n')) != std::string::npos)
        {
            std::string line = pending.substr(0, e);
            pending.erase(0, e + 1);
            if (line.rfind("@@", 0) == 0)
                SendMessageW(g_prog->wnd, WM_SETUP_LINE, 0, (LPARAM)&line);
        }
    }
    g_prog->code = waitChild(g_prog->child);
    PostMessageW(g_prog->wnd, WM_SETUP_END, 0, 0);
    return 0;
}

static LRESULT CALLBACK progressProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m)
    {
    case WM_SETUP_LINE:
    {
        const std::string &j = (*(std::string *)l).substr(2);
        const std::string t = jsonField(j, "type");
        if (t == "step")
        {
            std::wstring s = L"Step " + utf8ToWide(jsonField(j, "n")) + L" of " + utf8ToWide(jsonField(j, "of")) +
                             L": " + utf8ToWide(jsonField(j, "title"));
            SetWindowTextW(g_prog->step, s.c_str());
            SetWindowTextW(g_prog->text, L"");
            SendMessageW(g_prog->bar, PBM_SETPOS, 0, 0);
        }
        else if (t == "progress")
        {
            const double done = atof(jsonField(j, "done").c_str()), total = atof(jsonField(j, "total").c_str());
            SendMessageW(g_prog->bar, PBM_SETPOS, total > 0 ? (WPARAM)(1000.0 * done / total) : 0, 0);
            SetWindowTextW(g_prog->text, utf8ToWide(jsonField(j, "text")).c_str());
        }
        else if (t == "info" || t == "warn")
            SetWindowTextW(g_prog->text, utf8ToWide(jsonField(j, "text")).c_str());
        else if (t == "error")
            g_prog->error = j;
        else if (t == "done")
            g_prog->done = true;
        return 0;
    }
    case WM_SETUP_END:
        DestroyWindow(h);
        return 0;
    case WM_COMMAND:
        if (LOWORD(w) == ID_CANCEL) PostMessageW(h, WM_CLOSE, 0, 0);
        return 0;
    case WM_CLOSE:
        if (MessageBoxW(h, L"Stop now? The next start continues where it left off.", kTitle,
                        MB_YESNO | MB_ICONQUESTION) == IDYES)
        {
            g_prog->cancelled = true;
            TerminateJobObject(g_prog->child.job, 1);
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static bool runPrepareWindow(const std::vector<std::wstring> &args, std::wstring &message)
{
    Progress p;
    g_prog = &p;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = progressProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.lpszClassName = L"TeKCompsSetup";
    RegisterClassW(&wc);
    const UINT dpi = GetDpiForSystem();
    auto S = [dpi](int v) { return MulDiv(v, (int)dpi, 96); };
    RECT r{0, 0, S(560), S(170)};
    AdjustWindowRect(&r, WS_CAPTION | WS_SYSMENU, FALSE);
    p.wnd = CreateWindowW(L"TeKCompsSetup", L"TeKComps: preparing The Punisher (only this once)",
                          WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT,
                          r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    NONCLIENTMETRICSW ncm{sizeof(ncm)};
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    ncm.lfMessageFont.lfHeight = -S(15);
    HFONT font = CreateFontIndirectW(&ncm.lfMessageFont);
    p.step = CreateWindowW(L"STATIC", L"Starting...", WS_CHILD | WS_VISIBLE, S(16), S(14), S(528), S(24), p.wnd, nullptr, inst, nullptr);
    p.bar = CreateWindowW(PROGRESS_CLASSW, nullptr, WS_CHILD | WS_VISIBLE, S(16), S(44), S(528), S(22), p.wnd, nullptr, inst, nullptr);
    p.text = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_ENDELLIPSIS, S(16), S(74), S(528), S(24), p.wnd, nullptr, inst, nullptr);
    HWND note = CreateWindowW(L"STATIC", L"You can keep using your PC: the build runs at low priority.", WS_CHILD | WS_VISIBLE,
                              S(16), S(104), S(400), S(24), p.wnd, nullptr, inst, nullptr);
    p.cancel = CreateWindowW(L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, S(444), S(128), S(100), S(30),
                             p.wnd, (HMENU)(INT_PTR)ID_CANCEL, inst, nullptr);
    for (HWND c : {p.step, p.text, note, p.cancel}) SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(p.bar, PBM_SETRANGE32, 0, 1000);
    std::vector<std::wstring> a = {L"--json"};
    a.insert(a.end(), args.begin(), args.end());
    if (!startSetup(a, true, p.child, false))
    {
        DestroyWindow(p.wnd);
        message = L"TeKComps could not start its setup (tools\\python is missing). Download TeKComps again.";
        return false;
    }
    ShowWindow(p.wnd, SW_SHOW);
    CreateThread(nullptr, 0, readerThread, nullptr, 0, nullptr);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    DeleteObject(font);
    g_prog = nullptr;
    if (p.cancelled) { message = L"Stopped. The next start continues where it left off."; return false; }
    if (p.done && p.code == 0) return true;
    message = p.error.empty() ? L"The setup stopped (code " + std::to_wstring(p.code) + L")."
                              : utf8ToWide(jsonField(p.error, "message")) + jsonTips(p.error);
    message += L"\n\nThe log is in " + g_data + L"\\logs.";
    return false;
}

// ---- first start --------------------------------------------------------------------------------------------------
static std::wstring pickDisc()
{
    wchar_t file[32768] = L"";
    OPENFILENAMEW of{};
    of.lStructSize = sizeof(of);
    of.lpstrFilter = L"Disc images (*.iso, *.chd)\0*.iso;*.chd\0All files\0*.*\0";
    of.lpstrFile = file;
    of.nMaxFile = 32768;
    of.lpstrTitle = L"Choose your disc image of The Punisher (USA, SLUS-20864)";
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    return GetOpenFileNameW(&of) ? std::wstring(file) : std::wstring();
}

static bool builtAlready()
{
    return fileExists(g_data + L"\\setup\\built.json") && fileExists(g_data + L"\\game\\" + kGameExe);
}

static std::string readSmallFile(const std::wstring &path)
{
    std::string s;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return s;
    char b[4096];
    DWORD r = 0;
    if (ReadFile(f, b, sizeof(b), &r, nullptr)) s.assign(b, r);
    CloseHandle(f);
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ')) s.pop_back();
    return s;
}

// v1.0.5 (Dec 9): the built game is from another version (the zip was unpacked over an older one). Before, the old
// game kept playing until the player knew to hold Shift; its fixes and new pictures are in the built game.
static bool builtByOtherVersion()
{
    const std::string now = readSmallFile(g_install + L"\\VERSION.txt");
    const std::string built = jsonField(readSmallFile(g_data + L"\\setup\\built.json"), "version");
    return !now.empty() && !built.empty() && now != built;
}

// v1.0.10 (TeK, Dec 14: "for users who are updating to new ver make it easy for them")
// "1.0.9" out of a version line ("TeKComps Punisher 1.0.9 (engine2-src ...)")
static std::wstring versionNumber(const std::string &line)
{
    const size_t p = line.find_first_of("0123456789");
    if (p == std::string::npos) return L"";
    const size_t e = line.find_first_not_of("0123456789.", p);
    const std::string v = line.substr(p, e == std::string::npos ? std::string::npos : e - p);
    return std::wstring(v.begin(), v.end());
}

// the earlier build used the HD look (its install.json options)
static bool builtWithHd(const std::wstring &data)
{
    return jsonField(readSmallFile(data + L"\\setup\\install.json"), "hud").rfind("true", 0) == 0;
}

// v1.0.11: the earlier build was made without the HD intro (--no-hd-intro): an update keeps that
static bool builtWithoutHdIntro(const std::wstring &data)
{
    return jsonField(readSmallFile(data + L"\\setup\\install.json"), "hd_intro").rfind("false", 0) == 0;
}

// v1.0.10 (review E1): the earlier build was made without achievements (--no-achievements): an update keeps that
static bool builtWithoutAchievements(const std::wstring &data)
{
    return jsonField(readSmallFile(data + L"\\setup\\install.json"), "achievements").rfind("false", 0) == 0;
}

// "1.0.9" < "1.0.10" (each number compared as a number)
static bool versionLess(const std::wstring &a, const std::wstring &b)
{
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size())
    {
        unsigned long x = 0, y = 0;
        while (i < a.size() && a[i] != L'.') x = x * 10 + (a[i++] - L'0');
        while (j < b.size() && b[j] != L'.') y = y * 10 + (b[j++] - L'0');
        if (x != y) return x < y;
        ++i;
        ++j;
    }
    return false;
}

// An earlier version unzipped next to this one (a new version comes as a new folder, TeKComps-Punisher-v<ver>-windows-x64):
// the newest folder beside this one whose data folder has a finished build and the game files kept from the disc.
// Not under RecompLauncher (it keeps one data folder for every version) or with --data.
static std::wstring findEarlierData()
{
    wchar_t env[8];
    if (GetEnvironmentVariableW(L"RECOMPLAUNCHER", env, 8) && env[0] == L'1')
        return L"";
    const size_t slash = g_install.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return L"";
    const std::wstring parent = g_install.substr(0, slash);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((parent + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return L"";
    std::wstring best;
    ULONGLONG bestTime = 0;
    const std::wstring me = versionNumber(readSmallFile(g_install + L"\\VERSION.txt"));
    do
    {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
            continue;
        const std::wstring dir = parent + L"\\" + fd.cFileName;
        if (_wcsicmp(dir.c_str(), g_install.c_str()) == 0)
            continue;
        const std::wstring data = dir + L"\\recompdata";
        if (!fileExists(data + L"\\setup\\install.json") || !fileExists(data + L"\\disc\\SLUS_208.64"))
            continue;
        // v1.0.10 (review E4): the same or an older version only (a newer one beside this one is not "earlier")
        const std::wstring was = versionNumber(jsonField(readSmallFile(data + L"\\setup\\install.json"), "version"));
        if (!was.empty() && !me.empty() && versionLess(me, was))
            continue;
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (!GetFileAttributesExW((data + L"\\setup\\install.json").c_str(), GetFileExInfoStandard, &a))
            continue;
        const ULONGLONG t = (static_cast<ULONGLONG>(a.ftLastWriteTime.dwHighDateTime) << 32) | a.ftLastWriteTime.dwLowDateTime;
        if (t > bestTime)
        {
            bestTime = t;
            best = data;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return best;
}

// Build this version from the game files an earlier build kept (no disc image to choose), with the earlier build's HD
// choice; from = an earlier version's data folder to bring over first ("" = this folder's own, updated in place).
static void writeUtf8(HANDLE f, const std::wstring &s); // below

// Tests: TEK_TEST_UPDATE=<file> answers the update boxes Yes and writes the setup command there instead of running it
// (no window, no build)
static bool updateTest(std::wstring &file)
{
    wchar_t v[1024];
    const DWORD n = GetEnvironmentVariableW(L"TEK_TEST_UPDATE", v, 1024);
    if (!n || n >= 1024) return false;
    file = v;
    return true;
}

static bool buildForUpdate(const std::wstring &from)
{
    const std::wstring source = from.empty() ? g_data : from;
    std::vector<std::wstring> args = {L"prepare", L"--data", g_data, L"--allow-download"};
    if (from.empty()) args.push_back(L"--rebuild");
    else { args.push_back(L"--import-from"); args.push_back(from); }
    if (builtWithHd(source)) args.push_back(L"--hud");
    if (builtWithHd(source) && builtWithoutHdIntro(source)) args.push_back(L"--no-hd-intro");
    if (builtWithoutAchievements(source)) args.push_back(L"--no-achievements");
    if (std::wstring testFile; updateTest(testFile))
    {
        HANDLE f = CreateFileW(testFile.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE)
        {
            writeUtf8(f, L"setup " + joinArgs(args) + L"\r\n");
            CloseHandle(f);
        }
        return false;
    }
    std::wstring message;
    if (!runPrepareWindow(args, message))
    {
        MessageBoxW(nullptr, (message + L"\n\nTo build from your disc image instead, hold Shift while starting TeKComps "
                                        L"Punisher.").c_str(), kTitle, MB_OK | MB_ICONWARNING);
        return false;
    }
    const std::wstring now = versionNumber(readSmallFile(g_install + L"\\VERSION.txt"));
    // v1.0.10 (review E3): say what really happened to the HD textures (kept, made again, or none)
    std::vector<std::wstring> came = {L"saves", L"settings"};
    if (!from.empty())
    {
        came.push_back(L"achievements");
        came.push_back(L"screenshots");
    }
    const bool hd = builtWithHd(source);
    const bool hdKept = hd && !jsonField(readSmallFile(g_data + L"\\setup\\hd-made.json"), "kept_by").empty();
    if (hdKept) came.push_back(L"HD textures");
    std::wstring list;
    for (size_t i = 0; i < came.size(); ++i)
        list += (i == 0 ? L"" : (i + 1 == came.size() ? L" and " : L", ")) + came[i];
    MessageBoxW(nullptr, (L"The Punisher " + now + L" is ready.\n\nYour " + list + L" came along." +
                          std::wstring(hd && !hdKept ? L" The HD textures were made again from your disc (the earlier "
                                                       L"ones were made another way)." : L"") +
                          L" What's new: README.md in the TeKComps folder.\n\nSettings: F1 in "
                          L"the game (controller: Back + Start).").c_str(), kTitle, MB_OK | MB_ICONINFORMATION);
    return true;
}

// the update box's line about the compiler: kept since v1.0.10, downloaded again after v1.0.9 and older
static std::wstring compilerNote(const std::wstring &data)
{
    if (GetFileAttributesW((data + L"\\setup\\toolchain").c_str()) != INVALID_FILE_ATTRIBUTES)
        return L"";
    return L"\n\nIt downloads the zig compiler again once (98 MB from pypi.org, checked by its SHA-256). From this "
           L"version on, it is kept for the next updates (about 1.7 GB with the compiled parts; removed if the drive "
           L"gets low on space).";
}

static bool firstStart(std::wstring game, bool rebuild, const std::vector<std::wstring> &extra)
{
    if (game.empty())
    {
        if (MessageBoxW(nullptr,
                        L"TeKComps: The Punisher is an unofficial fan-made PC version. It contains no game files, no "
                        L"game code and no BIOS.\n\nTo play, you need your own copy of The Punisher (PS2, USA, "
                        L"SLUS-20864): a disc image (.iso or .chd) made from your own disc. TeKComps builds the game "
                        L"on this PC from your copy, once.\n\nChoose your disc image now?",
                        kTitle, MB_OKCANCEL | MB_ICONINFORMATION) != IDOK)
            return false;
    }
    std::string res;
    for (;;)
    {
        if (game.empty()) game = pickDisc();
        if (game.empty()) return false;
        DWORD code = 0;
        HCURSOR old = SetCursor(LoadCursor(nullptr, IDC_WAIT));
        res = runSetupJson({L"check-game", game}, code);
        SetCursor(old);
        if (jsonField(res, "type") == "result") break;
        std::wstring msg = res.empty() ? L"TeKComps could not check this file (its setup did not start)."
                                       : utf8ToWide(jsonField(res, "message")) + jsonTips(res);
        if (MessageBoxW(nullptr, (msg + L"\n\nChoose another file?").c_str(), kTitle, MB_YESNO | MB_ICONWARNING) != IDYES)
            return false;
        game.clear();
    }
    const bool verified = jsonField(res, "verified") == "true";
    std::wstring found = L"Your disc: The Punisher (USA), SLUS-20864, checked." +
                         std::wstring(verified ? L"\nIt matches the verified Redump dump (" +
                                                     utf8ToWide(jsonField(res, "verified_name")) + L")." : L"");
    const std::wstring note = utf8ToWide(jsonField(res, "note"));
    if (!note.empty()) found += L"\n" + note;
    std::vector<std::wstring> args = {L"prepare", L"--game", game, L"--data", g_data};
    if (rebuild) args.push_back(L"--rebuild");
    args.insert(args.end(), extra.begin(), extra.end());
    const bool haveCompiler = GetFileAttributesW((g_data + L"\\setup\\toolchain").c_str()) != INVALID_FILE_ATTRIBUTES;
    const std::wstring ask = found +
        (haveCompiler ? L"\n\nBuild the game now? It takes a few minutes, only this once."
                      : L"\n\nTo build the game, TeKComps downloads the zig compiler once: 98 MB from pypi.org "
                        L"(1-3 minutes), checked by its SHA-256 and kept for updates (about 1.7 GB with the compiled parts). Then it builds the game: "
                        L"a few minutes, only this once.\n\nDownload the compiler and build now?");
    if (MessageBoxW(nullptr, ask.c_str(), kTitle, MB_YESNO | MB_ICONQUESTION) != IDYES)
        return false;
    args.push_back(L"--allow-download");
    // v1.0.5 (TeK, Dec 9): every player gets TeK's HD look: the HD level textures and the HD intro, made from their
    // own disc on their graphics card (the key pictures and HD fonts are always made: seconds, no download).
    if (std::find(args.begin(), args.end(), std::wstring(L"--hud")) == args.end() &&
        MessageBoxW(nullptr,
                    L"Also make the HD look? (Recommended)\n\nHD textures for every level and the HD intro movie, made "
                    L"from your disc on your graphics card. It downloads Real-ESRGAN (45 MB) and texconv (1 MB) from "
                    L"github.com, checked by their SHA-256, and adds 10 to 20 minutes on a fast graphics card (up to an hour on others; every HD picture is checked), only this once.\n\n"
                    L"No: the game is built without them (the PC key pictures and HD fonts are made either way). "
                    L"To add them later, hold Shift while starting TeKComps Punisher.\n\n"
                    L"NVIDIA graphics cards: HD textures start OFF on NVIDIA for now. Update your NVIDIA driver first "
                    L"(drivers 616 and 617 have a known bug that crashes this step). Every HD picture is now checked, "
                    L"and wrong ones are redone or left out. You can try HD later in F1 > Graphics.",
                    kTitle, MB_YESNO | MB_ICONQUESTION) == IDYES)
    {
        args.push_back(L"--hud");
        // v1.0.11 item 13: the intro can be the slowest part on some cards
        if (MessageBoxW(nullptr,
                        L"Also make the HD intro movie?\n\nIt can be the slowest part on some graphics cards.\n\n"
                        L"No: the original intro plays (the HD textures are made either way).",
                        kTitle, MB_YESNO | MB_ICONQUESTION) != IDYES)
            args.push_back(L"--no-hd-intro");
    }
    std::wstring message;
    if (!runPrepareWindow(args, message))
    {
        MessageBoxW(nullptr, message.c_str(), kTitle, MB_OK | MB_ICONWARNING);
        return false;
    }
    // v1.0.7 (TeK, Dec 10: "MAKE SURE USERS CANT MISS IT"): the settings, F1 and what to do before reporting, here and
    // in the player guide, which opens when this box is closed (only after a build)
    MessageBoxW(nullptr, (L"The Punisher is ready.\n\n"
                          L"SETTINGS: press F1 in the game (controller: Back + Start). The game pauses; every setting says "
                          L"what it does, and \"restart to apply\" means it's used from the next start.\n\n"
                          L"At the first start the game asks for your graphics card and sets what works best on it, used "
                          L"from the next start. NVIDIA: HD textures start OFF (wrong textures on NVIDIA up to v1.0.7; v1.0.8 checks every HD picture: clean on an RTX 5070; see the guide, part 3).\n\n"
                          L"IF SOMETHING GOES WRONG, before reporting: broken picture or crashes = F1 > Graphics > Safe mode, "
                          L"then restart. Broken textures on NVIDIA = F1 > Graphics > HD textures off, then restart.\n\n"
                          L"Everything is in \"HOW TO PLAY - settings and F1.txt\" (it opens now).\n\n"
                          L"Your saves and settings are in " + g_data +
                          L"\nTo build the game again, hold Shift while starting TeKComps Punisher.").c_str(),
                kTitle, MB_OK | MB_ICONINFORMATION);
    {
        const std::wstring guide = g_install + L"\\HOW TO PLAY - settings and F1.txt";
        wchar_t quiet[8];
        if (GetFileAttributesW(guide.c_str()) != INVALID_FILE_ATTRIBUTES && !GetEnvironmentVariableW(L"TEK_TEST_BUG_REPORT_URL", quiet, 8))
            ShellExecuteW(nullptr, L"open", guide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    return true;
}

// Dec 9, 2026 (v1.0.3, player reports): every game run writes its own log, <data>\logs\game-<date>-<time>.log (what
// the game prints, both streams), where RecompLauncher's "Open Logs Folder" and the README point. The newest 10 stay.
// Before, the game's output went to <data>\game\logs\game.log, overwritten each run, so players found no game log.
// Dec 9 (v1.0.4): what a bug report needs, read from Windows (never written): the CPU's name, the graphics driver's
// version (NVIDIA's own number too: 32.0.16.2140 = 621.40), the RAM, the main screen's size and refresh rate
static std::wstring regString(HKEY root, const std::wstring &key, const wchar_t *value)
{
    wchar_t buf[512];
    DWORD size = sizeof(buf);
    if (RegGetValueW(root, key.c_str(), value, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
        return L"";
    return buf;
}

// for the bug report link (no paths: a folder name can hold the player's user name)
static std::wstring g_rVersion, g_rWindows, g_rCpu, g_rGpu;

static std::wstring pcInfo()
{
    std::wstring out;
    std::wstring cpu = regString(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString");
    while (!cpu.empty() && cpu.back() == L' ') // Windows pads the name with spaces
        cpu.pop_back();
    if (!cpu.empty())
    {
        SYSTEM_INFO si;
        GetNativeSystemInfo(&si);
        out += L"CPU: " + cpu + L" (" + std::to_wstring(si.dwNumberOfProcessors) + L" threads)\r\n";
        g_rCpu = cpu;
    }
    MEMORYSTATUSEX ms{sizeof(ms)};
    if (GlobalMemoryStatusEx(&ms))
    {
        out += L"RAM: " + std::to_wstring((ms.ullTotalPhys + (512ull << 20)) >> 30) + L" GB\r\n";
        g_rCpu += L", " + std::to_wstring((ms.ullTotalPhys + (512ull << 20)) >> 30) + L" GB RAM";
    }
    DISPLAY_DEVICEW dd{sizeof(dd)};
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i, dd = DISPLAY_DEVICEW{sizeof(dd)})
    {
        if (!(dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP))
            continue;
        std::wstring line = L"Graphics: " + std::wstring(dd.DeviceString);
        // DeviceKey: \Registry\Machine\System\CurrentControlSet\Control\Video\{...}\0000
        std::wstring key = dd.DeviceKey;
        const std::wstring prefix = L"\\Registry\\Machine\\";
        if (key.size() > prefix.size() && _wcsnicmp(key.c_str(), prefix.c_str(), prefix.size()) == 0)
        {
            const std::wstring ver = regString(HKEY_LOCAL_MACHINE, key.substr(prefix.size()), L"DriverVersion");
            if (!ver.empty())
            {
                line += L", driver " + ver;
                // NVIDIA's number: the last 5 digits of the Windows one (32.0.16.2140 -> 62140 -> 621.40)
                std::wstring digits;
                for (wchar_t c : ver)
                    if (c >= L'0' && c <= L'9')
                        digits += c;
                if (std::wstring(dd.DeviceString).find(L"NVIDIA") != std::wstring::npos && digits.size() >= 5)
                {
                    const std::wstring last = digits.substr(digits.size() - 5);
                    line += L" (NVIDIA " + last.substr(0, 3) + L"." + last.substr(3) + L")";
                }
            }
        }
        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        if (EnumDisplaySettingsW(dd.DeviceName, ENUM_CURRENT_SETTINGS, &dm))
            line += L", screen " + std::to_wstring(dm.dmPelsWidth) + L"x" + std::to_wstring(dm.dmPelsHeight) + L" at " +
                    std::to_wstring(dm.dmDisplayFrequency) + L" Hz";
        out += line + L"\r\n";
        if (g_rGpu.empty())
            g_rGpu = line.substr(10); // without "Graphics: "
    }
    return out;
}

// Dec 9 (v1.0.4): before every start, a copy of the memory cards (<data>\disc\mc0, mc1) in
// <data>\save-backups\<date-time>; the newest 10 stay. A save that breaks can always be put back.
static bool copyTree(const std::wstring &from, const std::wstring &to, int &files)
{
    CreateDirectoryW(to.c_str(), nullptr);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((from + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return true;
    bool ok = true;
    do
    {
        const std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..")
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            ok = copyTree(from + L"\\" + n, to + L"\\" + n, files) && ok;
        else if (CopyFileW((from + L"\\" + n).c_str(), (to + L"\\" + n).c_str(), FALSE))
            ++files;
        else
            ok = false;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

static void deleteTree(const std::wstring &dir)
{
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            const std::wstring n = fd.cFileName;
            if (n == L"." || n == L"..")
                continue;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                deleteTree(dir + L"\\" + n);
            else
                DeleteFileW((dir + L"\\" + n).c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

// Dec 9 (v1.0.4): can the memory card be written? The game may only write in its own folders, so there is nowhere
// else to put saves: if <data>\disc\mc0 can't be written, the player is told before playing (instead of the game's
// "SAVE FAILED" with no reason) and the log says so.
static std::wstring g_saveProblem;

static std::wstring checkSaveFolder()
{
    const std::wstring disc = g_data + L"\\disc", mc0 = disc + L"\\mc0";
    CreateDirectoryW(disc.c_str(), nullptr);
    CreateDirectoryW(mc0.c_str(), nullptr);
    const std::wstring probe = mc0 + L"\\.tek-write-test";
    HANDLE f = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (f != INVALID_HANDLE_VALUE)
    {
        DWORD n = 0;
        const bool ok = WriteFile(f, "ok", 2, &n, nullptr) && n == 2;
        CloseHandle(f);
        if (ok)
            return L"Memory card: " + mc0 + L" (writable)\r\n";
    }
    const DWORD err = GetLastError();
    g_saveProblem = L"Your saves can't be written to this folder (Windows error " + std::to_wstring(err) + L"):\n\n" + mc0 +
                    L"\n\nThe game would say SAVE FAILED. Usually the game folder is in a protected place (like "
                    L"Program Files) or a read-only or full drive, or an antivirus blocks it (Windows Security > "
                    L"Ransomware protection > Controlled folder access). Move the whole TeKComps folder to a normal "
                    L"folder such as Documents or Games, or allow it in your antivirus.\n\nOK: play anyway (no saving). "
                    L"Cancel: quit.";
    return L"Memory card: " + mc0 + L" (CANNOT WRITE, Windows error " + std::to_wstring(err) + L")\r\n";
}

static std::wstring backupSaves(const SYSTEMTIME &t)
{
    const std::wstring disc = g_data + L"\\disc";
    if (GetFileAttributesW((disc + L"\\mc0").c_str()) == INVALID_FILE_ATTRIBUTES)
        return L"Save backup: none (no memory card yet)\r\n";
    const std::wstring root = g_data + L"\\save-backups";
    CreateDirectoryW(root.c_str(), nullptr);
    wchar_t name[64];
    swprintf(name, 64, L"%04u-%02u-%02u-%02u%02u%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    const std::wstring to = root + L"\\" + name;
    CreateDirectoryW(to.c_str(), nullptr);
    int files = 0;
    bool ok = copyTree(disc + L"\\mc0", to + L"\\mc0", files);
    if (GetFileAttributesW((disc + L"\\mc1").c_str()) != INVALID_FILE_ATTRIBUTES)
        ok = copyTree(disc + L"\\mc1", to + L"\\mc1", files) && ok;
    if (files == 0)
    {
        deleteTree(to);
        return L"Save backup: none (the memory card is empty)\r\n";
    }
    // the newest 10 stay (names sort by date and time)
    std::vector<std::wstring> old;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((root + L"\\20*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                old.push_back(fd.cFileName);
        while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(old.begin(), old.end());
    for (size_t i = 0; i + 10 < old.size(); ++i)
        deleteTree(root + L"\\" + old[i]);
    return L"Save backup: " + to + L" (" + std::to_wstring(files) + L" files" + (ok ? L")" : L", SOME FAILED)") + L"\r\n";
}

static std::wstring g_runLog; // this run's game log (the game's end is written to it)

static void writeUtf8(HANDLE f, const std::wstring &s)
{
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string u(n > 0 ? n : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &u[0], n, nullptr, nullptr);
    DWORD w = 0;
    WriteFile(f, u.data(), (DWORD)u.size(), &w, nullptr);
}

// v1.0.6 (TeK, Dec 10: "make sure there is not personal information"): players post their logs in public GitHub
// issues, and a log holds folder paths (the data folder, the disc image, the [pc] check), often under
// C:\Users\<name>\Downloads. When the game ends, the run's log and the crash notes get the player's user folder,
// "Users\<name>" on any drive and the PC's name replaced (as setup.py's report does). The minidump is binary: not
// changed (the README says to share it privately).
static std::string utf8Of(const std::wstring &w)
{
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string u(n > 0 ? n : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &u[0], n, nullptr, nullptr);
    return u;
}

static void replaceNoCase(std::string &s, const std::string &what, const std::string &with)
{
    if (what.size() < 3)
        return;
    auto lower = [](std::string t) {
        for (char &c : t)
            if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        return t;
    };
    const std::string ls = lower(s), lw = lower(what);
    size_t p = ls.find(lw);
    if (p == std::string::npos)
        return;
    std::string out;
    size_t i = 0;
    for (; p != std::string::npos; p = ls.find(lw, i))
    {
        out.append(s, i, p - i);
        out += with;
        i = p + what.size();
    }
    out.append(s, i, std::string::npos);
    s.swap(out);
}

static void removePersonal(const std::wstring &path)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(f, &size) || size.QuadPart <= 0 || size.QuadPart > 256ll * 1024 * 1024)
    {
        CloseHandle(f);
        return;
    }
    std::string s((size_t)size.QuadPart, '\0');
    DWORD r = 0;
    const BOOL ok = ReadFile(f, &s[0], (DWORD)s.size(), &r, nullptr);
    CloseHandle(f);
    if (!ok || r != s.size())
        return;
    const std::string before = s;
    wchar_t v[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"USERPROFILE", v, MAX_PATH) > 0)
    {
        std::vector<std::wstring> forms{v};
        wchar_t shortForm[MAX_PATH] = {};
        if (GetShortPathNameW(v, shortForm, MAX_PATH) > 0 && forms[0] != shortForm)
            forms.push_back(shortForm);
        for (const std::wstring &w : forms)
        {
            std::string p = utf8Of(w);
            replaceNoCase(s, p, "%USERPROFILE%");
            std::replace(p.begin(), p.end(), '\\', '/');
            replaceNoCase(s, p, "%USERPROFILE%");
        }
    }
    if (GetEnvironmentVariableW(L"USERNAME", v, MAX_PATH) > 0)
    {
        const std::string name = utf8Of(v);
        replaceNoCase(s, "Users\\" + name, "Users\\<user>");
        replaceNoCase(s, "Users/" + name, "Users/<user>");
    }
    if (GetEnvironmentVariableW(L"COMPUTERNAME", v, MAX_PATH) > 3)
        replaceNoCase(s, utf8Of(v), "<pc>");
    if (s == before)
        return;
    f = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return;
    DWORD w = 0;
    WriteFile(f, s.data(), (DWORD)s.size(), &w, nullptr);
    CloseHandle(f);
}

static void removePersonalFromLogs()
{
    if (!g_runLog.empty())
        removePersonal(g_runLog);
    const std::wstring logs = g_data + L"\\logs";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((logs + L"\\crash-*.txt").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do removePersonal(logs + L"\\" + fd.cFileName); while (FindNextFileW(h, &fd));
        FindClose(h);
    }
}

static HANDLE openRunLog(const std::vector<std::wstring> &args)
{
    const std::wstring logs = g_data + L"\\logs";
    CreateDirectoryW(logs.c_str(), nullptr);
    // the newest 10 game logs stay (names sort by date and time)
    std::vector<std::wstring> old;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((logs + L"\\game-*.log").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do old.push_back(fd.cFileName); while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(old.begin(), old.end());
    for (size_t i = 0; i + 9 < old.size(); ++i)
        DeleteFileW((logs + L"\\" + old[i]).c_str());

    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t name[64];
    swprintf(name, 64, L"game-%04u-%02u-%02u-%02u%02u%02u.log", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE}; // the game inherits it as its stdout and stderr
    g_runLog = logs + L"\\" + name;
    HANDLE f = CreateFileW(g_runLog.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return f;
    // what helps with a report: the version, Windows, the graphics card, where the game's files are
    std::wstring head = L"TeKComps: The Punisher, game log\r\n";
    wchar_t buf[512];
    {
        const std::wstring v = g_install + L"\\VERSION.txt";
        HANDLE vf = CreateFileW(v.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (vf != INVALID_HANDLE_VALUE)
        {
            char vb[256] = {};
            DWORD r = 0;
            ReadFile(vf, vb, sizeof(vb) - 1, &r, nullptr);
            CloseHandle(vf);
            std::string s(vb, r);
            while (!s.empty() && (s.back() == '\r' || s.back() == '\n')) s.pop_back();
            head += L"Version: " + std::wstring(s.begin(), s.end()) + L"\r\n";
            g_rVersion = std::wstring(s.begin(), s.end());
        }
    }
    typedef LONG(WINAPI * RtlGetVersionFn)(OSVERSIONINFOW *);
    if (auto rtl = (RtlGetVersionFn)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"))
    {
        OSVERSIONINFOW os{sizeof(os)};
        if (rtl(&os) == 0)
        {
            swprintf(buf, 512, L"Windows: %lu.%lu build %lu\r\n", os.dwMajorVersion, os.dwMinorVersion, os.dwBuildNumber);
            head += buf;
            swprintf(buf, 512, L"Windows %ls (build %lu)", os.dwBuildNumber >= 22000 ? L"11" : L"10", os.dwBuildNumber);
            g_rWindows = buf;
        }
    }
    head += pcInfo();
    head += checkSaveFolder();
    head += backupSaves(t);
    wchar_t env[8];
    head += L"Started by RecompLauncher: " +
            std::wstring(GetEnvironmentVariableW(L"RECOMPLAUNCHER", env, 8) && env[0] == L'1' ? L"yes" : L"no") + L"\r\n";
    head += L"Data folder: " + g_data + L"\r\n";
    if (!args.empty()) head += L"Arguments: " + joinArgs(args) + L"\r\n";
    swprintf(buf, 512, L"Started: %04u-%02u-%02u %02u:%02u:%02u\r\n\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
             t.wSecond);
    head += buf;
    writeUtf8(f, head);
    return f;
}

// Dec 9 (v1.0.4, TeK: "a way players can post errors and bugs straight to us"): after a crash, a box offers GitHub's
// bug report form with the version, Windows, CPU and graphics card + driver filled in, and opens the logs folder with
// the newest log selected to drag in. Nothing is sent by this program: the player reads the form and presses Submit.
// Not under RecompLauncher (it has its own crash report, which takes the newest log from the logs folder).
static std::wstring urlEncode(const std::wstring &w)
{
    std::string u;
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    u.resize(n);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), u.data(), n, nullptr, nullptr);
    std::wstring out;
    wchar_t hex[4];
    for (unsigned char c : u)
    {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~')
            out += (wchar_t)c;
        else
        {
            swprintf(hex, 4, L"%%%02X", c);
            out += hex;
        }
    }
    return out;
}

static void offerBugReport(DWORD code)
{
    wchar_t env[8];
    if (GetEnvironmentVariableW(L"RECOMPLAUNCHER", env, 8) && env[0] == L'1')
        return;
    wchar_t msg[1024];
    // Dec 14: only the first sentence differs (adjacent literals join before ?: is read, so the tail is said once)
    const std::wstring format = std::wstring(code == 0xCFFFFFFFu ? L"The Punisher froze (it stopped responding) and Windows closed it (code 0x%08lX)."
                                                                 : L"The Punisher closed because of an error (code 0x%08lX).") +
                       L"\n\nReport it on GitHub? Yes opens a bug "
                       L"report form in your browser with your version, Windows, CPU and graphics card already filled "
                       L"in, and your logs folder with the newest game log selected: drag that log into the form. "
                       L"Nothing is sent until you press Submit on GitHub (a free GitHub account is needed).\n\n"
                       L"Before you report: start again and try Safe mode (offered at the next start, or F1 > Graphics), "
                       L"and on NVIDIA turn HD textures off. See \"HOW TO PLAY - settings and F1.txt\".";
    swprintf(msg, 1024, format.c_str(), (unsigned long)code);
    // TEK_TEST_BUG_REPORT_URL=<file>: no box, the link is written to that file (tests)
    wchar_t testFile[1024];
    const bool test = GetEnvironmentVariableW(L"TEK_TEST_BUG_REPORT_URL", testFile, 1024) > 0;
    if (!test && MessageBoxW(nullptr, msg, kTitle, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON1) != IDYES)
        return;
    wchar_t title[96];
    swprintf(title, 96, L"Crash (code 0x%08lX)", (unsigned long)code);
    const std::wstring url = L"https://github.com/TeKComps/TeKComps-Punisher/issues/new?template=bug_report.yml&title=" +
                             urlEncode(title) + L"&version=" + urlEncode(g_rVersion) + L"&how=" +
                             urlEncode(L"TeKComps Punisher.exe") + L"&windows=" + urlEncode(g_rWindows) + L"&cpu=" +
                             urlEncode(g_rCpu) + L"&gpu=" + urlEncode(g_rGpu);
    if (test)
    {
        HANDLE f = CreateFileW(testFile, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE)
        {
            writeUtf8(f, url);
            CloseHandle(f);
        }
        return;
    }
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (!g_runLog.empty())
        ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + g_runLog + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}

// v1.0.6 (TeK, Dec 10: "ask the user what GPU they have and see if they want to pick a preset that works with that,
// that has been tested and verified; they can change their own settings later in game"; "asking if they got amd or
// nvidia and set it up best for that system"). At the first start, and again when the graphics card changes
// (<data>\gpu-preset.txt remembers it), the game shows its "Your graphics card" screen: this sets TEK_GPU_ASK,
// TEK_GPU_REMEMBER and TEK_GPU_ID for it. Tests: TEK_TEST_GPU=<vendor hex>:<device hex> fakes the card.
static void offerGpuPreset(HANDLE log)
{
    // the graphics card of the main screen: PCI vendor + device from its DeviceID (PCI\VEN_10DE&DEV_2684&...)
    unsigned vendor = 0, device = 0;
    std::wstring name;
    DISPLAY_DEVICEW dd{sizeof(dd)};
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i, dd = DISPLAY_DEVICEW{sizeof(dd)})
    {
        if (!(dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE))
            continue;
        name = dd.DeviceString;
        const wchar_t *v = wcsstr(dd.DeviceID, L"VEN_"), *d = wcsstr(dd.DeviceID, L"DEV_");
        if (v) vendor = wcstoul(v + 4, nullptr, 16);
        if (d) device = wcstoul(d + 4, nullptr, 16);
        break;
    }
    wchar_t fake[64];
    if (GetEnvironmentVariableW(L"TEK_TEST_GPU", fake, 64) && fake[0])
    {
        vendor = wcstoul(fake, nullptr, 16);
        const wchar_t *colon = wcschr(fake, L':');
        device = colon ? wcstoul(colon + 1, nullptr, 16) : 0;
        name = std::wstring(L"test card ") + fake;
    }
    wchar_t id[32];
    swprintf(id, 32, L"%04X:%04X", vendor, device);

    // asked before for this card? (the first line of gpu-preset.txt is the card's ID)
    const std::wstring remember = g_data + L"\\gpu-preset.txt";
    {
        HANDLE f = CreateFileW(remember.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f != INVALID_HANDLE_VALUE)
        {
            char b[32] = {};
            DWORD r = 0;
            ReadFile(f, b, 9, &r, nullptr);
            CloseHandle(f);
            if (r == 9 && std::wstring(b, b + 9) == id)
                return;
        }
    }

    // gpu-presets.txt beside this program: without it (or with no settings in it) there's nothing to offer
    const std::wstring presets = g_install + L"\\gpu-presets.txt";
    {
        HANDLE f = CreateFileW(presets.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        std::string text;
        if (f != INVALID_HANDLE_VALUE)
        {
            char b[4096];
            DWORD r = 0;
            while (ReadFile(f, b, sizeof(b), &r, nullptr) && r)
                text.append(b, r);
            CloseHandle(f);
        }
        if (text.find("\ngraphics.") == std::string::npos)
            return; // asked again when there is one
    }

    // v1.0.6 (TeK, Dec 10): the question is the game's own first-start screen ("Your graphics card", in the look of
    // "Choose your version", tek_settings_menu.cpp), not a Windows box: the game shows it when these are set, writes
    // the pick into settings.toml (used from the next start; the screen says so) and writes gpu-preset.txt, so this
    // card isn't asked about again. Closing the game without picking: asked again at the next start.
    SetEnvironmentVariableW(L"TEK_GPU_ASK", presets.c_str());
    SetEnvironmentVariableW(L"TEK_GPU_REMEMBER", remember.c_str());
    SetEnvironmentVariableW(L"TEK_GPU_ID", id);
    if (log != INVALID_HANDLE_VALUE)
        writeUtf8(log, L"[launcher] graphics card " + name + L" (" + id + L"): not asked about yet, the game shows its "
                       L"graphics card screen\r\n");
}

static int play(const std::vector<std::wstring> &args)
{
    const std::wstring dir = g_data + L"\\game";
    std::wstring cmd = quoteArg(dir + L"\\" + kGameExe);
    if (!args.empty()) cmd += L" " + joinArgs(args);
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    HANDLE log = openRunLog(args);
    BOOL inherit = FALSE;
    if (log != INVALID_HANDLE_VALUE)
    {
        si.dwFlags |= STARTF_USESTDHANDLES;
        si.hStdInput = nullptr;
        si.hStdOutput = log;
        si.hStdError = log;
        inherit = TRUE;
    }
    if (!g_saveProblem.empty())
    {
        wchar_t test[8];
        const bool quiet = GetEnvironmentVariableW(L"TEK_TEST_BUG_REPORT_URL", test, 8) > 0; // tests: no box
        if (!quiet && MessageBoxW(nullptr, g_saveProblem.c_str(), kTitle, MB_OKCANCEL | MB_ICONWARNING) != IDOK)
        {
            if (log != INVALID_HANDLE_VALUE)
            {
                writeUtf8(log, L"[launcher] not started: the player chose to quit (saves can't be written)\r\n");
                CloseHandle(log);
            }
            return 0;
        }
    }
    offerGpuPreset(log); // v1.0.6: a tested preset for this graphics card, at the first start
    bool safeSetHere = false; // v1.0.11: Safe mode set by this play() (for one start: not carried into a restart)
    // v1.0.6 (Dec 10): Safe mode after a crash. The last run crashed (last-run-crashed.txt, written below): offer to
    // start once with the simplest graphics (TEK_SAFE_MODE=1, ps2_host_settings.cpp; settings.toml stays as it is).
    // Tests: no box (TEK_TEST_BUG_REPORT_URL set) = yes; TEK_TEST_SAFE_ANSWER=no = no.
    {
        const std::wstring marker = g_data + L"\\last-run-crashed.txt";
        wchar_t have[8];
        if (GetFileAttributesW(marker.c_str()) != INVALID_FILE_ATTRIBUTES && !GetEnvironmentVariableW(L"TEK_SAFE_MODE", have, 8))
        {
            std::wstring code;
            HANDLE mf = CreateFileW(marker.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            if (mf != INVALID_HANDLE_VALUE)
            {
                char mb[64] = {};
                DWORD r = 0;
                ReadFile(mf, mb, sizeof(mb) - 1, &r, nullptr);
                CloseHandle(mf);
                for (DWORD i = 0; i < r && mb[i] != '\r' && mb[i] != '\n'; ++i)
                    code += (wchar_t)mb[i];
            }
            wchar_t test[8], answer[8] = {};
            const bool quiet = GetEnvironmentVariableW(L"TEK_TEST_BUG_REPORT_URL", test, 8) > 0;
            GetEnvironmentVariableW(L"TEK_TEST_SAFE_ANSWER", answer, 8);
            const bool froze = _wcsicmp(code.c_str(), L"0xCFFFFFFF") == 0;
            const std::wstring msg = std::wstring(froze ? L"Last time, The Punisher froze and Windows closed it" : L"Last time, The Punisher closed because of an error") + (code.empty() ? L"" : L" (code " + code + L")") +
                                     L".\n\nStart in Safe mode this time? Safe mode uses the simplest graphics: Direct3D 11, "
                                     L"2x resolution, no HD textures, no extra effects. Only for this start: your settings "
                                     L"don't change. To keep it on, turn on Safe mode in F1 > Graphics.\n\nYes: Safe mode. "
                                     L"No: start as normal.";
            const bool yes = quiet ? _wcsicmp(answer, L"no") != 0
                                   : MessageBoxW(nullptr, msg.c_str(), kTitle, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON1) == IDYES;
            if (yes)
            {
                safeSetHere = true;
                SetEnvironmentVariableW(L"TEK_SAFE_MODE", L"1");
                SetEnvironmentVariableW(L"TEK_SAFE_MODE_WHY", (L"the last run crashed" + (code.empty() ? L"" : L", code " + code)).c_str());
            }
            if (log != INVALID_HANDLE_VALUE)
                writeUtf8(log, yes ? L"[launcher] the last run crashed: this start is in SAFE MODE (the player said yes)\r\n"
                                   : L"[launcher] the last run crashed: Safe mode offered, the player chose a normal start\r\n");
        }
    }
    // v1.0.11 item 21: F1's Restart now ends the game with 0x00544B52 ("TKR") and this play() starts it again
    SetEnvironmentVariableW(L"TEK_LAUNCHER_RESTART", L"1");
    const BOOL started = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, inherit, 0, nullptr, dir.c_str(), &si, &pi);
    if (log != INVALID_HANDLE_VALUE)
        CloseHandle(log); // the game holds its own copy
    if (!started)
    {
        MessageBoxW(nullptr, (L"The game could not start (Windows error " + std::to_wstring(GetLastError()) +
                              L"). Hold Shift while starting TeKComps Punisher to build it again.").c_str(),
                    kTitle, MB_OK | MB_ICONERROR);
        return 1;
    }
    const ULONGLONG startedAt = GetTickCount64();
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    // Dec 9 (v1.0.4): how the game ended, at the end of its log (a crash and a normal quit look different)
    if (!g_runLog.empty())
    {
        HANDLE f = CreateFileW(g_runLog.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE)
        {
            // Dec 14 (v1.0.10): crash reports keep only the last 2 MB of a log (RecompLauncher's report, report
            // 195322), and the start (version, PC, graphics card, settings) was lost. Over 1.5 MB: its first 200 lines
            // again at the end. (The game writes into this file itself, so this can only be done once it has ended.)
            LARGE_INTEGER size{};
            HANDLE rf = CreateFileW(g_runLog.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
            if (rf != INVALID_HANDLE_VALUE)
            {
                if (GetFileSizeEx(rf, &size) && size.QuadPart > 1536 * 1024)
                {
                    std::string start(64 * 1024, '\0');
                    DWORD r = 0;
                    if (ReadFile(rf, start.data(), (DWORD)start.size(), &r, nullptr) && r)
                    {
                        start.resize(r);
                        size_t end = 0; // just past the 200th line (or all that was read)
                        for (int lines = 0; lines < 200; ++lines)
                        {
                            const size_t nl = start.find('\n', end);
                            if (nl == std::string::npos)
                                break;
                            end = nl + 1;
                        }
                        if (end != 0)
                            start.resize(end);
                        const std::string before = "\r\n[launcher] this log is over 1.5 MB and reports keep only its end: its first "
                                                   "200 lines again\r\n";
                        const std::string after = "[launcher] (end of the repeated start)\r\n";
                        DWORD w = 0;
                        WriteFile(f, before.data(), (DWORD)before.size(), &w, nullptr);
                        WriteFile(f, start.data(), (DWORD)start.size(), &w, nullptr);
                        WriteFile(f, after.data(), (DWORD)after.size(), &w, nullptr);
                    }
                }
                CloseHandle(rf);
            }
            wchar_t line[200];
            const ULONGLONG s = (GetTickCount64() - startedAt) / 1000ull;
            // v1.0.7: 0xE0EE0001 = the game's code stopped on an error (tek_pc::kGameStoppedExitCode; was exit 0)
            swprintf(line, 200, L"\r\n[launcher] the game ended after %llu min %llu s, exit code %lu (0x%08lX)%ls\r\n",
                     s / 60ull, s % 60ull, (unsigned long)code, (unsigned long)code,
                     code == 0 ? L": closed normally"
                     : code == 0x00544B52u ? L": restarting (the player pressed Restart now)"
                     : code == 0xE0EE0001u ? L": CRASHED (the game stopped on an error: see logs\\crash-*.txt)"
                     // Dec 14 (v1.0.10): 0xCFFFFFFF = Windows closed it after it stopped responding (no crash file)
                     : code == 0xCFFFFFFFu ? L": FROZE (it stopped responding and Windows closed it)"
                     : (code >= 0xC0000000u ? L": CRASHED (a Windows error code)" : L""));
            writeUtf8(f, line);
            CloseHandle(f);
        }
    }
    removePersonalFromLogs(); // before anything opens the logs folder for a report
    // v1.0.6: a crash = the next start offers Safe mode (above); a normal end = back to normal
    {
        const std::wstring marker = g_data + L"\\last-run-crashed.txt";
        if (code >= 0xC0000000u)
        {
            HANDLE mf = CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (mf != INVALID_HANDLE_VALUE)
            {
                char mb[32];
                const int n = snprintf(mb, sizeof(mb), "0x%08lX\r\n", (unsigned long)code);
                DWORD w = 0;
                WriteFile(mf, mb, (DWORD)n, &w, nullptr);
                CloseHandle(mf);
            }
        }
        else if (code == 0 || code == 0x00544B52u)
            DeleteFileW(marker.c_str());
    }
    if (code == 0x00544B52u)
    {
        // v1.0.11: Restart now. The graphics card question is asked again only if still unanswered (offerGpuPreset
        // checks its file); Safe mode set here was for one start; the save-folder warning was said once already.
        for (const wchar_t *n : {L"TEK_GPU_ASK", L"TEK_GPU_REMEMBER", L"TEK_GPU_ID"})
            SetEnvironmentVariableW(n, nullptr);
        if (safeSetHere)
        {
            SetEnvironmentVariableW(L"TEK_SAFE_MODE", nullptr);
            SetEnvironmentVariableW(L"TEK_SAFE_MODE_WHY", nullptr);
        }
        g_saveProblem.clear();
        return play(args);
    }
    if (code >= 0xC0000000u)
        offerBugReport(code);
    return (int)code;
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    placeTestWindows();
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool prepareMode = false, rebuild = false;
    std::wstring game, data;
    std::vector<std::wstring> setupExtra, gameArgs;
    for (int i = 1; i < argc; ++i)
    {
        std::wstring a = argv[i];
        auto value = [&](const wchar_t *name, std::wstring &out) {
            const std::wstring eq = std::wstring(name) + L"=";
            if (a == name && i + 1 < argc) { out = argv[++i]; return true; }
            if (a.rfind(eq, 0) == 0) { out = a.substr(eq.size()); return true; }
            return false;
        };
        if (a == L"--prepare") prepareMode = true;
        else if (value(L"--game", game)) {}
        else if (value(L"--data", data)) {}
        else if (a == L"--rebuild") rebuild = true;
        else if (a == L"--allow-download" || a == L"--hud" || a == L"--no-hd-intro" || a == L"--no-achievements" || a == L"--keep-compiler" ||
                 a == L"--fresh")
            setupExtra.push_back(a);
        else if (a == L"--jobs" && i + 1 < argc) { setupExtra.push_back(a); setupExtra.push_back(argv[++i]); }
        else gameArgs.push_back(a);
    }
    LocalFree(argv);
    g_install = exeFolder();
    wchar_t env[32768];
    if (data.empty() && GetEnvironmentVariableW(L"RECOMPLAUNCHER_DATA", env, 32768)) data = env;
    g_data = data.empty() ? g_install + L"\\recompdata" : data;
    placePlayerWindows(g_data + L"\\game\\settings.toml");
    if (GetEnvironmentVariableW(L"TEK_TEST_PLACE_LOG", env, 32768) && env[0])
    {
        // tests: write where the boxes would go (no box shown), then stop
        if (FILE *f = _wfopen(env, L"wb"))
        {
            fprintf(f, "placed=%d left=%ld top=%ld right=%ld bottom=%ld\n", g_testScreenSet ? 1 : 0, g_testScreen.left,
                    g_testScreen.top, g_testScreen.right, g_testScreen.bottom);
            fclose(f);
        }
        return 0;
    }
    g_python = g_install + L"\\tools\\python\\python.exe";
    g_setup = g_install + L"\\tools\\installer\\setup.py";

    if (prepareMode)
    {
        // RecompLauncher's step: no window, never asks. Print to the parent's console when run by hand.
        const bool haveStd = GetStdHandle(STD_OUTPUT_HANDLE) != nullptr && GetStdHandle(STD_OUTPUT_HANDLE) != INVALID_HANDLE_VALUE;
        if (!haveStd && AttachConsole(ATTACH_PARENT_PROCESS))
        {
            FILE *f;
            (void)f;
        }
        std::vector<std::wstring> args = {L"prepare", L"--data", g_data};
        if (!game.empty()) { args.push_back(L"--game"); args.push_back(game); }
        if (rebuild) args.push_back(L"--rebuild");
        args.insert(args.end(), setupExtra.begin(), setupExtra.end());
        Child c;
        if (!fileExists(g_python) || !startSetup(args, false, c, true))
        {
            const char *msg = "ERROR: TeKComps' setup could not start (tools\\python is missing). Download TeKComps again.\n";
            DWORD n;
            WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), msg, (DWORD)strlen(msg), &n, nullptr);
            return 9009;
        }
        return (int)waitChild(c);
    }

    const bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    if (builtAlready() && !shift && !rebuild && !prepareMode && builtByOtherVersion())
    {
        // v1.0.10: from the game files the last build kept (no disc image), with its HD choice; the HD textures stay
        // when this version makes them the same way
        const std::wstring now = versionNumber(readSmallFile(g_install + L"\\VERSION.txt"));
        const std::wstring msg = L"TeKComps Punisher was updated to " + now + L". Build the game again for this version "
                                 L"now? It's needed once for this version's fixes.\n\nIt uses the game files kept from "
                                 L"your disc (no disc image needed). Your saves and settings stay, and the HD textures too when this version "
                                 L"makes them the same way (else they're made again from your disc)." +
                                 compilerNote(g_data) + L"\n\nYes: build now (a few minutes). No: play the version built "
                                 L"before.";
        std::wstring testFile;
        const int r = updateTest(testFile) ? IDYES : MessageBoxW(nullptr, msg.c_str(), kTitle, MB_YESNOCANCEL | MB_ICONQUESTION);
        if (r == IDNO) return play(gameArgs);
        if (r != IDYES) return 0;
        if (buildForUpdate(L"")) return play(gameArgs);
        return 1;
    }
    if (builtAlready() && !shift && !rebuild)
        return play(gameArgs);
    if (builtAlready() && (shift || rebuild))
    {
        const int r = MessageBoxW(nullptr, L"Build the game again from your disc image?\n\n(Yes: build again. "
                                           L"No: just play.)", kTitle, MB_YESNOCANCEL | MB_ICONQUESTION);
        if (r == IDNO) return play(gameArgs);
        if (r != IDYES) return 0;
        rebuild = true;
    }
    if (!fileExists(g_python))
    {
        MessageBoxW(nullptr, L"This TeKComps folder is incomplete (tools\\python is missing). Download it again and "
                             L"unzip all of it.", kTitle, MB_OK | MB_ICONERROR);
        return 1;
    }
    // v1.0.10 (Fable's review): the last build stopped partway (closed, or failed after the game program was
    // replaced): finish it from the game files kept from the disc instead of asking for the disc image again
    if (!builtAlready() && !shift && !rebuild && game.empty() && fileExists(g_data + L"\\setup\\install.json") &&
        fileExists(g_data + L"\\disc\\SLUS_208.64"))
    {
        const std::wstring msg = L"The last build of The Punisher didn't finish (it was closed, or something went wrong)."
                                 L"\n\nFinish it now from the game files kept from your disc? No disc image is needed; "
                                 L"it carries on where it stopped.\n\nYes: finish the build. No: choose your disc image "
                                 L"and build again.";
        std::wstring testFile;
        const int r = updateTest(testFile) ? IDYES : MessageBoxW(nullptr, msg.c_str(), kTitle, MB_YESNOCANCEL | MB_ICONQUESTION);
        if (r == IDCANCEL) return 0;
        if (r == IDYES)
        {
            if (buildForUpdate(L"")) return play(gameArgs);
            return 1;
        }
    }
    // v1.0.10: a new version unzipped into its own folder, with an earlier one beside it: bring the earlier one's
    // saves, settings, game files and HD textures over and build from them (no disc image, no HD textures made again)
    if (!builtAlready() && !shift && !rebuild && game.empty() && data.empty())
    {
        const std::wstring earlier = findEarlierData();
        if (!earlier.empty())
        {
            const std::wstring was = versionNumber(jsonField(readSmallFile(earlier + L"\\setup\\install.json"), "version"));
            const std::wstring folder = earlier.substr(0, earlier.size() - std::wstring(L"\\recompdata").size());
            const std::wstring msg = L"Found your earlier TeKComps Punisher" + (was.empty() ? L"" : L" (" + was + L")") +
                                     L" in:\n" + folder + L"\n\nBring your saves, settings, achievements, screenshots, game "
                                     L"files and HD textures over to this version, and build it from them? No disc image "
                                     L"is needed, and the HD textures aren't made again when this version makes them the "
                                     L"same way. Your earlier folder is not changed (delete it once this version works "
                                     L"for you)." + compilerNote(earlier) + L"\n\nYes: bring them over and build (a few "
                                     L"minutes). No: start fresh with your disc image.";
            std::wstring testFile;
            const int r = updateTest(testFile) ? IDYES : MessageBoxW(nullptr, msg.c_str(), kTitle, MB_YESNOCANCEL | MB_ICONQUESTION);
            if (r == IDCANCEL) return 0;
            if (r == IDYES)
            {
                if (buildForUpdate(earlier)) return play(gameArgs);
                return 1;
            }
        }
    }
    if (!firstStart(game, rebuild, setupExtra))
        return 1;
    return play(gameArgs);
}
