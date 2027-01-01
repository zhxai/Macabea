// Token palettes and colour helpers.
#include "highlight.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <limits>

namespace macabea::highlight {

namespace {

constexpr Color rgb(uint8_t r, uint8_t g, uint8_t b) { return Color{r, g, b, 255}; }

std::string_view trim_sv(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\n' || s.front() == '\r' || s.front() == '\f' || s.front() == '\v')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' || s.back() == '\r' || s.back() == '\f' || s.back() == '\v')) s.remove_suffix(1);
    return s;
}

}  // namespace

Palette Palette::dark() {
    Palette p{};
    p.tokens[0] = rgb(0xd6, 0xd7, 0xd9);  // plain
    p.tokens[1] = rgb(0x8a, 0x97, 0xa3);  // comment
    p.tokens[2] = rgb(0xc8, 0x82, 0xe0);  // preproc
    p.tokens[3] = rgb(0x98, 0xc3, 0x79);  // string
    p.tokens[4] = rgb(0x56, 0xb6, 0xc2);  // char
    p.tokens[5] = rgb(0xd1, 0x9a, 0x66);  // number
    p.tokens[6] = rgb(0xc6, 0x78, 0xdd);  // keyword
    p.tokens[7] = rgb(0xe5, 0xc0, 0x7b);  // type
    p.tokens[8] = rgb(0x61, 0xaf, 0xef);  // function
    p.tokens[9] = rgb(0xd1, 0x9a, 0x66);  // constant
    p.tokens[10] = rgb(0xe0, 0x6c, 0x75); // variable
    p.tokens[11] = rgb(0x56, 0xb6, 0xc2); // operator
    p.tokens[12] = rgb(0xab, 0xb2, 0xbf); // punctuation
    p.foreground = rgb(0xd6, 0xd7, 0xd9);
    p.background = rgb(0x22, 0x26, 0x2c);
    p.faint = rgb(0x6c, 0x74, 0x82);
    p.selection = rgb(0x33, 0x46, 0x66);
    p.cursor = rgb(0x71, 0xb7, 0xff);
    return p;
}

Palette Palette::light() {
    Palette p{};
    p.tokens[0] = rgb(0x38, 0x3a, 0x42);
    p.tokens[1] = rgb(0x6a, 0x6f, 0x78);
    p.tokens[2] = rgb(0x6f, 0x42, 0xc1);
    p.tokens[3] = rgb(0x2f, 0x7d, 0x2e);
    p.tokens[4] = rgb(0x01, 0x6b, 0x98);
    p.tokens[5] = rgb(0x8a, 0x5d, 0x00);
    p.tokens[6] = rgb(0xa6, 0x26, 0xa4);
    p.tokens[7] = rgb(0x9a, 0x59, 0x00);
    p.tokens[8] = rgb(0x20, 0x58, 0xd0);
    p.tokens[9] = rgb(0x8a, 0x5d, 0x00);
    p.tokens[10] = rgb(0xad, 0x3f, 0x38);
    p.tokens[11] = rgb(0x01, 0x6b, 0x98);
    p.tokens[12] = rgb(0x69, 0x6c, 0x77);
    p.foreground = rgb(0x38, 0x3a, 0x42);
    p.background = rgb(0xf4, 0xf5, 0xf7);
    p.faint = rgb(0x80, 0x85, 0x8e);
    p.selection = rgb(0xb4, 0xd5, 0xfe);
    p.cursor = rgb(0x1a, 0x4f, 0xd6);
    return p;
}

Palette Palette::sepia() {
    Palette p{};
    p.tokens[0] = rgb(0x4a, 0x41, 0x37);
    p.tokens[1] = rgb(0x6d, 0x60, 0x55);
    p.tokens[2] = rgb(0x5b, 0x3d, 0x8f);
    p.tokens[3] = rgb(0x2f, 0x6b, 0x2f);
    p.tokens[4] = rgb(0x0f, 0x60, 0x70);
    p.tokens[5] = rgb(0x9a, 0x4a, 0x00);
    p.tokens[6] = rgb(0x8a, 0x3b, 0x8a);
    p.tokens[7] = rgb(0x8a, 0x5a, 0x00);
    p.tokens[8] = rgb(0x1f, 0x5f, 0x9e);
    p.tokens[9] = rgb(0x9a, 0x4a, 0x00);
    p.tokens[10] = rgb(0x9c, 0x2f, 0x2f);
    p.tokens[11] = rgb(0x0f, 0x60, 0x70);
    p.tokens[12] = rgb(0x5c, 0x53, 0x4a);
    p.foreground = rgb(0x4a, 0x41, 0x37);
    p.background = rgb(0xef, 0xe5, 0xd0);
    p.faint = rgb(0x8a, 0x7f, 0x73);
    p.selection = rgb(0xdc, 0xc9, 0xa4);
    p.cursor = rgb(0x1f, 0x5f, 0x9e);
    return p;
}

Palette Palette::solarized_light() {
    Palette p{};
    p.tokens[0] = rgb(0x2f, 0x48, 0x52);
    p.tokens[1] = rgb(0x56, 0x68, 0x70);
    p.tokens[2] = rgb(0x55, 0x62, 0x00);
    p.tokens[3] = rgb(0x11, 0x66, 0x60);
    p.tokens[4] = rgb(0x4f, 0x55, 0xa8);
    p.tokens[5] = rgb(0xa8, 0x3c, 0x0f);
    p.tokens[6] = rgb(0xb0, 0x24, 0x6c);
    p.tokens[7] = rgb(0x7a, 0x5c, 0x00);
    p.tokens[8] = rgb(0x18, 0x5f, 0x9a);
    p.tokens[9] = rgb(0xa8, 0x3c, 0x0f);
    p.tokens[10] = rgb(0xa5, 0x2a, 0x24);
    p.tokens[11] = rgb(0x4f, 0x55, 0xa8);
    p.tokens[12] = rgb(0x46, 0x5b, 0x64);
    p.foreground = rgb(0x2f, 0x48, 0x52);
    p.background = rgb(0xee, 0xe8, 0xd5);
    p.faint = rgb(0x6f, 0x80, 0x87);
    p.selection = rgb(0xcf, 0xe3, 0xea);
    p.cursor = rgb(0x1b, 0x6a, 0xa8);
    return p;
}

Palette Palette::solarized_dark() {
    Palette p{};
    p.tokens[0] = rgb(0xa5, 0xb5, 0xb7);
    p.tokens[1] = rgb(0x78, 0x94, 0x9c);
    p.tokens[2] = rgb(0x85, 0x99, 0x00);
    p.tokens[3] = rgb(0x2a, 0xa1, 0x98);
    p.tokens[4] = rgb(0x8c, 0x92, 0xe0);
    p.tokens[5] = rgb(0xef, 0x7a, 0x45);
    p.tokens[6] = rgb(0xec, 0x5a, 0xa2);
    p.tokens[7] = rgb(0xb5, 0x89, 0x00);
    p.tokens[8] = rgb(0x4a, 0xa3, 0xe6);
    p.tokens[9] = rgb(0xef, 0x7a, 0x45);
    p.tokens[10] = rgb(0xf0, 0x65, 0x5f);
    p.tokens[11] = rgb(0x8c, 0x92, 0xe0);
    p.tokens[12] = rgb(0x85, 0x96, 0x9a);
    p.foreground = rgb(0xa5, 0xb5, 0xb7);
    p.background = rgb(0x00, 0x2b, 0x36);
    p.faint = rgb(0x5d, 0x75, 0x7c);
    p.selection = rgb(0x0e, 0x36, 0x41);
    p.cursor = rgb(0x26, 0x8b, 0xd2);
    return p;
}

Color Palette::get(Token token) const {
    int idx = static_cast<int>(token);
    if (idx < 0 || idx >= TOKEN_COUNT) return Color{};
    return tokens[idx];
}

void Palette::set(Token token, Color color) {
    int idx = static_cast<int>(token);
    if (idx >= 0 && idx < TOKEN_COUNT) tokens[idx] = color;
}

bool Palette::apply(std::string_view key, std::string_view value, std::string* error) {
    key = trim_sv(key);
    auto color = parse_hex(value);
    if (!color) {
        if (error) *error = "\"" + std::string(value) + "\" is not #rrggbb";
        return false;
    }
    if (key == "foreground") { foreground = *color; return true; }
    if (key == "background") { background = *color; return true; }
    if (key == "faint") { faint = *color; return true; }
    if (key == "selection") { selection = *color; return true; }
    if (key == "cursor") { cursor = *color; return true; }
    auto token = token_from_key(key);
    if (!token) {
        if (error) *error = "unknown colour \"" + std::string(key) + "\"";
        return false;
    }
    tokens[static_cast<int>(*token)] = *color;
    return true;
}

std::optional<Color> parse_hex(std::string_view text) {
    std::string_view hex = trim_sv(text);
    while (!hex.empty() && hex.front() == '#') hex.remove_prefix(1);
    if (hex.size() != 3 && hex.size() != 6 && hex.size() != 8) return std::nullopt;
    uint32_t value = 0;
    for (char c : hex) {
        uint32_t digit;
        if (c >= '0' && c <= '9') digit = static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') digit = static_cast<uint32_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') digit = static_cast<uint32_t>(c - 'A' + 10);
        else return std::nullopt;
        value = (value << 4) | digit;
    }
    if (hex.size() == 3) {
        uint8_t r = static_cast<uint8_t>(((value >> 8) & 0xf) * 17);
        uint8_t g = static_cast<uint8_t>(((value >> 4) & 0xf) * 17);
        uint8_t b = static_cast<uint8_t>((value & 0xf) * 17);
        return Color{r, g, b, 255};
    }
    if (hex.size() == 6) {
        return Color{static_cast<uint8_t>((value >> 16) & 0xff), static_cast<uint8_t>((value >> 8) & 0xff),
                     static_cast<uint8_t>(value & 0xff), 255};
    }
    return Color{static_cast<uint8_t>((value >> 24) & 0xff), static_cast<uint8_t>((value >> 16) & 0xff),
                 static_cast<uint8_t>((value >> 8) & 0xff), static_cast<uint8_t>(value & 0xff)};
}

namespace {
float channel(uint8_t raw) {
    float v = static_cast<float>(raw) / 255.0f;
    if (v <= 0.03928f) return v / 12.92f;
    return std::pow((v + 0.055f) / 1.055f, 2.4f);
}
}  // namespace

float luminance(Color color) {
    return 0.2126f * channel(color.r) + 0.7152f * channel(color.g) + 0.0722f * channel(color.b);
}

float contrast(Color a, Color b) {
    float la = luminance(a), lb = luminance(b);
    float hi = la >= lb ? la : lb;
    float lo = la >= lb ? lb : la;
    return (hi + 0.05f) / (lo + 0.05f);
}

std::optional<Token> token_from_key(std::string_view key) {
    static constexpr const char* keys[TOKEN_COUNT] = {
        "plain", "comment", "preproc", "string", "char", "number", "keyword",
        "type", "function", "constant", "variable", "operator", "punctuation",
    };
    for (int i = 0; i < TOKEN_COUNT; ++i) {
        if (key == keys[i]) return static_cast<Token>(i);
    }
    return std::nullopt;
}

}  // namespace macabea::highlight
