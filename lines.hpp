// A log line as the console draws it: the text without its escape codes, and where each colour starts.
#pragma once

#include <windows.h>

#include <string>
#include <string_view>
#include <vector>

constexpr COLORREF kBack = RGB(8, 10, 14), kAccent = RGB(0, 140, 255), kText = RGB(235, 240, 248), kDim = RGB(130, 142, 160);

struct Span {
    int start; // index into Line::text
    COLORREF colour;
};
struct Line {
    int source = 0;
    int level = 0; // 0 ordinary, 1 a warning, 2 an error
    std::wstring text;
    std::vector<Span> spans;
};

// The 256 terminal colours; the first sixteen are tuned for a black panel (black itself is a dark grey).
inline COLORREF palette(int n)
{
    static constexpr COLORREF base[16] = {
        RGB(70, 78, 92),    RGB(232, 80, 80),   RGB(80, 200, 120),  RGB(230, 190, 70),  RGB(0, 140, 255),  RGB(200, 110, 230),
        RGB(60, 200, 220),  RGB(235, 240, 248), RGB(130, 142, 160), RGB(255, 120, 120), RGB(120, 235, 150), RGB(255, 220, 110),
        RGB(90, 180, 255),  RGB(225, 150, 250), RGB(120, 230, 245), RGB(255, 255, 255),
    };
    n = n < 0 ? 0 : n > 255 ? 255 : n;
    if (n < 16)
        return base[n];
    if (n < 232) {
        n -= 16;
        auto level = [](int v) { return v ? 55 + v * 40 : 0; };
        return RGB(level(n / 36), level(n / 6 % 6), level(n % 6));
    }
    const int grey = 8 + (n - 232) * 10;
    return RGB(grey, grey, grey);
}

// How serious a line is. A level word of its own in capitals (the game log's "WARN", "ERROR") decides, the
// first one on the line; without one, a line that speaks of an error or failure is one.
inline int level_of(std::wstring_view text)
{
    static constexpr struct {
        std::wstring_view word;
        int level;
    } words[] = {{L"ERROR", 2}, {L"FATAL", 2}, {L"PANIC", 2}, {L"WARN", 1}, {L"WARNING", 1}, {L"INFO", 0}, {L"DEBUG", 0}, {L"TRACE", 0}};
    auto letter = [](wchar_t c) { return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z'); };
    std::size_t first = text.npos;
    int level = -1;
    for (const auto& w : words)
        for (std::size_t at = text.find(w.word); at != text.npos && at < first; at = text.find(w.word, at + 1))
            if ((at == 0 || !letter(text[at - 1])) && (at + w.word.size() == text.size() || !letter(text[at + w.word.size()]))) {
                first = at;
                level = w.level;
            }
    if (level >= 0)
        return level;
    std::wstring lower(text);
    for (wchar_t& c : lower)
        c = c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c + 32) : c;
    for (const wchar_t* word : {L"error", L"fail", L"exception", L"panic", L"crash"})
        if (lower.find(word) != lower.npos)
            return 2;
    return lower.find(L"warn") != lower.npos ? 1 : 0;
}

// One line of output, "[name] " in front, its ANSI colour codes (ESC [ ... m) turned into spans.
// shortcut: background colours, bold, italic and underline are read and dropped; add them to Span if wanted.
// A line laid out by a template: words holding {mod} {time} {level} {text}, with whatever stands around
// them ("[{mod}]"). A word of the template whose parts the line has none of (no time, no level) is left out.
// A time is "2026-12-21T01:14:32.652967Z" or "01:14:32.969" right after the "[name] ", shown whole (0),
// as HH:MM:SS (1) or not at all (2); a level is the capital word after it (INFO, WARN, ERROR, ...).
inline Line layout(const Line& line, std::wstring_view form, int time)
{
    const std::wstring& t = line.text;
    const std::size_t close = t.find(L"] ");
    if (t.empty() || t[0] != L'[' || close == std::wstring::npos)
        return line;
    struct Part {
        std::size_t from, to;
    };
    auto digits = [&t](std::size_t i, std::size_t n) {
        for (std::size_t k = 0; k < n; ++k)
            if (i + k >= t.size() || t[i + k] < L'0' || t[i + k] > L'9')
                return false;
        return true;
    };
    auto is = [&t](std::size_t i, wchar_t c) { return i < t.size() && t[i] == c; };
    const std::size_t at = close + 2;
    std::size_t clock = at, end = at;
    if (digits(at, 4) && is(at + 4, L'-') && digits(at + 5, 2) && is(at + 7, L'-') && digits(at + 8, 2) && (is(at + 10, L'T') || is(at + 10, L' ')))
        clock = at + 11;
    Part when{at, at};
    if (digits(clock, 2) && is(clock + 2, L':') && digits(clock + 3, 2) && is(clock + 5, L':') && digits(clock + 6, 2)) {
        end = clock + 8;
        if (is(end, L'.') || is(end, L','))
            for (++end; digits(end, 1);)
                ++end;
        end += is(end, L'Z');
        when = time == 0 ? Part{at, end} : time == 1 ? Part{clock, clock + 8} : when;
    }
    std::size_t next = end;
    while (is(next, L' '))
        ++next;
    Part level{next, next};
    for (const std::wstring_view word : {L"TRACE", L"DEBUG", L"INFO", L"WARNING", L"WARN", L"ERROR", L"FATAL"})
        if (level.to == level.from && t.compare(next, word.size(), word) == 0 && (next + word.size() == t.size() || is(next + word.size(), L' ') || is(next + word.size(), L':')))
            level.to = next + word.size();
    std::size_t rest = at; // a line with neither keeps what it starts with, indentation included
    if (end > at || level.to > level.from)
        for (rest = level.to; is(rest, L' ');)
            ++rest;
    const Part parts[] = {{1, close}, when, level, {rest, t.size()}};
    static constexpr std::wstring_view names[] = {L"{mod}", L"{time}", L"{level}", L"{text}"};

    Line out;
    out.source = line.source;
    out.level = line.level;
    auto colour_at = [&line](std::size_t i) {
        COLORREF c = kText;
        for (const Span& s : line.spans)
            if (static_cast<std::size_t>(s.start) <= i)
                c = s.colour;
        return c;
    };
    auto put = [&out](wchar_t c, COLORREF colour) {
        if (out.spans.empty() || out.spans.back().colour != colour)
            out.spans.push_back({static_cast<int>(out.text.size()), colour});
        out.text += c;
    };
    for (std::size_t i = 0; i < form.size();) {
        if (form[i] == L' ') {
            ++i;
            continue;
        }
        const std::wstring_view word = form.substr(i, form.find(L' ', i) - i);
        i += word.size();
        bool holds = false, any = false;
        COLORREF around = kDim; // what stands around a part takes the part's colour
        for (int k = 0; k < 4; ++k)
            if (word.find(names[k]) != std::wstring_view::npos) {
                holds = true;
                if (parts[k].to > parts[k].from && !any) {
                    any = true;
                    around = colour_at(parts[k].from);
                }
            }
        if (holds && !any)
            continue;
        if (!out.text.empty())
            put(L' ', kText);
        for (std::size_t j = 0; j < word.size();) {
            int part = -1;
            for (int k = 0; k < 4; ++k)
                if (word.compare(j, names[k].size(), names[k]) == 0)
                    part = k;
            if (part < 0) {
                put(word[j++], around);
                continue;
            }
            for (std::size_t c = parts[part].from; c < parts[part].to; ++c)
                put(t[c], colour_at(c));
            j += names[part].size();
        }
    }
    return out;
}

inline Line parse_line(int source, std::wstring_view name, std::wstring_view raw)
{
    Line line;
    line.source = source;
    auto mark = [&line](COLORREF c) {
        const int at = static_cast<int>(line.text.size());
        if (!line.spans.empty() && line.spans.back().start == at)
            line.spans.back().colour = c;
        else if (line.spans.empty() || line.spans.back().colour != c)
            line.spans.push_back({at, c});
    };
    mark(kAccent);
    line.text.append(L"[").append(name).append(L"] ");
    mark(kText);

    COLORREF colour = kText;
    bool dim = false;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        wchar_t c = raw[i];
        if (c == 0x1B && i + 1 < raw.size() && raw[i + 1] == L'[') {
            std::vector<int> p(1, 0);
            for (i += 2; i < raw.size() && (raw[i] < 0x40 || raw[i] > 0x7E); ++i) {
                if (raw[i] >= L'0' && raw[i] <= L'9' && p.back() < 10000)
                    p.back() = p.back() * 10 + (raw[i] - L'0');
                else if (raw[i] == L';' || raw[i] == L':')
                    p.push_back(0);
            }
            if (i >= raw.size() || raw[i] != L'm')
                continue; // some other escape sequence: dropped
            for (std::size_t k = 0; k < p.size(); ++k) {
                const int v = p[k];
                if (v == 0) {
                    colour = kText;
                    dim = false;
                } else if (v == 2) {
                    dim = true;
                } else if (v == 22) {
                    dim = false;
                } else if (v >= 30 && v <= 37) {
                    colour = palette(v - 30);
                } else if (v >= 90 && v <= 97) {
                    colour = palette(v - 82);
                } else if (v == 39) {
                    colour = kText;
                } else if ((v == 38 || v == 48) && k + 2 < p.size() && p[k + 1] == 5) {
                    if (v == 38)
                        colour = palette(p[k + 2]);
                    k += 2;
                } else if ((v == 38 || v == 48) && k + 4 < p.size() && p[k + 1] == 2) {
                    if (v == 38)
                        colour = RGB(p[k + 2] & 255, p[k + 3] & 255, p[k + 4] & 255);
                    k += 4;
                }
            }
            mark(dim && colour == kText ? kDim : colour);
            continue;
        }
        if (c == L'\t')
            c = L' ';
        if (c >= 0x20)
            line.text.push_back(c);
    }
    line.level = level_of(std::wstring_view(line.text).substr(name.size() + 3)); // not the "[name] " in front
    return line;
}
