// x3Console: a console that drops from the top of the game's window (F8 unless x3console.ini says
// otherwise). It shows the game's log and every mod's .log file as they are written, in their own
// colours, and runs commands that mods register through x3console.h.
//
// shortcut: like x3GPS's menu, the panel is a borderless always-on-top window laid over the game's,
// not drawn into its frames, so a capture of the game alone does not show it.
#include "frame.hpp"
#include "lines.hpp"

#include <shellapi.h>
#include <shlwapi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iterator>
#include <mutex>

typedef void(__cdecl* x3console_command_fn)(const char* args, void* user);
extern "C" {
__declspec(dllexport) void x3console_print(const char* source, const char* text);
__declspec(dllexport) int x3console_register(const char* name, const char* args, const char* help, x3console_command_fn fn, void* user);
__declspec(dllexport) int x3console_run(const char* line);
__declspec(dllexport) int x3console_add_button(const char* mod, const char* label, x3console_command_fn fn, void* user);
}

namespace {

constexpr std::size_t kMostLines = 5000, kMostInput = 512;
constexpr long long kTail = 256 * 1024; // of a log that already exists, only this much of its end is read
constexpr UINT kRefresh = WM_APP, kSubmit = WM_APP + 1, kMenuItem = WM_APP + 2;

// The Game button's menu: each row runs a console command. Exit is last, away from a stray Enter.
struct Item {
    const wchar_t* label;
    const char* command;
};
constexpr Item kGameMenu[] = {{L"Open mods folder", "mods"}, {L"Open game log", "gamelog"}, {L"Exit game", "quit"}};
constexpr int kGameItems = static_cast<int>(std::size(kGameMenu));
// What the Mods menu offers for the mod chosen in it. Each shows that mod's lines first.
const wchar_t* const kModMenu[] = {L"Show only this", L"Open log file", L"Copy lines", L"Save lines to file"};
constexpr int kModItems = static_cast<int>(std::size(kModMenu));
const wchar_t* const kLevels[] = {L"all", L"warnings", L"errors"};
const wchar_t* const kHome = L"https://github.com/Alexr03/x3Console"; // where a click on the name goes
constexpr int kGrip = 10;                                               // pixels at the bottom that resize when dragged

struct Command {
    std::string name, args, help; // args: placeholders shown while typing, "<text> [amount]"
    x3console_command_fn fn = nullptr;
    void* user = nullptr;
};
struct File {
    std::wstring path, name;
    long long offset = -1; // -1: not read yet
    std::string carry;     // the end of the file so far, when it is not a whole line
};

// Shared between the console's thread and whoever prints or runs a command.
std::mutex g_lock;
std::deque<Line> g_lines;
std::vector<std::wstring> g_sources; // [0] is the console itself, whose lines no filter hides
std::vector<Command> g_commands;
struct Button { // a row a mod added to its own menu
    std::wstring mod, label;
    x3console_command_fn fn = nullptr;
    void* user = nullptr;
};
std::vector<Button> g_buttons;
std::vector<std::wstring> g_hidden; // the mods whose lines are not shown
std::wstring g_find, g_only; // g_only: the mod whose lines show, empty for all
int g_level = 0;             // lines below this level are hidden; an index into kLevels
int g_scroll = 0; // shown lines below the bottom of the view
HWND g_panel = nullptr;

// The console's thread only.
std::vector<File> g_files;
std::wstring g_input;
std::vector<std::wstring> g_history;
std::size_t g_history_at = 0;
bool g_open = false;
UINT g_open_key = VK_F8;
int g_height = 45; // percent of the game's window
wchar_t g_dir[MAX_PATH], g_ini[MAX_PATH], g_game_log[MAX_PATH], g_font[LF_FACESIZE];
int g_font_size = 16; // pixels at a 1080-line game window
int g_game_height = 0; // of the game's window, when last placed
bool g_sizing = false; // the bottom edge is being dragged
POINT g_mouse{};          // where our own cursor is, in the panel
bool g_mouse_in = false;  // and whether it is drawn
bool g_held = false;      // the game holds the system's cursor at one point: the mouse moves ours instead
bool g_picked = false;    // all of the typed line is selected (Ctrl+A)
bool g_free_mouse = true, g_unlocked = false; // g_unlocked: we asked the runner for the cursor and owe it back
int g_menu = 0;                              // the menu that is down: 0 none, 1 Game, 2 Mods, 3 Settings
int g_menu_row = 0;
bool g_sub = false; // Mods: the chosen mod's own menu is out beside it
int g_sub_row = 0;
// What the last paint drew that can be clicked: a bar button (0: Game, Mods, Level, Clear, Settings), a row of
// the menu that is down (2), a row of a mod's own menu (4), the name (5).
struct Hit {
    int kind, item;
    RECT where;
};
std::vector<Hit> g_hits;
int g_hover_kind = -1, g_hover_item = 0; // the Hit under the cursor
int g_open_ticks = 0;                    // timer ticks since the console opened
wchar_t g_log[MAX_PATH];                 // x3console.log beside the DLL
constexpr int kSettingsItems = 7; // text size, height (sliders), free the mouse, draw in the game, line format, time format, edit the format
int g_time = 1;                   // a line's time: 0 whole, 1 HH:MM:SS, 2 none
const wchar_t* const kTimes[] = {L"whole", L"short", L"none"};
// How a line is laid out (layout() in lines.hpp). One the player wrote in x3console.ini is "custom".
constexpr struct {
    const wchar_t *name, *form;
} kForms[] = {{L"full", L"[{mod}] {time} {level} {text}"},
              {L"level", L"[{mod}] [{level}] {text}"},
              {L"time first", L"{time} [{mod}] {level} {text}"},
              {L"compact", L"[{mod}] {text}"},
              {L"text only", L"{text}"}};
constexpr int kFormCount = static_cast<int>(std::size(kForms));
std::wstring g_form = kForms[0].form, g_custom_form;
int g_slide_value = 0; // where the dragged slider stands; its setting changes when it is let go
RECT g_track[2]{};                // the sliders, as last drawn
int g_focus = -1;                 // the bar's button the keys are on (Tab), or none
int g_sliding = 0;                // 1 text size, 2 height: its slider is being dragged
RAWINPUTDEVICE g_raw_was{};       // TrueKeys' own registration for the mouse, while we hold it
bool g_raw_ours = false;
bool g_draw_in_game = false; // this run draws inside the game's frames (frame.cpp)
bool g_draw_wanted = false;  // what x3console.ini says, for the next start

std::wstring wide(std::string_view s)
{
    std::wstring out(MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), static_cast<int>(out.size()));
    return out;
}

std::string utf8(std::wstring_view s)
{
    std::string out(WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), static_cast<int>(out.size()), nullptr, nullptr);
    return out;
}

void refresh()
{
    if (g_panel)
        PostMessageW(g_panel, kRefresh, 0, 0);
}

// Adds text, which may be several lines, under a source's name.
void add(const std::wstring& source, std::string_view text)
{
    {
        std::lock_guard hold(g_lock);
        int id = 0;
        while (id < static_cast<int>(g_sources.size()) && g_sources[id] != source)
            ++id;
        if (id == static_cast<int>(g_sources.size()))
            g_sources.push_back(source);
        while (!text.empty()) {
            const std::size_t end = text.find('\n');
            std::string_view one = text.substr(0, end);
            if (!one.empty() && one.back() == '\r')
                one.remove_suffix(1);
            g_lines.push_back(parse_line(id, source, wide(one)));
            text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        }
        while (g_lines.size() > kMostLines)
            g_lines.pop_front();
    }
    refresh();
}

// With g_lock held. A tab is a mod: "x3viceStuff" holds "x3viceStuff/plugins" and its other logs.
std::vector<std::wstring> tabs()
{
    std::vector<std::wstring> out;
    for (std::size_t i = 1; i < g_sources.size(); ++i) {
        const std::wstring tab = g_sources[i].substr(0, g_sources[i].find(L'/'));
        if (std::find(out.begin(), out.end(), tab) == out.end())
            out.push_back(tab);
    }
    for (const Button& b : g_buttons) // a mod with buttons and no log has a menu too
        if (std::none_of(out.begin(), out.end(), [&](const std::wstring& tab) { return !_wcsicmp(tab.c_str(), b.mod.c_str()); }))
            out.push_back(b.mod);
    return out;
}

bool in_tab(const std::wstring& name, const std::wstring& tab)
{
    const std::size_t n = tab.size();
    return !_wcsnicmp(name.c_str(), tab.c_str(), n) && (name.size() == n || name[n] == L'/');
}

// With g_lock held.
bool hidden(const std::wstring& name)
{
    return std::any_of(g_hidden.begin(), g_hidden.end(), [&](const std::wstring& tab) { return in_tab(name, tab); });
}

// With g_lock held. "Show only this" (g_only) shows a mod even when it is hidden.
bool shown(const Line& line)
{
    const std::wstring& name = g_sources[line.source];
    return line.source == 0 ||
           (line.level >= g_level && (g_only.empty() ? !hidden(name) : in_tab(name, g_only)) && (g_find.empty() || StrStrIW(line.text.c_str(), g_find.c_str())));
}

// With g_lock held. The rows a mod added to its menu.
std::vector<Button> buttons_of(const std::wstring& mod)
{
    std::vector<Button> out;
    for (const Button& b : g_buttons)
        if (!_wcsicmp(b.mod.c_str(), mod.c_str()))
            out.push_back(b);
    return out;
}

// ---- the log files ----

void watch(const std::wstring& path, const std::wstring& name)
{
    for (const File& f : g_files)
        if (!_wcsicmp(f.path.c_str(), path.c_str()))
            return;
    g_files.push_back({path, name});
}

// Every .log in the folder and, one level down, in its folders (x3viceStuff and the like).
void find_logs(const std::wstring& folder, const std::wstring& prefix, bool deeper)
{
    WIN32_FIND_DATAW d;
    const HANDLE h = FindFirstFileW((folder + L"\\*").c_str(), &d);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        const std::wstring name = d.cFileName, path = folder + L"\\" + name;
        if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (deeper && name[0] != L'.')
                find_logs(path, name + L"/", false);
        } else if (name.size() > 4 && !_wcsicmp(name.c_str() + name.size() - 4, L".log")) {
            watch(path, prefix + name.substr(0, name.size() - 4));
        }
    } while (FindNextFileW(h, &d));
    FindClose(h);
}

// Reads what was written to the file since the last look.
void poll(File& f)
{
    const HANDLE h = CreateFileW(f.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    bool from_middle = false;
    if (f.offset < 0) {
        f.offset = max(0LL, size.QuadPart - kTail);
        from_middle = f.offset > 0;
    }
    if (size.QuadPart < f.offset) { // the file was started again
        f.offset = 0;
        f.carry.clear();
    }
    std::string fresh = std::move(f.carry);
    f.carry.clear();
    LARGE_INTEGER at;
    at.QuadPart = f.offset;
    SetFilePointerEx(h, at, nullptr, FILE_BEGIN);
    static char block[65536]; // the console's thread only
    DWORD got = 0;
    while (f.offset < size.QuadPart && ReadFile(h, block, sizeof block, &got, nullptr) && got) {
        fresh.append(block, got);
        f.offset += got;
    }
    CloseHandle(h);
    if (from_middle) { // the first line is likely half of one
        const std::size_t first = fresh.find('\n');
        fresh.erase(0, first == std::string::npos ? fresh.size() : first + 1);
    }
    const std::size_t whole = fresh.rfind('\n');
    if (whole == std::string::npos) {
        f.carry = std::move(fresh);
        return;
    }
    f.carry = fresh.substr(whole + 1);
    add(f.name, std::string_view(fresh).substr(0, whole));
}

// ---- commands ----

// A command of another mod's that faults must not take the game with it.
bool guarded(x3console_command_fn fn, const char* args, void* user)
{
    __try {
        fn(args, user);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// A row a mod added to its menu, by name: what a click on it runs.
void cmd_press(const char* args, void*)
{
    const std::wstring all = wide(args), mod = all.substr(0, all.find(L' ')), label = all.size() > mod.size() ? all.substr(mod.size() + 1) : L"";
    Button found;
    {
        std::lock_guard hold(g_lock);
        for (const Button& b : buttons_of(mod))
            if (!_wcsicmp(b.label.c_str(), label.c_str()))
                found = b;
    }
    if (!found.fn)
        add(L"console", "\x1b[31mno such button\x1b[0m");
    else if (!guarded(found.fn, "", found.user))
        add(L"console", "\x1b[31m" + utf8(mod) + "'s button faulted\x1b[0m");
}

// The line format: a preset by name, or a template of the player's own.
void cmd_format(const char* args, void*)
{
    const std::wstring want = wide(args);
    int preset = -1;
    std::string presets;
    for (int i = 0; i < kFormCount; ++i) {
        presets += (i ? ", " : "") + utf8(kForms[i].name);
        if (!_wcsicmp(want.c_str(), kForms[i].name))
            preset = i;
    }
    if (preset < 0 && want.find(L'{') == std::wstring::npos) {
        add(L"console", (want.empty() ? "" : "\x1b[31mnot a format\x1b[0m; ") + ("the line format is: " + utf8(g_form)) + "\na format is a preset (" + presets +
                            ") or words of {mod} {time} {level} {text}, as in: format {time} <{mod}> {text}");
        return;
    }
    g_form = preset < 0 ? want : kForms[preset].form;
    if (preset < 0)
        g_custom_form = g_form;
    WritePrivateProfileStringW(L"x3console", L"line", g_form.c_str(), g_ini);
}

void cmd_help(const char*, void*)
{
    std::string out;
    {
        std::lock_guard hold(g_lock);
        for (const Command& c : g_commands)
            out += "\x1b[94m" + c.name + "\x1b[0m " + (c.args.empty() ? "" : "\x1b[2m" + c.args + "\x1b[0m ") + " " + c.help + "\n";
    }
    add(L"console", out + "\x1b[2mTab completes a command or, with nothing typed, goes along the buttons, Ctrl+Up/Down resize, Ctrl+Plus/Minus text size, PgUp/PgDn scroll, Home/End oldest/newest, Up/Down earlier commands, Ctrl+C copy, Ctrl+V paste, Esc close\x1b[0m");
}

void cmd_clear(const char*, void*)
{
    std::lock_guard hold(g_lock);
    g_lines.clear();
    g_scroll = 0;
}

void cmd_find(const char* args, void*)
{
    std::lock_guard hold(g_lock);
    g_find = wide(args);
    g_scroll = 0;
}

void cmd_source(const char* args, void*)
{
    std::string names;
    bool found = !*args;
    {
        std::lock_guard hold(g_lock);
        const std::wstring want = wide(args);
        if (found)
            g_only.clear();
        for (const std::wstring& tab : tabs()) {
            names += (names.empty() ? "" : ", ") + utf8(tab);
            if (!found && StrStrIW(tab.c_str(), want.c_str())) {
                g_only = tab;
                found = true;
            }
        }
        g_scroll = 0;
    }
    if (!*args)
        add(L"console", "showing every source: " + names);
    else if (!found)
        add(L"console", "\x1b[31mno source like that\x1b[0m; there are: " + names);
}

void cmd_level(const char* args, void*)
{
    std::lock_guard hold(g_lock);
    g_level = (*args | 32) == 'w' ? 1 : (*args | 32) == 'e' ? 2 : 0;
    g_scroll = 0;
}

// The lines that show, oldest first, without the console's own.
std::wstring shown_text(int* count)
{
    std::wstring out;
    std::lock_guard hold(g_lock);
    *count = 0;
    for (const Line& line : g_lines)
        if (line.source != 0 && shown(line)) {
            out.append(line.text).append(L"\r\n");
            ++*count;
        }
    return out;
}

bool to_clipboard(const std::wstring& text)
{
    const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    bool done = false;
    if (OpenClipboard(g_panel)) {
        EmptyClipboard();
        if (const HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
            if (void* at = GlobalLock(block)) {
                std::memcpy(at, text.c_str(), bytes);
                GlobalUnlock(block);
                done = SetClipboardData(CF_UNICODETEXT, block) != nullptr;
            }
            if (!done)
                GlobalFree(block);
        }
        CloseClipboard();
    }
    return done;
}

void cmd_copy(const char*, void*)
{
    int count = 0;
    const bool done = to_clipboard(shown_text(&count));
    add(L"console", done ? "copied " + std::to_string(count) + " lines" : std::string("\x1b[31mcould not reach the clipboard\x1b[0m"));
}

// Into the mods folder, named by the time: nothing typed decides the path.
void cmd_save(const char*, void*)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t path[MAX_PATH];
    std::swprintf(path, MAX_PATH, L"%ls\\x3console-%04d%02d%02d-%02d%02d%02d.txt", g_dir, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    int count = 0;
    const std::string text = utf8(shown_text(&count));
    FILE* file = _wfopen(path, L"wb");
    const bool done = file && std::fwrite(text.data(), 1, text.size(), file) == text.size();
    if (file)
        std::fclose(file);
    add(L"console", done ? "saved " + std::to_string(count) + " lines to " + utf8(path) : "\x1b[31mcould not write\x1b[0m " + utf8(path));
}

HWND game_window();

void cmd_mods(const char*, void*) { ShellExecuteW(nullptr, L"open", g_dir, nullptr, nullptr, SW_SHOWNORMAL); }
void cmd_gamelog(const char*, void*) { ShellExecuteW(nullptr, L"open", g_game_log, nullptr, nullptr, SW_SHOWNORMAL); }
// Closes the game's window, which is how the title is told to end; the same as its close button.
void cmd_quit(const char*, void*)
{
    if (const HWND game = game_window())
        PostMessageW(game, WM_CLOSE, 0, 0);
}

// ---- the panel ----

// The game's window: the largest visible top-level one of this process.
HWND game_window()
{
    struct Found {
        HWND window;
        long long area;
    } found{};
    EnumWindows(
        [](HWND window, LPARAM out) -> BOOL {
            DWORD process = 0;
            GetWindowThreadProcessId(window, &process);
            RECT r;
            if (process != GetCurrentProcessId() || window == g_panel || !IsWindowVisible(window) || !GetClientRect(window, &r))
                return TRUE;
            auto& best = *reinterpret_cast<Found*>(out);
            if (const long long area = static_cast<long long>(r.right) * r.bottom; area > best.area)
                best = {window, area};
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&found));
    return found.window;
}

bool game_in_front()
{
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process == GetCurrentProcessId();
}

// Across the top of the game's window.
void place()
{
    RECT client{};
    POINT corner{};
    const HWND game = game_window();
    if (!game || !GetClientRect(game, &client) || !ClientToScreen(game, &corner))
        return;
    g_game_height = client.bottom;
    SetWindowPos(g_panel, HWND_TOPMOST, corner.x, corner.y, client.right, MulDiv(client.bottom, g_height, 100), SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// A setting the player changed in the console, kept in x3console.ini.
void keep(const wchar_t* name, int value)
{
    wchar_t text[16];
    std::swprintf(text, std::size(text), L"%d", value);
    WritePrivateProfileStringW(L"x3console", name, text, g_ini);
}

// The console's height as a percentage of the game's window.
void set_height(int percent)
{
    keep(L"height", g_height = max(15, min(100, percent)));
    place();
    InvalidateRect(g_panel, nullptr, FALSE);
}

// The text's size, in pixels at a 1080-line game window.
void set_font(int size)
{
    keep(L"font_size", g_font_size = max(10, min(40, size)));
    InvalidateRect(g_panel, nullptr, FALSE);
}

// Opens the chosen tab's log in whatever opens .log files; the game's log on All; the folder if the mod has several.
void open_log()
{
    std::wstring tab;
    {
        std::lock_guard hold(g_lock);
        tab = g_only.empty() ? L"game" : g_only;
    }
    std::wstring target;
    int count = 0;
    for (const File& f : g_files)
        if (in_tab(f.name, tab) && !count++)
            target = f.path;
    if (count > 1)
        target.erase(target.rfind(L'\\'));
    if (count)
        ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// x3console.log: what the console itself has to report. It shows in the console like any mod's log.
void log(const std::string& text)
{
    if (FILE* file = _wfopen(g_log, L"a")) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        std::fprintf(file, "%02d:%02d:%02d.%03d %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, text.c_str());
        std::fclose(file);
    }
}

// Everything that decides whether the cursor can be seen and moved, for the log: more than one program
// in the game's process can hide or hold it, and which one does depends on the player's setup.
std::string mouse_state()
{
    CURSORINFO info{sizeof info};
    GetCursorInfo(&info);
    RECT clip{}, client{};
    GetClipCursor(&clip);
    POINT corner{};
    const HWND game = game_window();
    if (game) {
        GetClientRect(game, &client);
        ClientToScreen(game, &corner);
    }
    const HWND under = WindowFromPoint(info.ptScreenPos);
    wchar_t type[64] = L"none";
    GetClassNameW(under, type, 64);
    DWORD process = 0;
    GetWindowThreadProcessId(under, &process);
    const int count = ShowCursor(TRUE) - 1; // this thread's own count
    ShowCursor(FALSE);
    char hide[16] = "unset";
    GetEnvironmentVariableA("LARP_HIDE_PAD_CURSOR", hide, sizeof hide);
    char out[640];
    std::snprintf(out, sizeof out,
                  "mouse: showing=%d shape=%s at %ld,%ld; held inside %ld,%ld to %ld,%ld (screen %dx%d); game %ld,%ld %ldx%ld; under it: %s (%ls); "
                  "console thread's show count %d; LARP_HIDE_PAD_CURSOR=%s; unlock sent=%d",
                  (info.flags & CURSOR_SHOWING) != 0, info.hCursor ? "set" : "none", info.ptScreenPos.x, info.ptScreenPos.y, clip.left, clip.top, clip.right,
                  clip.bottom, GetSystemMetrics(SM_CXVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN), corner.x, corner.y, client.right, client.bottom,
                  under == g_panel ? "the console" : under == game ? "the game" : process == GetCurrentProcessId() ? "another window of the game's" : "another program", type,
                  count, hide, g_unlocked);
    return out;
}

void settings_item(int row, int by);

// "mouse" turns Free the mouse over, and "mouse on" or "mouse off" sets it, so it can be put back with
// no mouse at all; "mouse info" logs where the cursor is and what holds or hides it.
void cmd_mouse(const char* args, void*)
{
    std::string_view asked = args;
    asked = asked.substr(0, asked.find_last_not_of(' ') + 1);
    const std::string word(asked);
    const bool on = !_stricmp(word.c_str(), "on"), off = !_stricmp(word.c_str(), "off");
    if (!_stricmp(word.c_str(), "info"))
        log(mouse_state());
    else if (word.empty() || (on && !g_free_mouse) || (off && g_free_mouse))
        settings_item(2, 1);
    else if (!on && !off)
        add(L"console", "\x1b[31mmouse takes on, off or info\x1b[0m");
}

// The runner holds the mouse for the camera and hides the cursor; its own unlock is F6, handled by the
// game's window. Ask for that when the console opens with the cursor held, and give it back on closing.
// shortcut: if the game goes from the world to a menu of its own while the console is open, the F6 on
// closing is ignored there and the cursor stays free until the player presses F6.
void free_mouse(bool on)
{
    const HWND game = game_window();
    if (!g_free_mouse || !game || on == g_unlocked)
        return;
    CURSORINFO info{sizeof info};
    if (on && GetCursorInfo(&info) && (info.flags & CURSOR_SHOWING) && info.hCursor)
        return; // free already
    g_unlocked = on;
    PostMessageW(game, WM_KEYDOWN, VK_F6, 0);
}

// TrueKeys reads the mouse as raw input, which no hook can keep from it. While the console is open its
// registration is pointed at the console's window, the way the runner's own menu does it, and given back after.
void take_raw_mouse(bool take)
{
    RAWINPUTDEVICE list[16], *mouse = nullptr;
    UINT count = 16;
    if (GetRegisteredRawInputDevices(list, &count, sizeof(RAWINPUTDEVICE)) == static_cast<UINT>(-1))
        return;
    for (UINT i = 0; i < count; ++i)
        if (list[i].usUsagePage == 1 && list[i].usUsage == 2)
            mouse = &list[i];
    wchar_t type[64]{};
    if (take && !g_raw_ours && mouse && GetClassNameW(mouse->hwndTarget, type, 64) && !std::wcscmp(type, L"TruekeysRawMouseInput")) {
        g_raw_was = *mouse;
        mouse->hwndTarget = g_panel;
        mouse->dwFlags = 0;
        g_raw_ours = RegisterRawInputDevices(mouse, 1, sizeof(RAWINPUTDEVICE)) != 0;
        log(g_raw_ours ? "took the mouse from TrueKeys" : "could not take the mouse from TrueKeys");
    } else if (!take && g_raw_ours) {
        g_raw_ours = false;
        if (mouse && mouse->hwndTarget == g_panel) // never over a later owner's
            RegisterRawInputDevices(&g_raw_was, 1, sizeof(RAWINPUTDEVICE));
    }
}

void show(bool open)
{
    if (open != g_open) {
        take_raw_mouse(open && g_free_mouse);
        log((open ? "opened; " : "closed; ") + mouse_state());
        free_mouse(open);
        while (open && ShowCursor(TRUE) < 0) // over the console the cursor is ours to show
            ;
        g_open_ticks = 0;
        g_mouse_in = g_held = g_picked = false;
        g_sliding = 0;
        g_focus = -1;
    }
    g_open = open;
    g_hover_kind = -1;
    g_menu = 0;
    g_sub = false;
    if (open) {
        place();
        InvalidateRect(g_panel, nullptr, FALSE);
    } else {
        ShowWindow(g_panel, SW_HIDE);
        frame_show(nullptr, 0, 0, 0);
    }
}

// The chosen line format's place among the presets; kFormCount for one of the player's own.
int form_at()
{
    for (int i = 0; i < kFormCount; ++i)
        if (g_form == kForms[i].form)
            return i;
    return kFormCount;
}

const wchar_t* form_name() { return form_at() < kFormCount ? kForms[form_at()].name : L"custom"; }

// shortcut: one cell per UTF-16 unit, so wide (CJK) characters and emoji overlap; measure each run if logs ever hold them.
void draw_line(HDC dc, const Line& line, int x, int y, int cols, int cell, int row_height)
{
    for (std::size_t k = 0; k < line.spans.size(); ++k) {
        int at = line.spans[k].start;
        const int end = k + 1 < line.spans.size() ? line.spans[k + 1].start : static_cast<int>(line.text.size());
        SetTextColor(dc, line.spans[k].colour);
        while (at < end) { // a long line carries on in the rows below
            const int n = min(end - at, cols - at % cols);
            TextOutW(dc, x + at % cols * cell, y + at / cols * row_height, line.text.c_str() + at, n);
            at += n;
        }
    }
}

// With g_lock held, on the console's thread: the commands the typed word could still become, by name.
// None once a space is typed: the command is chosen then.
std::vector<Command> candidates()
{
    std::vector<Command> out;
    const std::string typed = utf8(g_input);
    if (typed.empty() || typed.find(' ') != typed.npos)
        return out;
    for (const Command& c : g_commands)
        if (!_strnicmp(c.name.c_str(), typed.c_str(), typed.size()))
            out.push_back(c);
    std::sort(out.begin(), out.end(), [](const Command& a, const Command& b) { return _stricmp(a.name.c_str(), b.name.c_str()) < 0; });
    return out;
}

// With g_lock held: what to show, dimmed, after the typed text: the rest of the likeliest command and
// its arguments' placeholders, or the placeholders not yet filled in.
std::wstring ghost(const std::vector<Command>& options)
{
    const std::string typed = utf8(g_input);
    if (!options.empty())
        return wide(options[0].name.substr(typed.size()) + (options[0].args.empty() ? "" : " " + options[0].args));
    const std::size_t space = typed.find(' ');
    if (space == typed.npos)
        return L"";
    for (const Command& c : g_commands) {
        if (_stricmp(c.name.c_str(), typed.substr(0, space).c_str()))
            continue;
        std::string_view rest = c.args; // drop a placeholder for each word typed
        for (std::size_t at = typed.find_first_not_of(' ', space); at != typed.npos && !rest.empty(); at = typed.find_first_not_of(' ', typed.find(' ', at))) {
            const std::size_t end = rest.find(' ');
            rest = end == rest.npos ? std::string_view{} : rest.substr(end + 1);
        }
        return wide((typed.back() == ' ' || rest.empty() ? "" : " ") + std::string(rest));
    }
    return L"";
}

void paint(HDC screen, bool printing = false)
{
    RECT all;
    GetClientRect(g_panel, &all);
    const HDC dc = CreateCompatibleDC(screen); // drawn off screen, then copied: no flicker
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), all.right, -all.bottom, 1, 32, BI_RGB}; // top row first; frame.cpp reads the pixels
    void* pixels = nullptr;
    const HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!bitmap) {
        DeleteDC(dc);
        return;
    }
    const HGDIOBJ old_bitmap = SelectObject(dc, bitmap);
    const int size = max(13, MulDiv(g_game_height ? g_game_height : MulDiv(all.bottom, 100, g_height), g_font_size, 1080));
    const HFONT font = CreateFontW(-size, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, g_font);
    const HFONT bold = CreateFontW(-size, 0, 0, 0, FW_BOLD, TRUE, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, g_font);
    const HGDIOBJ old_font = SelectObject(dc, font);
    const HBRUSH back = CreateSolidBrush(kBack), accent = CreateSolidBrush(kAccent), dim = CreateSolidBrush(RGB(40, 46, 58)), strip = CreateSolidBrush(RGB(20, 24, 32));
    const HBRUSH chip = CreateSolidBrush(RGB(36, 43, 58)), chip_hot = CreateSolidBrush(RGB(56, 68, 92)), accent_hot = CreateSolidBrush(RGB(80, 176, 255));
    SetBkMode(dc, TRANSPARENT);
    SIZE cell{8, 16};
    GetTextExtentPoint32W(dc, L"M", 1, &cell);
    const int pad = cell.cx, row = cell.cy + 4, bar = row + 14, high = row + 8, cols = max(20, (all.right - 2 * pad) / max(1, cell.cx));
    const int top = bar + 5, bottom = all.bottom - 3 - row - 8;
    const COLORREF black = RGB(0, 0, 0);

    FillRect(dc, &all, back);
    RECT edge{0, all.bottom - 3, all.right, all.bottom}; // the x3 look: black, square, a blue edge
    FillRect(dc, &edge, accent);
    RECT top_bar{0, 0, all.right, bar}, rule{0, bottom + 2, all.right, bottom + 3};
    FillRect(dc, &top_bar, strip);
    FillRect(dc, &rule, dim);
    for (int i = 1; i <= 3; ++i) { // the grip, bottom right: the bottom edge drags like a text box's
        const HGDIOBJ old = SelectObject(dc, GetStockObject(DC_PEN));
        SetDCPenColor(dc, kDim);
        MoveToEx(dc, all.right - 4 - i * 5, all.bottom - 6, nullptr);
        LineTo(dc, all.right - 3, all.bottom - 7 - i * 5);
        SelectObject(dc, old);
    }

    std::lock_guard hold(g_lock);
    const std::vector<std::wstring> mods = tabs();
    g_hits.clear();

    // The bar's buttons: raised boxes that lighten under the cursor, each with its key dimmed on the right
    // and, for a menu, a small arrow. One that is down is filled; one with a filter set is in blue.
    // Returns its left edge.
    auto hot = [](int kind, int item) { return (g_hover_kind == kind && g_hover_item == item) || (kind == 0 && g_focus == item); };
    int x = 4;
    auto button = [&](const std::wstring& label, bool down, bool lit, bool menu, int item) {
        const int letters = static_cast<int>(label.size());
        RECT r{x, 4, x + (letters + (menu ? 4 : 2)) * cell.cx, bar - 4};
        FillRect(dc, &r, down ? accent : hot(0, item) ? chip_hot : chip);
        RECT under{r.left, r.bottom - 2, r.right, r.bottom};
        if (hot(0, item) && !down)
            FillRect(dc, &under, accent);
        RECT text{r.left + cell.cx, r.top, r.right - cell.cx, r.bottom};
        const COLORREF colour = down ? black : lit ? kAccent : kText;
        SetTextColor(dc, colour);
        DrawTextW(dc, label.c_str(), -1, &text, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        if (menu) {
            const int cx = text.left + (letters + 1) * cell.cx, cy = (r.top + r.bottom) / 2, half = max(3, cell.cx / 2);
            const POINT arrow[] = {{cx - half, cy - half / 2}, {cx + half + 1, cy - half / 2}, {cx, cy + half / 2 + 1}};
            const HGDIOBJ brush = SelectObject(dc, GetStockObject(DC_BRUSH)), pen = SelectObject(dc, GetStockObject(NULL_PEN));
            SetDCBrushColor(dc, colour);
            Polygon(dc, arrow, 3);
            SelectObject(dc, brush);
            SelectObject(dc, pen);
        }
        g_hits.push_back({0, item, r});
        x = r.right + 4;
        return r.left;
    };
    const int game_x = button(L"Game", g_menu == 1, false, true, 0);
    const std::wstring some = g_hidden.empty() ? L"all" : std::to_wstring(std::count_if(mods.begin(), mods.end(), [](const std::wstring& m) { return !hidden(m); })) + L" of " + std::to_wstring(mods.size());
    const int mods_x = button(L"Mods: " + (g_only.empty() ? some : g_only), g_menu == 2, !g_only.empty() || !g_hidden.empty(), true, 1);
    button(std::wstring(L"Level: ") + kLevels[g_level], false, g_level > 0, false, 2);
    button(L"Clear", false, false, false, 3);
    const int settings_x = button(L"Settings", g_menu == 3, false, true, 4);

    // The name, top right: a blue block whose left side slants up from its bottom corner. A click opens its page.
    const std::wstring name = L"x3Console " TEXT(X3CONSOLE_VERSION);
    const int badge = all.right - (static_cast<int>(name.size()) + 2) * cell.cx - bar / 2;
    const POINT shape[] = {{badge, bar}, {badge + bar / 2, 0}, {all.right + 1, 0}, {all.right + 1, bar}};
    const HGDIOBJ old_brush = SelectObject(dc, hot(5, 0) ? accent_hot : accent), old_pen = SelectObject(dc, GetStockObject(NULL_PEN));
    Polygon(dc, shape, 4);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    RECT name_box{badge + bar / 2, 0, all.right - pad, bar};
    SelectObject(dc, bold);
    SetTextColor(dc, black);
    DrawTextW(dc, name.c_str(), -1, &name_box, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
    SelectObject(dc, font);
    g_hits.push_back({5, 0, {badge + bar / 2, 0, all.right, bar}});

    wchar_t status[200] = L"";
    if (g_scroll || !g_find.empty())
        std::swprintf(status, std::size(status), L"%ls%ls%.60ls", g_scroll ? L"scrolled up (End: newest)   " : L"", g_find.empty() ? L"" : L"find: ", g_find.c_str());
    RECT head{x + pad, 0, badge - pad, bar};
    SetTextColor(dc, kDim);
    DrawTextW(dc, status, -1, &head, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);

    IntersectClipRect(dc, 0, top, all.right, bottom); // the log: newest at the bottom, working upward
    int y = bottom, skip = g_scroll;
    // While a format is being typed ("format ..."), the lines are laid out by it.
    const std::wstring form = !_wcsnicmp(g_input.c_str(), L"format ", 7) && g_input.find(L'{') != std::wstring::npos ? g_input.substr(7) : g_form;
    for (auto it = g_lines.rbegin(); it != g_lines.rend() && y > top; ++it) {
        if (!shown(*it))
            continue;
        if (skip > 0) {
            --skip;
            continue;
        }
        const Line view = layout(*it, form, g_time);
        y -= max(1, (static_cast<int>(view.text.size()) + cols - 1) / cols) * row;
        draw_line(dc, view, pad, y, cols, cell.cx, row);
    }
    SelectClipRgn(dc, nullptr);

    // The input line, with what could come next dimmed after the caret.
    const std::vector<Command> options = candidates();
    std::wstring input = L"> " + g_input, hint = ghost(options);
    if (int over = static_cast<int>(input.size() + hint.size()) + 1 - cols; over > 0) { // too long: the hint gives way, then the start
        const int less = min(over, static_cast<int>(hint.size()));
        hint.resize(hint.size() - less);
        input.erase(0, min(static_cast<int>(input.size()), over - less));
    }
    const int caret = pad + static_cast<int>(input.size()) * cell.cx;
    if (g_picked) { // the typed line, selected
        const RECT picked{pad + 2 * cell.cx, bottom + 5, caret, bottom + 9 + cell.cy};
        FillRect(dc, &picked, accent);
    }
    SetTextColor(dc, kText);
    TextOutW(dc, pad, bottom + 7, input.c_str(), static_cast<int>(input.size()));
    SetTextColor(dc, kDim);
    TextOutW(dc, caret, bottom + 7, hint.c_str(), static_cast<int>(hint.size()));
    SetTextColor(dc, kAccent);
    TextOutW(dc, caret, bottom + 7, L"_", 1);

    // Above it, the commands the typed word could be; Tab takes the first.
    const int offered = min(8, static_cast<int>(options.size()));
    std::size_t widest = 0;
    for (int i = 0; i < offered; ++i)
        widest = max(widest, options[i].name.size());
    for (int i = 0; i < offered; ++i) {
        RECT r{pad, bottom - (offered - i) * high, min(all.right - pad, pad + 110 * cell.cx), bottom - (offered - i - 1) * high};
        FillRect(dc, &r, i == 0 ? accent : strip);
        r.left += pad;
        SetTextColor(dc, i == 0 ? black : kAccent);
        DrawTextW(dc, wide(options[i].name).c_str(), -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        r.left += (static_cast<int>(widest) + 2) * cell.cx;
        r.right -= pad;
        SetTextColor(dc, i == 0 ? black : kDim);
        DrawTextW(dc, wide(options[i].args + (options[i].args.empty() ? "" : "   ") + options[i].help).c_str(), -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    }

    // A menu dropped from its button, over the log. Returns the chosen row's box, for a menu beside it.
    auto drop = [&](int left, int at, const std::vector<std::wstring>& labels, int chosen, int kind) {
        std::size_t longest = 0;
        for (const std::wstring& label : labels)
            longest = max(longest, label.size());
        const int width = (static_cast<int>(longest) + 3) * cell.cx;
        RECT box{left, at, left + width, at + static_cast<int>(labels.size()) * high + 1}, picked{};
        FillRect(dc, &box, accent);
        for (int i = 0; i < static_cast<int>(labels.size()); ++i) {
            const RECT r{left + 1, at + i * high, left + width - 1, at + (i + 1) * high};
            RECT text{r.left + pad, r.top, r.right, r.bottom};
            FillRect(dc, &r, i == chosen ? accent : strip);
            SetTextColor(dc, i == chosen ? black : kText);
            DrawTextW(dc, labels[i].c_str(), -1, &text, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
            g_hits.push_back({kind, i, r});
            if (i == chosen)
                picked = r;
        }
        return picked;
    };
    if (g_menu == 1) {
        std::vector<std::wstring> labels;
        for (const Item& item : kGameMenu)
            labels.push_back(item.label);
        drop(game_x, bar, labels, g_menu_row, 2);
    } else if (g_menu == 2) { // every mod, with how many errors it has logged
        std::vector<int> errors(mods.size() + 1);
        for (const Line& line : g_lines)
            if (line.level == 2 && line.source != 0) {
                ++errors[0];
                for (std::size_t i = 0; i < mods.size(); ++i)
                    errors[i + 1] += in_tab(g_sources[line.source], mods[i]);
            }
        std::vector<std::wstring> labels;
        for (std::size_t i = 0; i <= mods.size(); ++i) // a press shows or hides a mod's lines
            labels.push_back((i ? (hidden(mods[i - 1]) ? L"[ ] " : L"[x] ") + mods[i - 1] : L"Show everything") +
                             (errors[i] ? L"  (" + std::to_wstring(errors[i]) + (errors[i] == 1 ? L" error)" : L" errors)") : L"") + (i ? L"  >" : L""));
        const RECT picked = drop(mods_x, bar, labels, g_menu_row, 2);
        if (g_sub && g_menu_row >= 1 && g_menu_row <= static_cast<int>(mods.size())) { // the mod's own menu, with the rows it added
            std::vector<std::wstring> rows(std::begin(kModMenu), std::end(kModMenu));
            for (const Button& b : buttons_of(mods[g_menu_row - 1]))
                rows.push_back(b.label);
            drop(picked.right + 1, picked.top, rows, g_sub_row, 4);
        }
    } else if (g_menu == 3) { // each row acts at once and the menu stays, to press again
        drop(settings_x, bar,
             {std::wstring(L"Text size") + std::wstring(27, L' ') + std::to_wstring(g_sliding == 1 ? g_slide_value : g_font_size),
              std::wstring(L"Height") + std::wstring(30, L' ') + std::to_wstring(g_sliding == 2 ? g_slide_value : g_height) + L"%",
              std::wstring(L"Free the mouse:   ") + (g_free_mouse ? L"on" : L"off"),
              std::wstring(L"Draw in the game: ") + (g_draw_wanted ? L"on" : L"off") + (g_draw_wanted != g_draw_in_game ? L"  (from the next start)" : L""),
              std::wstring(L"Line format:      ") + form_name() + L"   " + g_form, std::wstring(L"Time format:      ") + kTimes[g_time], L"Edit the line format..."},
             g_menu_row, 2);
        // The first two rows are sliders: a track from the 14th to the 34th cell, dragged or moved with left and right.
        const int values[] = {(g_sliding == 1 ? g_slide_value : g_font_size) - 10, (g_sliding == 2 ? g_slide_value : g_height) - 15}, spans[] = {18, 85};
        for (int i = 0; i < 2; ++i) {
            const RECT r = g_hits[g_hits.size() - kSettingsItems + i].where;
            const int middle = (r.top + r.bottom) / 2, left = r.left + pad + 14 * cell.cx, right = left + 20 * cell.cx;
            const int at = left + MulDiv(right - left, min(values[i], spans[i]), spans[i]);
            const bool chosen = g_menu_row == i;
            g_track[i] = {left, r.top, right, r.bottom};
            const RECT track{left, middle - 1, right, middle + 2}, done{left, middle - 1, at, middle + 2}, knob{at - 3, r.top + 6, at + 4, r.bottom - 6};
            FillRect(dc, &track, chosen ? chip_hot : dim);
            FillRect(dc, &done, chosen ? static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)) : accent);
            FillRect(dc, &knob, static_cast<HBRUSH>(GetStockObject(chosen ? BLACK_BRUSH : WHITE_BRUSH)));
        }
    }

    if (g_mouse_in) { // a cursor of our own: in the world the game hides the system's
        const int s = max(2, size / 8);
        POINT arrow[] = {{0, 0}, {0, 8}, {2, 6}, {4, 10}, {5, 9}, {3, 6}, {6, 6}};
        for (POINT& p : arrow)
            p = {g_mouse.x + p.x * s, g_mouse.y + p.y * s};
        const HGDIOBJ was_brush = SelectObject(dc, GetStockObject(WHITE_BRUSH)), was_pen = SelectObject(dc, GetStockObject(BLACK_PEN));
        Polygon(dc, arrow, 7);
        SelectObject(dc, was_brush);
        SelectObject(dc, was_pen);
    }

    // shortcut: the whole picture goes to the frame on every change, a mouse move included; send only the changed rows if it ever costs frames.
    if (g_draw_in_game && (g_open || printing)) {
        GdiFlush();
        frame_show(pixels, all.right, all.bottom, g_game_height ? g_game_height : MulDiv(all.bottom, 100, g_height));
    }
    BitBlt(screen, 0, 0, all.right, all.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old_font);
    SelectObject(dc, old_bitmap);
    DeleteObject(font);
    DeleteObject(bold);
    DeleteObject(back);
    DeleteObject(accent);
    DeleteObject(dim);
    DeleteObject(strip);
    DeleteObject(chip);
    DeleteObject(chip_hot);
    DeleteObject(accent_hot);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

void scroll(int by)
{
    std::lock_guard hold(g_lock);
    const int most = static_cast<int>(std::count_if(g_lines.begin(), g_lines.end(), shown)) - 1;
    g_scroll = max(0, min(max(0, most), g_scroll + by));
}

void submit()
{
    if (g_input.empty())
        return;
    const std::wstring line = std::move(g_input);
    g_input.clear();
    if (g_history.empty() || g_history.back() != line)
        g_history.push_back(line);
    g_history_at = g_history.size();
    add(L"console", "\x1b[94m> " + utf8(line) + "\x1b[0m");
    x3console_run(utf8(line).c_str());
}

void paste()
{
    if (!OpenClipboard(nullptr))
        return;
    if (const HANDLE data = GetClipboardData(CF_UNICODETEXT))
        if (auto* text = static_cast<const wchar_t*>(GlobalLock(data))) {
            for (; *text && *text != L'\n' && *text != L'\r' && g_input.size() < kMostInput; ++text)
                if (*text >= 0x20)
                    g_input += *text;
            GlobalUnlock(data);
        }
    CloseClipboard();
}

// The character a key press types, in the game's keyboard layout.
// shortcut: dead keys (´ then e) do not combine, since the hook must leave the keyboard's state alone.
void type(const KBDLLHOOKSTRUCT& key)
{
    BYTE state[256]{};
    for (const int held : {VK_SHIFT, VK_CONTROL, VK_MENU})
        state[held] = GetAsyncKeyState(held) < 0 ? 0x80 : 0;
    state[VK_CAPITAL] = GetKeyState(VK_CAPITAL) & 1;
    wchar_t out[8];
    const int n = ToUnicodeEx(key.vkCode, key.scanCode, state, out, 8, 4, GetKeyboardLayout(GetWindowThreadProcessId(GetForegroundWindow(), nullptr)));
    for (int i = 0; i < n && g_input.size() < kMostInput; ++i)
        if (out[i] >= 0x20)
            g_input += out[i];
}

int mod_rows()
{
    std::lock_guard hold(g_lock);
    return static_cast<int>(tabs().size()) + 1;
}

// The rows of the menu beside the chosen mod: the console's, then the mod's own.
int sub_rows()
{
    std::lock_guard hold(g_lock);
    const std::vector<std::wstring> mods = tabs();
    return kModItems + (g_menu_row >= 1 && g_menu_row <= static_cast<int>(mods.size()) ? static_cast<int>(buttons_of(mods[g_menu_row - 1]).size()) : 0);
}

// A row of the Mods menu was pressed: its lines show or hide. The first row shows everything again.
void toggle_mod(int row)
{
    std::wstring kept;
    {
        std::lock_guard hold(g_lock);
        const std::vector<std::wstring> mods = tabs();
        if (row > static_cast<int>(mods.size()))
            return;
        if (!row)
            g_hidden.clear();
        else if (const auto it = std::find(g_hidden.begin(), g_hidden.end(), mods[row - 1]); it != g_hidden.end())
            g_hidden.erase(it);
        else
            g_hidden.push_back(mods[row - 1]);
        g_only.clear();
        g_scroll = 0;
        for (const std::wstring& tab : g_hidden)
            kept += (kept.empty() ? L"" : L"|") + tab;
    }
    WritePrivateProfileStringW(L"x3console", L"hidden", kept.c_str(), g_ini);
}

// A slider of the Settings menu follows the cursor. Its setting changes when it is let go: changed
// while dragged, the text and the menu with it would move under the cursor.
void slide(POINT at)
{
    const RECT& track = g_track[g_sliding - 1];
    const int along = max(0L, min(track.right - track.left, at.x - track.left)), whole = max(1L, track.right - track.left);
    g_slide_value = g_sliding == 1 ? 10 + MulDiv(along, 18, whole) : 15 + MulDiv(along, 17, whole) * 5;
}

// A row of the Settings menu: a slider moves by `by` steps, a switch turns over.
void settings_item(int row, int by)
{
    if (row == 0) {
        set_font(max(10, min(28, g_font_size + by)));
    } else if (row == 1) {
        set_height(g_height + 5 * by);
    } else if (row == 3) {
        keep(L"draw_in_game", g_draw_wanted = !g_draw_wanted);
    } else if (row == 4) { // through the presets, and the player's own if there is one
        const int count = kFormCount + !g_custom_form.empty(), next = (form_at() + count + by) % count;
        g_form = next < kFormCount ? kForms[next].form : g_custom_form;
        WritePrivateProfileStringW(L"x3console", L"line", g_form.c_str(), g_ini);
    } else if (row == 5) {
        keep(L"time", g_time = (g_time + 3 + by) % 3);
    } else if (row == 6) { // into the command line, where the lines follow what is typed; Enter keeps it
        g_menu = 0;
        g_input = L"format " + g_form;
    } else {
        free_mouse(false); // hand back what we hold before the switch goes off
        keep(L"free_mouse", g_free_mouse = !g_free_mouse);
        free_mouse(true);
        take_raw_mouse(g_free_mouse); // off: the mouse stays the game's, and the menus are worked by the keys
        add(L"console", g_free_mouse ? "the mouse is the console's while it is open"
                                     : "the mouse stays with the game; Enter on this row, or \x1b[94mmouse\x1b[0m, gives it back");
    }
}

// A button of the bar, by a click or Tab and Enter: Game, Mods, Level, Clear, Settings.
void bar_button(int item)
{
    static constexpr int menus[] = {1, 2, 0, 0, 3};
    if (menus[item]) {
        g_menu = g_menu == menus[item] ? 0 : menus[item];
        g_menu_row = 0;
        g_sub = false;
    } else if (item == 2) {
        std::lock_guard hold(g_lock);
        g_level = (g_level + 1) % 3;
        g_scroll = 0;
    } else {
        cmd_clear(nullptr, nullptr);
    }
}

// What a row of a menu does is posted to the console's thread's queue, since some of it is slow.
void post_menu_item() { PostMessageW(g_panel, kMenuItem, g_menu, g_menu_row | (g_sub ? g_sub_row << 16 : 0)); }

void menu_item(int menu, int row, int sub)
{
    g_menu = 0;
    g_sub = false;
    if (menu == 1 && row < kGameItems) {
        x3console_run(kGameMenu[row].command);
    } else if (menu == 2) {
        std::string press;
        {
            std::lock_guard hold(g_lock);
            const std::vector<std::wstring> mods = tabs();
            if (row < 1 || row > static_cast<int>(mods.size()))
                return;
            const std::vector<Button> own = buttons_of(mods[row - 1]);
            if (sub >= kModItems && sub - kModItems < static_cast<int>(own.size())) {
                press = "press " + utf8(mods[row - 1]) + " " + utf8(own[sub - kModItems].label);
            } else {
                g_only = mods[row - 1];
                g_scroll = 0;
            }
        }
        if (!press.empty())
            x3console_run(press.c_str());
        else if (sub == 1)
            open_log();
        else if (sub == 2)
            cmd_copy(nullptr, nullptr);
        else if (sub == 3)
            cmd_save(nullptr, nullptr);
    }
}

// A key while a menu is down: up and down move, Enter or right goes in, left or Esc comes out.
void menu_key(UINT vk)
{
    const int rows = g_sub ? sub_rows() : g_menu == 1 ? kGameItems : g_menu == 3 ? kSettingsItems : mod_rows();
    int& at = g_sub ? g_sub_row : g_menu_row;
    if (vk == VK_UP || vk == VK_DOWN) {
        at = (at + (vk == VK_UP ? rows - 1 : 1)) % rows;
    } else if (g_menu == 3 && (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_RETURN)) {
        if (g_menu_row < 2 ? vk != VK_RETURN : g_menu_row >= 4 || vk != VK_LEFT) // sliders take left and right; switches Enter or right; choices all three
            settings_item(g_menu_row, vk == VK_LEFT ? -1 : 1);
    } else if (vk == VK_RETURN || vk == VK_RIGHT) {
        if (g_menu == 2 && !g_sub && vk == VK_RETURN) {
            toggle_mod(g_menu_row);
        } else if (g_menu == 2 && !g_sub) {
            g_sub = g_menu_row >= 1;
            g_sub_row = 0;
        } else if (vk == VK_RETURN) {
            post_menu_item();
        }
    } else if (vk == VK_LEFT || vk == VK_ESCAPE) {
        if (g_sub)
            g_sub = false;
        else if (vk == VK_ESCAPE)
            g_menu = 0;
    }
}

// What was drawn under a point of the panel; kind -1 for nothing. The menus, drawn last, are on top.
Hit hit_at(POINT at)
{
    for (auto it = g_hits.rbegin(); it != g_hits.rend(); ++it)
        if (PtInRect(&it->where, at))
            return *it;
    return {-1, 0, {}};
}

// Our own cursor takes a step, and stays in the game's window.
void step(LONG dx, LONG dy)
{
    RECT panel{};
    GetClientRect(g_panel, &panel);
    g_mouse.x = max(0L, min(panel.right - 1, g_mouse.x + dx));
    g_mouse.y = max(0L, min(max(panel.bottom, static_cast<LONG>(g_game_height)) - 1, g_mouse.y + dy));
}

LRESULT CALLBACK panel_proc(HWND window, UINT message, WPARAM w, LPARAM l)
{
    static int ticks = 0;
    const POINT at{static_cast<short>(LOWORD(l)), static_cast<short>(HIWORD(l))}; // of a mouse message
    RECT all;
    GetClientRect(window, &all);
    switch (message) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        paint(BeginPaint(window, &ps));
        EndPaint(window, &ps);
        return 0;
    }
    case WM_PRINTCLIENT: // draws into a picture, without the window being on screen
        paint(reinterpret_cast<HDC>(w), true);
        return 0;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE; // a click never takes the focus from the game
    case WM_LBUTTONDOWN: {
        if (at.y >= all.bottom - kGrip) { // the bottom edge: drag to resize
            g_sizing = true;
            SetCapture(window);
            return 0;
        }
        const Hit hit = hit_at(at);
        if (hit.kind == 0) {
            bar_button(hit.item);
        } else if (hit.kind == 2 && g_menu == 3 && hit.item < 2) { // a slider: it follows the cursor until the button is let go
            g_sliding = hit.item + 1;
            SetCapture(window);
            slide(at);
        } else if (hit.kind == 2 && g_menu == 3) {
            g_menu_row = hit.item; // the keys carry on from the row clicked: Enter on Free the mouse turns it back on
            settings_item(hit.item, 1);
        } else if (hit.kind == 2 && g_menu == 2) { // a mod: its lines show or hide
            g_menu_row = hit.item;
            toggle_mod(hit.item);
        } else if (hit.kind == 2 || hit.kind == 4) {
            (hit.kind == 4 ? g_sub_row : g_menu_row) = hit.item;
            post_menu_item();
        } else { // anywhere else puts the menus away
            g_menu = 0;
            g_sub = false;
            if (hit.kind == 5)
                ShellExecuteW(nullptr, L"open", kHome, nullptr, nullptr, SW_SHOWNORMAL);
        }
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEMOVE: {
        g_mouse = at;
        g_mouse_in = true;
        if (g_sliding) {
            slide(at);
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }
        if (g_sizing) { // the bottom edge follows the cursor
            if (g_game_height)
                SetWindowPos(window, nullptr, 0, 0, all.right, max(MulDiv(g_game_height, 15, 100), min(g_game_height, static_cast<int>(at.y))), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        const Hit hit = hit_at(at); // a menu's choice follows the cursor, and a mod's own menu comes out under it
        if (hit.kind == 2) {
            if (g_menu_row != hit.item)
                g_sub_row = 0;
            g_menu_row = hit.item;
            g_sub = g_menu == 2 && hit.item >= 1;
        } else if (hit.kind == 4) {
            g_sub_row = hit.item;
        }
        g_hover_kind = hit.kind;
        g_hover_item = hit.item;
        InvalidateRect(window, nullptr, FALSE); // every move: the cursor is drawn by us
        if (!g_held) { // held, the system's cursor is elsewhere and would count as gone at once
            TRACKMOUSEEVENT leave{sizeof leave, TME_LEAVE, window, 0};
            TrackMouseEvent(&leave);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g_held)
            return 0;
        g_mouse_in = false;
        g_hover_kind = -1;
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_INPUT: { // the mouse we hold in TrueKeys' place: its steps move our cursor
        RAWINPUT in;
        UINT size = sizeof in;
        if (g_held && GetRawInputData(reinterpret_cast<HRAWINPUT>(l), RID_INPUT, &in, &size, sizeof(RAWINPUTHEADER)) != static_cast<UINT>(-1) && in.header.dwType == RIM_TYPEMOUSE &&
            !(in.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) && (in.data.mouse.lLastX || in.data.mouse.lLastY)) {
            step(in.data.mouse.lLastX, in.data.mouse.lLastY);
            PostMessageW(window, WM_MOUSEMOVE, 0, MAKELPARAM(g_mouse.x, g_mouse.y));
        }
        break; // Windows frees the input
    }
    case WM_LBUTTONUP:
        if (g_sliding) {
            g_sliding == 1 ? set_font(g_slide_value) : set_height(g_slide_value);
            g_sliding = 0;
            ReleaseCapture();
        }
        if (g_sizing) {
            g_sizing = false;
            ReleaseCapture();
            if (g_game_height)
                set_height(MulDiv(all.bottom, 100, g_game_height));
        }
        return 0;
    case WM_SETCURSOR: // ours is drawn in the panel; the system's would be a second one where it shows at all
        SetCursor(nullptr);
        return TRUE;
    case WM_MOUSEWHEEL:
        scroll(GET_WHEEL_DELTA_WPARAM(w) > 0 ? 3 : -3);
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_CHAR: // never sent in the game (the panel has no focus); lets a picture show typed text
        if (w >= 0x20 && g_input.size() < kMostInput)
            g_input += static_cast<wchar_t>(w);
        return 0;
    case WM_SIZE: InvalidateRect(window, nullptr, FALSE); return 0;
    case kMenuItem:
        menu_item(static_cast<int>(w), LOWORD(l), HIWORD(l));
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_TIMER:
        if (ticks++ % 8 == 0) // a mod may make its log at any time
            find_logs(g_dir, L"", true);
        for (File& f : g_files)
            poll(f);
        // Drawn in the game's frames, the window stays for the mouse but is all but invisible.
        if (g_open && ++g_open_ticks == 4)
            log("1 s after opening; " + mouse_state());
        // Drawn in the game's frames, the window stays for the mouse but is all but invisible. When no frame
        // has the console in it, the window shows it. Decided once it has been up a moment, and kept for next time.
        if (static BYTE alpha = 235; g_open && g_open_ticks >= 2 && alpha != (g_draw_in_game && frame_ready() ? 1 : 235))
            SetLayeredWindowAttributes(window, 0, alpha = alpha == 235 ? 1 : 235, LWA_ALPHA);
        if (g_open && !game_in_front() && g_draw_in_game) {
            ShowWindow(window, SW_HIDE); // in the game's frames it stays, and keeps up with the logs
            const HDC dc = GetDC(window);
            paint(dc);
            ReleaseDC(window, dc);
        } else if (const HWND game = game_window(); g_open && !game_in_front()) {
            // Another program is in front: the console stays on the game, and under whatever is over the game.
            HWND above = game ? GetWindow(game, GW_HWNDPREV) : nullptr;
            if (above == window)
                above = GetWindow(above, GW_HWNDPREV);
            if (!game || IsIconic(game))
                ShowWindow(window, SW_HIDE);
            else // after a window that is not topmost it stops being topmost itself; none above the game: just above it
                SetWindowPos(window, above && !(GetWindowLongW(above, GWL_EXSTYLE) & WS_EX_TOPMOST) ? above : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        } else if (g_open && !g_sizing) {
            place(); // follow the game's window
        }
        return 0;
    case kSubmit:
        submit();
        [[fallthrough]];
    case kRefresh:
        if (g_open)
            InvalidateRect(window, nullptr, FALSE);
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

// Whether another program has taken this key, with the modifiers held now, as a system-wide hotkey
// (ShareX's Ctrl+Shift+C, a recorder's, a voice chat's). Windows says so only by refusing it to us,
// so it is asked for and, when given, handed straight back.
bool someone_elses_hotkey(UINT vk)
{
    UINT mods = MOD_NOREPEAT;
    if (GetAsyncKeyState(VK_CONTROL) < 0)
        mods |= MOD_CONTROL;
    if (GetAsyncKeyState(VK_MENU) < 0)
        mods |= MOD_ALT;
    if (GetAsyncKeyState(VK_SHIFT) < 0)
        mods |= MOD_SHIFT;
    if (GetAsyncKeyState(VK_LWIN) < 0 || GetAsyncKeyState(VK_RWIN) < 0)
        mods |= MOD_WIN;
    // Plain and Shift keys type; only combinations and the F-keys are worth asking about.
    if (!(mods & (MOD_CONTROL | MOD_ALT | MOD_WIN)) && !(vk >= VK_F1 && vk <= VK_F24))
        return false;
    constexpr int kProbe = 0x3C3C;
    if (RegisterHotKey(nullptr, kProbe, mods, vk)) {
        UnregisterHotKey(nullptr, kProbe);
        return false;
    }
    return GetLastError() == ERROR_HOTKEY_ALREADY_REGISTERED;
}

// Every key press of the system passes here while the game runs; only the game's own are looked at.
// While the console is open the keys are kept from the game, so typing does not also drive; but
// not other programs' hotkeys, nor anything with a Windows key held.
LRESULT CALLBACK keys(int code, WPARAM w, LPARAM l)
{
    const auto& key = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(l);
    const UINT vk = key.vkCode;
    if (code != HC_ACTION || (w != WM_KEYDOWN && w != WM_SYSKEYDOWN) || !game_in_front())
        return CallNextHookEx(nullptr, code, w, l);
    if (vk == g_open_key) {
        show(!g_open);
        return 1;
    }
    // Let through: Alt combinations (Alt+Tab), the Windows keys, Print Screen, and the modifiers,
    // whose state type() reads and which a swallowed press would never set.
    if (!g_open || w != WM_KEYDOWN || vk == VK_LWIN || vk == VK_RWIN || vk == VK_SNAPSHOT || vk == VK_CAPITAL || (vk >= VK_SHIFT && vk <= VK_MENU) ||
        (vk >= VK_LSHIFT && vk <= VK_RMENU) || GetAsyncKeyState(VK_LWIN) < 0 || GetAsyncKeyState(VK_RWIN) < 0 || someone_elses_hotkey(vk))
        return CallNextHookEx(nullptr, code, w, l);
    const bool ctrl = GetAsyncKeyState(VK_CONTROL) < 0 && GetAsyncKeyState(VK_MENU) >= 0; // Ctrl with Alt is AltGr, which types
    const bool picked = g_picked; // a selection lasts one key
    g_picked = false;
    // Tab, with nothing typed, goes along the bar's buttons (Shift+Tab back); Enter presses the one it is on.
    if (vk == VK_TAB && (g_input.empty() || g_focus >= 0)) {
        g_menu = 0;
        g_sub = false;
        const bool back = GetAsyncKeyState(VK_SHIFT) < 0;
        g_focus = g_focus < 0 ? (back ? 4 : 0) : (g_focus + (back ? 4 : 1)) % 5;
    } else if (g_focus >= 0 && !g_menu && (vk == VK_LEFT || vk == VK_RIGHT)) {
        g_focus = (g_focus + (vk == VK_LEFT ? 4 : 1)) % 5;
    } else if (g_focus >= 0 && !g_menu && (vk == VK_RETURN || vk == VK_SPACE || vk == VK_DOWN)) {
        bar_button(g_focus);
    } else if (g_focus >= 0 && !g_menu && vk == VK_ESCAPE) {
        g_focus = -1;
    } else if (ctrl && (vk == VK_OEM_PLUS || vk == VK_ADD || vk == VK_OEM_MINUS || vk == VK_SUBTRACT)) {
        set_font(g_font_size + (vk == VK_OEM_PLUS || vk == VK_ADD ? 1 : -1));
    } else if (ctrl && (vk == VK_UP || vk == VK_DOWN)) {
        set_height(g_height + (vk == VK_UP ? -5 : 5));
    } else if (g_menu) { // a menu has the keys while it is down
        menu_key(vk);
    } else
        switch (g_focus = -1, vk) { // any other key is for the command line again
        case VK_ESCAPE: show(false); return 1;
        case VK_RETURN: PostMessageW(g_panel, kSubmit, 0, 0); return 1; // run outside the hook, which Windows drops if it is slow
        case VK_TAB: {
            std::lock_guard hold(g_lock);
            if (const std::vector<Command> options = candidates(); !options.empty())
                g_input = wide(options[0].name) + L" ";
            break;
        }
        case VK_BACK:
            if (picked) {
                g_input.clear();
            } else if (ctrl) { // the last word
                while (!g_input.empty() && g_input.back() == L' ')
                    g_input.pop_back();
                while (!g_input.empty() && g_input.back() != L' ')
                    g_input.pop_back();
            } else if (!g_input.empty()) {
                g_input.pop_back();
            }
            break;
        case VK_UP:
            if (g_history_at > 0)
                g_input = g_history[--g_history_at];
            break;
        case VK_DOWN:
            if (g_history_at < g_history.size())
                g_input = ++g_history_at < g_history.size() ? g_history[g_history_at] : L"";
            break;
        case VK_PRIOR: scroll(10); break;
        case VK_NEXT: scroll(-10); break;
        case VK_HOME: scroll(1 << 20); break;
        case VK_END: scroll(-(1 << 20)); break;
        default:
            if (picked && (!ctrl || vk == 'V')) // typing or pasting replaces the selection
                g_input.clear();
            if (!ctrl) {
                type(key);
            } else if (vk == 'V') {
                paste();
            } else if (vk == 'A') {
                g_picked = !g_input.empty();
            } else if (picked && (vk == 'C' || vk == 'X')) { // the typed line; with none selected, Ctrl+C copies the log
                to_clipboard(g_input);
                if (vk == 'X')
                    g_input.clear();
                else
                    g_picked = true;
            } else if (vk == 'C') {
                cmd_copy(nullptr, nullptr);
            } else if (vk == 'F') { // find: type the words and press Enter; alone, it shows everything again
                g_input = L"find ";
            } else if (vk == 'L') {
                cmd_clear(nullptr, nullptr);
            } else if (vk == 'S') {
                cmd_save(nullptr, nullptr);
            }
        }
    InvalidateRect(g_panel, nullptr, FALSE);
    return 1;
}

// In the world the game holds the system's cursor at one point and hides it. While the console is open the
// mouse then moves a cursor of the console's own, and its buttons and wheel go to the console, not the game.
LRESULT CALLBACK mouse(int code, WPARAM w, LPARAM l)
{
    const auto& event = *reinterpret_cast<const MSLLHOOKSTRUCT*>(l);
    RECT held{}, panel{};
    POINT now{};
    if (code != HC_ACTION || !g_open || !g_free_mouse || !game_in_front() || !GetClipCursor(&held) || held.right - held.left > 2 || !GetCursorPos(&now) || !GetClientRect(g_panel, &panel)) {
        g_held = false;
        return CallNextHookEx(nullptr, code, w, l);
    }
    if (!g_held && !g_mouse_in)
        g_mouse = {panel.right / 2, panel.bottom / 2};
    g_held = g_mouse_in = true;
    // A move names the point the cursor would go to; it is kept where it is, and ours takes the step.
    // Holding the raw mouse, its own steps move ours (WM_INPUT), so the move here is only swallowed.
    if (!g_raw_ours)
        step(event.pt.x - now.x, event.pt.y - now.y);
    const LPARAM at = MAKELPARAM(g_mouse.x, g_mouse.y);
    if ((w == WM_MOUSEMOVE && !g_raw_ours) || w == WM_LBUTTONDOWN || w == WM_LBUTTONUP)
        PostMessageW(g_panel, static_cast<UINT>(w), 0, at);
    else if (w == WM_MOUSEWHEEL)
        PostMessageW(g_panel, WM_MOUSEWHEEL, MAKEWPARAM(0, HIWORD(event.mouseData)), at);
    return 1;
}

DWORD WINAPI console_thread(void* self)
{
    g_open_key = GetPrivateProfileIntW(L"x3console", L"open_key", VK_F8, g_ini);
    g_height = max(15, min(100, static_cast<int>(GetPrivateProfileIntW(L"x3console", L"height", 45, g_ini))));
    wchar_t fallback[MAX_PATH];
    ExpandEnvironmentStringsW(L"%LOCALAPPDATA%\\AmericasLauncher\\logs\\game.log", fallback, MAX_PATH);
    GetPrivateProfileStringW(L"x3console", L"game_log", fallback, g_game_log, MAX_PATH, g_ini);
    watch(g_game_log, L"game");
    // JetBrains Mono NL (OFL) is inside the DLL, so the console reads the same on every PC.
    const HINSTANCE module = static_cast<HINSTANCE>(self);
    const HRSRC found = FindResourceW(module, MAKEINTRESOURCEW(1), RT_RCDATA);
    const HGLOBAL held = found ? LoadResource(module, found) : nullptr;
    DWORD fonts = 0;
    if (held)
        AddFontMemResourceEx(LockResource(held), SizeofResource(module, found), nullptr, &fonts);
    GetPrivateProfileStringW(L"x3console", L"font", fonts ? L"JetBrains Mono NL" : L"Consolas", g_font, LF_FACESIZE, g_ini);
    if (!fonts)
        log("the console's own font could not be loaded; using Consolas");
    g_free_mouse = GetPrivateProfileIntW(L"x3console", L"free_mouse", 1, g_ini) != 0;
    g_time = min(2, static_cast<int>(GetPrivateProfileIntW(L"x3console", L"time", 1, g_ini)));
    wchar_t form[256];
    GetPrivateProfileStringW(L"x3console", L"line", kForms[0].form, form, 256, g_ini);
    g_form = form;
    if (form_at() == kFormCount)
        g_custom_form = g_form;
    wchar_t hidden_mods[1024];
    GetPrivateProfileStringW(L"x3console", L"hidden", L"", hidden_mods, 1024, g_ini);
    for (wchar_t *next = nullptr, *tab = std::wcstok(hidden_mods, L"|", &next); tab; tab = std::wcstok(nullptr, L"|", &next))
        g_hidden.push_back(tab);
    // shortcut: off unless asked for, until it has been seen through a session of the real game.
    wchar_t forced[8];
    g_draw_wanted = GetPrivateProfileIntW(L"x3console", L"draw_in_game", 0, g_ini) != 0;
    g_draw_in_game = GetEnvironmentVariableW(L"X3CONSOLE_DRAW_IN_GAME", forced, 8) ? forced[0] == L'1' : g_draw_wanted;
    if (g_draw_in_game)
        frame_install();
    g_font_size = max(10, min(40, static_cast<int>(GetPrivateProfileIntW(L"x3console", L"font_size", 16, g_ini))));

    WNDCLASSW type{};
    type.lpfnWndProc = &panel_proc;
    type.hInstance = static_cast<HINSTANCE>(self);
    type.lpszClassName = L"x3Console";
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&type);
    // Never takes the focus: the game stays the window in front. It does take clicks, for the bar.
    g_panel = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, type.lpszClassName,
                              L"x3Console", WS_POPUP, 0, 0, 800, 400, nullptr, nullptr, type.hInstance, nullptr);
    if (!g_panel)
        return 0;
    SetLayeredWindowAttributes(g_panel, 0, 235, LWA_ALPHA);
    SetTimer(g_panel, 1, 250, nullptr);
    const HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, &keys, static_cast<HINSTANCE>(self), 0);
    const HHOOK mouse_hook = SetWindowsHookExW(WH_MOUSE_LL, &mouse, static_cast<HINSTANCE>(self), 0);
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0)
        DispatchMessageW(&message);
    if (hook)
        UnhookWindowsHookEx(hook);
    if (mouse_hook)
        UnhookWindowsHookEx(mouse_hook);
    return 0;
}

} // namespace

void console_log(const std::string& text) { log(text); }

void x3console_print(const char* source, const char* text)
{
    if (text)
        add(wide(source && *source ? source : "mod"), text);
}

int x3console_register(const char* name, const char* args, const char* help, x3console_command_fn fn, void* user)
{
    if (!name || !*name || std::strchr(name, ' ') || !fn)
        return 0;
    std::lock_guard hold(g_lock);
    Command made{name, args ? args : "", help ? help : "", fn, user};
    for (Command& c : g_commands)
        if (!_stricmp(c.name.c_str(), name)) {
            c = std::move(made);
            return 1;
        }
    g_commands.push_back(std::move(made));
    return 1;
}

int x3console_add_button(const char* mod, const char* label, x3console_command_fn fn, void* user)
{
    if (!mod || !*mod || std::strchr(mod, ' ') || !label || !*label || !fn)
        return 0;
    {
        std::lock_guard hold(g_lock);
        Button made{wide(mod), wide(label), fn, user};
        const auto same = std::find_if(g_buttons.begin(), g_buttons.end(), [&](const Button& b) { return !_wcsicmp(b.mod.c_str(), made.mod.c_str()) && b.label == made.label; });
        if (same != g_buttons.end())
            *same = made;
        else
            g_buttons.push_back(made);
    }
    refresh();
    return 1;
}

int x3console_run(const char* text)
{
    std::string_view line = text ? text : "";
    line.remove_prefix(min(line.find_first_not_of(' '), line.size()));
    if (line.empty())
        return 0;
    const std::size_t space = line.find(' ');
    const std::string name(line.substr(0, space));
    std::string_view rest = space == std::string_view::npos ? std::string_view{} : line.substr(space);
    rest.remove_prefix(min(rest.find_first_not_of(' '), rest.size()));
    const std::string args(rest);
    Command found;
    {
        std::lock_guard hold(g_lock);
        for (const Command& c : g_commands)
            if (!_stricmp(c.name.c_str(), name.c_str()))
                found = c;
    }
    int ok = 0;
    if (!found.fn)
        add(L"console", "\x1b[31munknown command: " + name + "\x1b[0m (try help)");
    else if (!(ok = guarded(found.fn, args.c_str(), found.user)))
        add(L"console", "\x1b[31m" + name + " faulted\x1b[0m");
    refresh();
    return ok;
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, void*)
{
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;
    DisableThreadLibraryCalls(self);
    GetModuleFileNameW(self, g_dir, MAX_PATH);
    PathRemoveFileSpecW(g_dir);
    std::swprintf(g_ini, MAX_PATH, L"%ls\\x3console.ini", g_dir);
    std::swprintf(g_log, MAX_PATH, L"%ls\\x3console.log", g_dir);
    if (FILE* fresh = _wfopen(g_log, L"w")) // each run starts its log again
        std::fclose(fresh);
    log("x3Console " X3CONSOLE_VERSION " loaded");
    x3console_register("help", "", "lists the commands", &cmd_help, nullptr);
    x3console_register("clear", "", "empties the console", &cmd_clear, nullptr);
    x3console_register("find", "[text]", "only lines holding the text; alone, all again", &cmd_find, nullptr);
    x3console_register("source", "[mod]", "only that mod's lines (game, x3gps, ...); alone, every mod's, and lists them", &cmd_source, nullptr);
    x3console_register("level", "[all|warn|error]", "only warnings and errors, or only errors", &cmd_level, nullptr);
    x3console_register("copy", "", "copies the lines that show to the clipboard", &cmd_copy, nullptr);
    x3console_register("save", "", "saves the lines that show to a text file in the mods folder", &cmd_save, nullptr);
    x3console_register("mods", "", "opens the mods folder", &cmd_mods, nullptr);
    x3console_register("gamelog", "", "opens the game's log file", &cmd_gamelog, nullptr);
    x3console_register("quit", "", "closes the game", &cmd_quit, nullptr);
    x3console_register("format", "<preset-or-format>", "how a line is laid out; the lines follow as you type", &cmd_format, nullptr);
    x3console_register("press", "<mod> <button>", "presses a button a mod added to its menu", &cmd_press, nullptr);
    x3console_register("mouse", "[on|off|info]", "turns Free the mouse over, or on or off; info logs where the cursor is", &cmd_mouse, nullptr);
    add(L"console", "x3Console " X3CONSOLE_VERSION ": type \x1b[94mhelp\x1b[0m for the commands");
    if (const HANDLE thread = CreateThread(nullptr, 0, &console_thread, self, 0, nullptr))
        CloseHandle(thread);
    return TRUE;
}
