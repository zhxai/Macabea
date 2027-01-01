#include "core/textutil.h"

#include <algorithm>
#include <cstring>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace macabea::core {

bool is_blank(std::string_view s) {
    for (char c : s) {
        if (c != ' ' && c != '\t') return false;
    }
    return true;
}

std::string_view trim(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

size_t indent_columns(std::string_view s) {
    size_t col = 0;
    for (char ch : s) {
        if (ch == ' ') col += 1;
        else if (ch == '\t') col += 4 - (col % 4);
        else break;
    }
    return col;
}

size_t leading_whitespace(std::string_view s) {
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return i;
}

size_t skip_spaces(std::string_view s, size_t max) {
    size_t col = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if (col >= max) return i;
        char c = s[i];
        if (c == ' ') col += 1;
        else if (c == '\t') col += 4 - (col % 4);
        else return i;
    }
    return s.size();
}

bool is_ascii_punctuation(char32_t c) {
    return (c >= '!' && c <= '/') || (c >= ':' && c <= '@') || (c >= '[' && c <= '`') ||
           (c >= '{' && c <= '~');
}

// Code point ranges of general categories Pc, Pd, Pe, Pf, Pi, Po, Ps
// (Unicode 17.0.0).
static const uint32_t PUNCTUATION[][2] = {
    {0x21, 0x23}, {0x25, 0x2A}, {0x2C, 0x2F}, {0x3A, 0x3B}, {0x3F, 0x40}, {0x5B, 0x5D}, {0x5F, 0x5F},
    {0x7B, 0x7B}, {0x7D, 0x7D}, {0xA1, 0xA1}, {0xA7, 0xA7}, {0xAB, 0xAB}, {0xB6, 0xB7}, {0xBB, 0xBB},
    {0xBF, 0xBF}, {0x37E, 0x37E}, {0x387, 0x387}, {0x55A, 0x55F}, {0x589, 0x58A}, {0x5BE, 0x5BE},
    {0x5C0, 0x5C0}, {0x5C3, 0x5C3}, {0x5C6, 0x5C6}, {0x5F3, 0x5F4}, {0x609, 0x60A}, {0x60C, 0x60D},
    {0x61B, 0x61B}, {0x61D, 0x61F}, {0x66A, 0x66D}, {0x6D4, 0x6D4}, {0x700, 0x70D}, {0x7F7, 0x7F9},
    {0x830, 0x83E}, {0x85E, 0x85E}, {0x964, 0x965}, {0x970, 0x970}, {0x9FD, 0x9FD}, {0xA76, 0xA76},
    {0xAF0, 0xAF0}, {0xC77, 0xC77}, {0xC84, 0xC84}, {0xDF4, 0xDF4}, {0xE4F, 0xE4F}, {0xE5A, 0xE5B},
    {0xF04, 0xF12}, {0xF14, 0xF14}, {0xF3A, 0xF3D}, {0xF85, 0xF85}, {0xFD0, 0xFD4}, {0xFD9, 0xFDA},
    {0x104A, 0x104F}, {0x10FB, 0x10FB}, {0x1360, 0x1368}, {0x1400, 0x1400}, {0x166E, 0x166E},
    {0x169B, 0x169C}, {0x16EB, 0x16ED}, {0x1735, 0x1736}, {0x17D4, 0x17D6}, {0x17D8, 0x17DA},
    {0x1800, 0x180A}, {0x1944, 0x1945}, {0x1A1E, 0x1A1F}, {0x1AA0, 0x1AA6}, {0x1AA8, 0x1AAD},
    {0x1B4E, 0x1B4F}, {0x1B5A, 0x1B60}, {0x1B7D, 0x1B7F}, {0x1BFC, 0x1BFF}, {0x1C3B, 0x1C3F},
    {0x1C7E, 0x1C7F}, {0x1CC0, 0x1CC7}, {0x1CD3, 0x1CD3}, {0x2010, 0x2027}, {0x2030, 0x2043},
    {0x2045, 0x2051}, {0x2053, 0x205E}, {0x207D, 0x207E}, {0x208D, 0x208E}, {0x2308, 0x230B},
    {0x2329, 0x232A}, {0x2768, 0x2775}, {0x27C5, 0x27C6}, {0x27E6, 0x27EF}, {0x2983, 0x2998},
    {0x29D8, 0x29DB}, {0x29FC, 0x29FD}, {0x2CF9, 0x2CFC}, {0x2CFE, 0x2CFF}, {0x2D70, 0x2D70},
    {0x2E00, 0x2E2E}, {0x2E30, 0x2E4F}, {0x2E52, 0x2E5D}, {0x3001, 0x3003}, {0x3008, 0x3011},
    {0x3014, 0x301F}, {0x3030, 0x3030}, {0x303D, 0x303D}, {0x30A0, 0x30A0}, {0x30FB, 0x30FB},
    {0xA4FE, 0xA4FF}, {0xA60D, 0xA60F}, {0xA673, 0xA673}, {0xA67E, 0xA67E}, {0xA6F2, 0xA6F7},
    {0xA874, 0xA877}, {0xA8CE, 0xA8CF}, {0xA8F8, 0xA8FA}, {0xA8FC, 0xA8FC}, {0xA92E, 0xA92F},
    {0xA95F, 0xA95F}, {0xA9C1, 0xA9CD}, {0xA9DE, 0xA9DF}, {0xAA5C, 0xAA5F}, {0xAADE, 0xAADF},
    {0xAAF0, 0xAAF1}, {0xABEB, 0xABEB}, {0xFD3E, 0xFD3F}, {0xFE10, 0xFE19}, {0xFE30, 0xFE52},
    {0xFE54, 0xFE61}, {0xFE63, 0xFE63}, {0xFE68, 0xFE68}, {0xFE6A, 0xFE6B}, {0xFF01, 0xFF03},
    {0xFF05, 0xFF0A}, {0xFF0C, 0xFF0F}, {0xFF1A, 0xFF1B}, {0xFF1F, 0xFF20}, {0xFF3B, 0xFF3D},
    {0xFF3F, 0xFF3F}, {0xFF5B, 0xFF5B}, {0xFF5D, 0xFF5D}, {0xFF5F, 0xFF65}, {0x10100, 0x10102},
    {0x1039F, 0x1039F}, {0x103D0, 0x103D0}, {0x1056F, 0x1056F}, {0x10857, 0x10857}, {0x1091F, 0x1091F},
    {0x1093F, 0x1093F}, {0x10A50, 0x10A58}, {0x10A7F, 0x10A7F}, {0x10AF0, 0x10AF6}, {0x10B39, 0x10B3F},
    {0x10B99, 0x10B9C}, {0x10D6E, 0x10D6E}, {0x10EAD, 0x10EAD}, {0x10ED0, 0x10ED0}, {0x10F55, 0x10F59},
    {0x10F86, 0x10F89}, {0x11047, 0x1104D}, {0x110BB, 0x110BC}, {0x110BE, 0x110C1}, {0x11140, 0x11143},
    {0x11174, 0x11175}, {0x111C5, 0x111C8}, {0x111CD, 0x111CD}, {0x111DB, 0x111DB}, {0x111DD, 0x111DF},
    {0x11238, 0x1123D}, {0x112A9, 0x112A9}, {0x113D4, 0x113D5}, {0x113D7, 0x113D8}, {0x1144B, 0x1144F},
    {0x1145A, 0x1145B}, {0x1145D, 0x1145D}, {0x114C6, 0x114C6}, {0x115C1, 0x115D7}, {0x11641, 0x11643},
    {0x11660, 0x1166C}, {0x116B9, 0x116B9}, {0x1173C, 0x1173E}, {0x1183B, 0x1183B}, {0x11944, 0x11946},
    {0x119E2, 0x119E2}, {0x11A3F, 0x11A46}, {0x11A9A, 0x11A9C}, {0x11A9E, 0x11AA2}, {0x11B00, 0x11B09},
    {0x11BE1, 0x11BE1}, {0x11C41, 0x11C45}, {0x11C70, 0x11C71}, {0x11EF7, 0x11EF8}, {0x11F43, 0x11F4F},
    {0x11FFF, 0x11FFF}, {0x12470, 0x12474}, {0x12FF1, 0x12FF2}, {0x16A6E, 0x16A6F}, {0x16AF5, 0x16AF5},
    {0x16B37, 0x16B3B}, {0x16B44, 0x16B44}, {0x16D6D, 0x16D6F}, {0x16E97, 0x16E9A}, {0x16FE2, 0x16FE2},
    {0x1BC9F, 0x1BC9F}, {0x1DA87, 0x1DA8B}, {0x1E5FF, 0x1E5FF}, {0x1E95E, 0x1E95F},
};

bool is_punctuation(char32_t c) {
    if (is_ascii_punctuation(c)) return true;
    size_t lo = 0, hi = sizeof(PUNCTUATION) / sizeof(PUNCTUATION[0]);
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (c < PUNCTUATION[mid][0]) hi = mid;
        else if (c > PUNCTUATION[mid][1]) lo = mid + 1;
        else return true;
    }
    return false;
}

bool is_cjk_letter(char32_t c) {
    return (c >= 0x3040 && c <= 0x30FF) || (c >= 0x3400 && c <= 0x4DBF) ||
           (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0xAC00 && c <= 0xD7AF) ||
           (c >= 0xF900 && c <= 0xFAFF) || (c >= 0x20000 && c <= 0x3FFFF);
}

bool is_cjk(char32_t c) {
    return (c >= 0x2E80 && c <= 0x2EFF) || (c >= 0x3000 && c <= 0x303F) ||
           (c >= 0x3040 && c <= 0x30FF) || (c >= 0x3400 && c <= 0x4DBF) ||
           (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) ||
           (c >= 0xAC00 && c <= 0xD7AF) || (c >= 0xFF00 && c <= 0xFFEF) ||
           (c >= 0x20000 && c <= 0x3FFFF);
}

bool is_ascii_alphanumeric(char32_t c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static DWORD ctype1(wchar_t ch) {
    WORD t = 0;
    GetStringTypeW(CT_CTYPE1, &ch, 1, &t);
    return t;
}

bool is_alphanumeric(char32_t c) {
    if (c < 0x80) return is_ascii_alphanumeric(c);
    if (c > 0xFFFF) {
        // Surrogates: most supplementary characters are letters or symbols; treat
        // CJK extensions and emoji as word characters.
        return true;
    }
    return (ctype1((wchar_t)c) & (C1_ALPHA | C1_DIGIT)) != 0;
}

bool is_word_char(char32_t c) { return is_alphanumeric(c) || c == '_'; }

bool looks_like_math(std::string_view s) {
    bool backslash = false, caret = false, brace = false;
    size_t cjk = 0, latin = 0;
    size_t i = 0;
    while (i < s.size()) {
        char32_t c = 0;
        i += utf8_decode(s, i, c);
        if (c == '\\') backslash = true;
        else if (c == '^') caret = true;
        else if (c == '{' || c == '}') brace = true;
        else if (c == '\n' || c == ' ' || c == '\t' || c == '$' || c == '&' || c == '_') {}
        else if (is_cjk(c)) cjk++;
        else if (is_ascii_alphanumeric(c)) latin++;
    }
    bool mathy = backslash || caret || brace;
    bool prose_like = cjk > 0 && cjk * 2 > latin;
    return mathy && !prose_like;
}

size_t count_leading(std::string_view s, char c) {
    size_t i = 0;
    while (i < s.size() && s[i] == c) ++i;
    return i;
}

std::string_view strip_bytes(std::string_view s, size_t n) {
    size_t end = std::min(n, s.size());
    while (end > 0 && !utf8_is_boundary(s, end)) --end;
    return s.substr(end);
}

size_t byte_len_of_chars(std::string_view s, size_t chars) {
    size_t i = 0, count = 0;
    while (i < s.size() && count < chars) {
        i = utf8_next_boundary(s, i);
        ++count;
    }
    return i;
}

std::string unescape_markup(std::string_view s) {
    if (s.find('\\') == std::string_view::npos) return std::string(s);
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        char32_t c = 0;
        size_t n = utf8_decode(s, i, c);
        if (c == '\\' && i + n < s.size()) {
            char32_t next = 0;
            size_t n2 = utf8_decode(s, i + n, next);
            if (is_ascii_punctuation(next)) {
                utf8_append(out, next);
                i += n + n2;
                continue;
            }
        }
        out.append(s.substr(i, n));
        i += n;
    }
    return out;
}

std::string percent_decode(std::string_view s) {
    if (s.find('%') == std::string_view::npos) return std::string(s);
    std::string out;
    out.reserve(s.size());
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int h = hex(s[i + 1]), l = hex(s[i + 2]);
            if (h >= 0 && l >= 0) {
                out.push_back((char)(h * 16 + l));
                i += 3;
                continue;
            }
        }
        out.push_back(s[i]);
        ++i;
    }
    return out;
}

std::vector<ColumnPos> column_positions(std::string_view text) {
    std::vector<ColumnPos> out;
    out.reserve(text.size());
    size_t col = 0, i = 0;
    while (i < text.size()) {
        char32_t c = 0;
        size_t start = i;
        i += utf8_decode(text, i, c);
        out.push_back({col, start, c});
        if (c == '\t') col += 8 - col % 8;
        else if (is_cjk(c)) col += 2;
        else col += 1;
    }
    return out;
}

std::vector<size_t> ruler_columns(std::string_view border) {
    std::vector<size_t> cols;
    bool in_run = false;
    for (const auto& p : column_positions(border)) {
        if (p.ch == '=') {
            if (!in_run) cols.push_back(p.col);
            in_run = true;
        } else {
            in_run = false;
        }
    }
    return cols;
}

std::string to_ascii_lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return out;
}

std::string to_ascii_upper(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    }
    return out;
}

bool iequals_ascii(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return false;
    }
    return true;
}

bool starts_with(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

bool ends_with(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

// ---- UTF-8 ----------------------------------------------------------------

size_t utf8_decode(std::string_view s, size_t pos, char32_t& cp) {
    if (pos >= s.size()) {
        cp = 0;
        return 0;
    }
    unsigned char b0 = (unsigned char)s[pos];
    if (b0 < 0x80) {
        cp = b0;
        return 1;
    }
    auto cont = [&](size_t k) -> bool {
        return pos + k < s.size() && ((unsigned char)s[pos + k] & 0xC0) == 0x80;
    };
    if ((b0 & 0xE0) == 0xC0 && cont(1)) {
        cp = ((char32_t)(b0 & 0x1F) << 6) | ((unsigned char)s[pos + 1] & 0x3F);
        if (cp >= 0x80) return 2;
    } else if ((b0 & 0xF0) == 0xE0 && cont(1) && cont(2)) {
        cp = ((char32_t)(b0 & 0x0F) << 12) | ((char32_t)((unsigned char)s[pos + 1] & 0x3F) << 6) |
             ((unsigned char)s[pos + 2] & 0x3F);
        if (cp >= 0x800) return 3;
    } else if ((b0 & 0xF8) == 0xF0 && cont(1) && cont(2) && cont(3)) {
        cp = ((char32_t)(b0 & 0x07) << 18) | ((char32_t)((unsigned char)s[pos + 1] & 0x3F) << 12) |
             ((char32_t)((unsigned char)s[pos + 2] & 0x3F) << 6) | ((unsigned char)s[pos + 3] & 0x3F);
        if (cp >= 0x10000 && cp <= 0x10FFFF) return 4;
    }
    cp = 0xFFFD;
    return 1;
}

void utf8_append(std::string& out, char32_t cp) {
    if (cp <= 0x7F) {
        out.push_back((char)cp);
    } else if (cp <= 0x7FF) {
        out.push_back((char)(0xC0 | (cp >> 6)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back((char)(0xE0 | (cp >> 12)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        out.push_back((char)(0xF0 | (cp >> 18)));
        out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    }
}

std::vector<char32_t> utf8_chars(std::string_view s) {
    std::vector<char32_t> out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        char32_t c = 0;
        i += utf8_decode(s, i, c);
        out.push_back(c);
    }
    return out;
}

size_t utf8_count(std::string_view s) {
    size_t n = 0, i = 0;
    while (i < s.size()) {
        char32_t c = 0;
        i += utf8_decode(s, i, c);
        ++n;
    }
    return n;
}

size_t utf8_prev_boundary(std::string_view s, size_t pos) {
    if (pos == 0) return 0;
    if (pos > s.size()) pos = s.size();
    --pos;
    while (pos > 0 && ((unsigned char)s[pos] & 0xC0) == 0x80) --pos;
    return pos;
}

size_t utf8_next_boundary(std::string_view s, size_t pos) {
    if (pos >= s.size()) return s.size();
    ++pos;
    while (pos < s.size() && ((unsigned char)s[pos] & 0xC0) == 0x80) ++pos;
    return pos;
}

bool utf8_is_boundary(std::string_view s, size_t pos) {
    if (pos == 0 || pos > s.size()) return pos <= s.size();
    if (pos == s.size()) return true;
    return ((unsigned char)s[pos] & 0xC0) != 0x80;
}

char32_t utf8_char_at(std::string_view s, size_t pos) {
    char32_t c = 0;
    utf8_decode(s, pos, c);
    return c;
}

std::string utf8_from_cp(char32_t cp) {
    std::string out;
    utf8_append(out, cp);
    return out;
}

static std::wstring to_utf16(std::string_view s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

static std::string from_utf16(const wchar_t* w, int n) {
    if (n <= 0) return std::string();
    int m = WideCharToMultiByte(CP_UTF8, 0, w, n, nullptr, 0, nullptr, nullptr);
    std::string out((size_t)m, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, n, out.data(), m, nullptr, nullptr);
    return out;
}

std::string cp_lower(char32_t cp) {
    if (cp < 0x80) {
        char c = (char)cp;
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        return std::string(1, c);
    }
    std::string u = utf8_from_cp(cp);
    std::wstring w = to_utf16(u);
    std::wstring out(w.size() + 4, L'\0');
    int n = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, w.data(), (int)w.size(), out.data(),
                          (int)out.size(), nullptr, nullptr, 0);
    if (n <= 0) return u;
    return from_utf16(out.data(), n);
}

std::string utf8_to_lower(std::string_view s) {
    if (s.empty()) return std::string();
    std::wstring w = to_utf16(s);
    std::wstring out(w.size() + 8, L'\0');
    int n = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, w.data(), (int)w.size(), out.data(),
                          (int)out.size(), nullptr, nullptr, 0);
    if (n <= 0) return std::string(s);
    return from_utf16(out.data(), n);
}

}  // namespace macabea::core
