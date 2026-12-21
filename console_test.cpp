// Checks the colour parsing and, through x3console.h as another mod would use it, the command interface.
// Run by ctest from the folder holding x3Console.dll.
#include "lines.hpp"
#include "x3console.h"

#include <cstdio>
#include <cstdlib>
#include <string>

#define CHECK(what)                                                  \
    if (!(what)) {                                                   \
        std::printf("FAILED line %d: %s\n", __LINE__, #what);        \
        std::exit(1);                                                \
    }

static std::string g_got;
static void ping(const char* args, void* user) { g_got = std::string(static_cast<const char*>(user)) + args; }
static void fault(const char*, void*) { *static_cast<volatile int*>(nullptr) = 1; }

int main()
{
    // The game log's own style: a green level, then plain text.
    const Line line = parse_line(3, L"game", L"\x1b[32m INFO\x1b[0m hi\tthere \x1b[38;5;196mred\x1b[0m\x1b[2mdim\x1b[0m \x1b[38;2;1;2;3mrgb");
    CHECK(line.text == L"[game]  INFO hi there reddim rgb");
    CHECK(line.source == 3 && line.spans.size() == 7 && line.level == 0);
    CHECK(level_of(L"2026 WARN vodka: an [error] inside") == 1 && level_of(L"12:00 ERROR x: y") == 2 && level_of(L"INFO no errors here") == 0);
    CHECK(level_of(L"route failed") == 2 && level_of(L"warning: low") == 1 && level_of(L"the default route") == 0);
    CHECK(parse_line(1, L"error-mod", L"fine").level == 0); // the mod's name is not the line
    CHECK(line.spans[0].start == 0 && line.spans[0].colour == kAccent);
    CHECK(line.spans[1].start == 7 && line.spans[1].colour == palette(2));
    CHECK(line.spans[2].start == 12 && line.spans[2].colour == kText);
    CHECK(line.spans[3].start == 22 && line.spans[3].colour == RGB(255, 0, 0));
    CHECK(line.spans[4].start == 25 && line.spans[4].colour == kDim);
    CHECK(line.spans[5].start == 28 && line.spans[5].colour == kText);
    CHECK(line.spans[6].start == 29 && line.spans[6].colour == RGB(1, 2, 3));
    CHECK(parse_line(0, L"a", L"x\x1b[2K\x1b[").text == L"[a] x"); // other and cut-off sequences are dropped

    // Without the console installed every call is a no-op.
    x3console_print("test", "nobody hears this");
    CHECK(!x3console_register("ping", "", "", &ping, nullptr) && !x3console_run("ping"));

    CHECK(LoadLibraryW(L"x3Console.dll"));
    static char user[] = "got:";
    CHECK(x3console_register("ping", "<text>", "answers", &ping, user));
    CHECK(!x3console_register("two words", "", "", &ping, nullptr));
    CHECK(x3console_run("  PING   hello there") && g_got == "got:hello there");
    CHECK(x3console_run("ping") && g_got == "got:");
    CHECK(!x3console_run("nosuch") && !x3console_run(""));
    const Line stamped = parse_line(1, L"game", L"\x1b[2m2026-12-21T01:14:32.652967Z\x1b[0m \x1b[32m INFO\x1b[0m host: up");
    const wchar_t* const full = L"[{mod}] {time} {level} {text}";
    CHECK(layout(stamped, full, 0).text == L"[game] 2026-12-21T01:14:32.652967Z INFO host: up");
    CHECK(layout(stamped, full, 1).text == L"[game] 01:14:32 INFO host: up" && layout(stamped, full, 2).text == L"[game] INFO host: up");
    CHECK(layout(stamped, L"{time} [{mod}] [{level}] {text}", 1).text == L"01:14:32 [game] [INFO] host: up");
    CHECK(layout(stamped, L"{text}", 1).text == L"host: up" && layout(stamped, L"{level}: {text}", 1).text == L"INFO: host: up");
    const Line plain = parse_line(1, L"x3gps", L"  route planned at 12:00");
    CHECK(layout(plain, L"[{mod}] [{level}] {time} {text}", 1).text == L"[x3gps]   route planned at 12:00"); // no time, no level: those words go
    CHECK(layout(parse_line(1, L"x3console", L"01:14:32.969 opened"), full, 1).text == L"[x3console] 01:14:32 opened");
    const Line laid = layout(stamped, L"[{mod}] [{level}] {text}", 1);
    CHECK(laid.spans.size() >= 3 && laid.spans[0].start == 0 && laid.spans[0].colour == kAccent && laid.level == stamped.level);
    for (std::size_t i = 1; i < laid.spans.size(); ++i)
        CHECK(laid.spans[i].start > laid.spans[i - 1].start && laid.spans[i].start < static_cast<int>(laid.text.size()));
    CHECK(x3console_run("format level") && x3console_run("format {time} <{mod}> {text}") && x3console_run("format") && x3console_run("format nonsense"));
    static char pressed[] = "pressed:"; // a button in a mod's menu, pressed by name as a click presses it
    CHECK(x3console_add_button("testmod", "Open menu", &ping, pressed) && !x3console_add_button("two words", "x", &ping, nullptr));
    CHECK(x3console_run("press TESTMOD open menu") && g_got == "pressed:");
    CHECK(x3console_add_button("testmod", "Open menu", &fault, nullptr) && x3console_run("press testmod Open menu")); // a fault is reported, not passed on
    CHECK(x3console_register("fault", "", "", &fault, nullptr) && !x3console_run("fault")); // and we are still here
    CHECK(x3console_run("help") && x3console_run("find x") && x3console_run("source") && x3console_run("level error") && x3console_run("level") && x3console_run("clear"));
    x3console_print("test", "one\r\n\x1b[31mtwo\x1b[0m\n");
    std::puts("ok");
    return 0;
}
