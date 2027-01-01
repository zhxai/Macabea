// Scribble block parser, @ reader (scanner), Racket tokenizer and table
// serializer.

#include "core/parse.h"
#include "core/parse/scribble.h"
#include "core/textutil.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace macabea::core::parse::scribble {

namespace {

// ---- string / number helpers ----------------------------------------------

// Unicode White_Space characters.
bool is_char_ws(char32_t c) {
    switch (c) {
        case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x20:
        case 0x85: case 0xA0: case 0x1680:
        case 0x2000: case 0x2001: case 0x2002: case 0x2003: case 0x2004:
        case 0x2005: case 0x2006: case 0x2007: case 0x2008: case 0x2009:
        case 0x200A: case 0x2028: case 0x2029: case 0x202F: case 0x205F:
        case 0x3000:
            return true;
    }
    return false;
}

// Trim Unicode whitespace on both ends.
std::string_view str_trim(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b) {
        char32_t c = 0;
        size_t n = utf8_decode(s, a, c);
        if (n == 0 || !is_char_ws(c)) break;
        a += n;
    }
    while (b > a) {
        size_t p = utf8_prev_boundary(s, b);
        if (p >= b) break;
        char32_t c = 0;
        utf8_decode(s, p, c);
        if (!is_char_ws(c)) break;
        b = p;
    }
    return s.substr(a, b - a);
}

bool contains_ws(std::string_view s) {
    size_t i = 0;
    while (i < s.size()) {
        char32_t c = 0;
        size_t n = utf8_decode(s, i, c);
        if (n == 0) break;
        if (is_char_ws(c)) return true;
        i += n;
    }
    return false;
}

std::string_view trim_start_sp_tab(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    return s;
}

// Safe substring for in-range slices.
std::string_view sub(std::string_view s, size_t a, size_t b) {
    if (a > s.size()) a = s.size();
    if (b > s.size()) b = s.size();
    if (b < a) b = a;
    return s.substr(a, b - a);
}

bool ascii_ws(uint8_t c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 0x0c;
}

bool ascii_alpha(uint8_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool ascii_digit(uint8_t c) { return c >= '0' && c <= '9'; }
bool ascii_alnum(uint8_t c) { return ascii_alpha(c) || ascii_digit(c); }

// Index of the closing '"' of the string starting at from + 1 (or the end).
size_t string_end(std::string_view b, size_t from) {
    size_t n = b.size();
    size_t i = from + 1;
    while (i < n) {
        uint8_t c = (uint8_t)b[i];
        if (c == '\\') {
            i += 2;
        } else if (c == '"') {
            return i;
        } else {
            ++i;
        }
    }
    return n;
}

std::optional<size_t> parse_usize(std::string_view s) {
    if (s.empty()) return std::nullopt;
    size_t i = 0;
    if (s[0] == '+') i = 1;
    if (i >= s.size()) return std::nullopt;
    size_t value = 0;
    for (; i < s.size(); ++i) {
        char c = s[i];
        if (c < '0' || c > '9') return std::nullopt;
        size_t d = (size_t)(c - '0');
        if (value > (std::numeric_limits<size_t>::max() - d) / 10) return std::nullopt;
        value = value * 10 + d;
    }
    return value;
}

// Parse a float: decimal, optional exponent, inf / infinity / nan.
std::optional<float> parse_f32(std::string_view s) {
    if (s.empty()) return std::nullopt;
    size_t i = 0;
    bool neg = false;
    if (s[i] == '+' || s[i] == '-') {
        neg = s[i] == '-';
        ++i;
    }
    if (i >= s.size()) return std::nullopt;
    auto ieq_word = [&](std::string_view w) {
        if (s.size() - i != w.size()) return false;
        for (size_t k = 0; k < w.size(); ++k) {
            char c = s[i + k];
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            if (c != w[k]) return false;
        }
        return true;
    };
    if (ieq_word("inf") || ieq_word("infinity")) {
        return neg ? -std::numeric_limits<float>::infinity()
                   : std::numeric_limits<float>::infinity();
    }
    if (ieq_word("nan")) return std::numeric_limits<float>::quiet_NaN();
    size_t j = i;
    bool digits = false;
    while (j < s.size() && ascii_digit((uint8_t)s[j])) {
        ++j;
        digits = true;
    }
    if (j < s.size() && s[j] == '.') {
        ++j;
        while (j < s.size() && ascii_digit((uint8_t)s[j])) {
            ++j;
            digits = true;
        }
    }
    if (!digits) return std::nullopt;
    if (j < s.size() && (s[j] == 'e' || s[j] == 'E')) {
        ++j;
        if (j < s.size() && (s[j] == '+' || s[j] == '-')) ++j;
        bool ed = false;
        while (j < s.size() && ascii_digit((uint8_t)s[j])) {
            ++j;
            ed = true;
        }
        if (!ed) return std::nullopt;
    }
    if (j != s.size()) return std::nullopt;
    std::string tmp(s);
    return std::strtof(tmp.c_str(), nullptr);
}

// Saturating float-as-u32 cast (NaN -> 0).
uint32_t float_as_u32(float v) {
    if (!(v > 0.0f)) return 0;
    if (v >= 4294967296.0f) return std::numeric_limits<uint32_t>::max();
    return (uint32_t)v;
}

std::string unescape_string(std::string_view s) {
    if (s.find('\\') == std::string_view::npos) return std::string(s);
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        char c = s[i];
        if (c == '\\') {
            ++i;
            if (i < s.size()) {
                char n = s[i++];
                if (n == 'n') out.push_back('\n');
                else if (n == 't') out.push_back('\t');
                else if (n == 'r') out.push_back('\r');
                else out.push_back(n);
            } else {
                out.push_back('\\');
            }
        } else {
            out.push_back(c);
            ++i;
        }
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// Scanner

namespace scan {

namespace {

std::optional<size_t> brace_group_end(std::string_view text, size_t open) {
    size_t n = text.size();
    size_t k = open + 1;
    size_t level = 1;
    while (k < n) {
        char c = text[k];
        if (c == '{') {
            ++level;
        } else if (c == '}') {
            --level;
            if (level == 0) return k + 1;
        }
        ++k;
    }
    return std::nullopt;
}

std::optional<size_t> text_body_end(std::string_view text, size_t open, std::string_view opener,
                                    uint32_t depth) {
    if (depth > MAX_DEPTH) return std::nullopt;
    size_t n = text.size();
    size_t k = open + 1;
    size_t level = 1;
    while (k < n) {
        char c = text[k];
        if (c == '{' && opener.empty()) {
            ++level;
            ++k;
        } else if (c == '}') {
            if (opener.empty()) {
                --level;
                if (level == 0) return k + 1;
                ++k;
            } else if (text.substr(k + 1).starts_with(opener)) {
                return k + 1 + opener.size();
            } else {
                ++k;
            }
        } else if (c == '@' && opener.empty()) {
            auto cc = command_at(text, k, depth + 1);
            if (cc) {
                k = cc->end;
            } else {
                ++k;
            }
        } else {
            ++k;
        }
    }
    return std::nullopt;
}

std::optional<size_t> racket_group_end(std::string_view text, size_t open, uint32_t depth) {
    if (depth > MAX_DEPTH) return std::nullopt;
    size_t n = text.size();
    if (open >= n) return std::nullopt;
    std::vector<uint8_t> stack;
    stack.push_back((uint8_t)text[open]);
    size_t k = open + 1;
    while (k < n) {
        if (stack.empty()) return k;
        uint8_t c = (uint8_t)text[k];
        if (c == '"') {
            size_t e = string_end(text, k);
            if (e >= n) return std::nullopt;
            k = e + 1;
        } else if (c == ';') {
            while (k < n && text[k] != '\n') ++k;
        } else if (c == '#') {
            if (k + 1 < n && text[k + 1] == '\\') {
                k += 2;
                if (k < n && ascii_alpha((uint8_t)text[k])) {
                    while (k < n && (ascii_alnum((uint8_t)text[k]) || text[k] == '-')) ++k;
                } else {
                    ++k;
                }
            } else if (k + 1 < n && text[k + 1] == '|') {
                k += 2;
                while (k + 1 < n && !(text[k] == '|' && text[k + 1] == '#')) ++k;
                k += 2;
            } else {
                ++k;
            }
        } else if (c == '@') {
            auto cc = command_at(text, k, depth + 1);
            if (cc) {
                k = cc->end;
            } else {
                ++k;
            }
        } else if (c == '(' || c == '[' || c == '{') {
            stack.push_back(c);
            ++k;
        } else if (c == ')' || c == ']' || c == '}') {
            if (!stack.empty()) stack.pop_back();
            ++k;
            if (stack.empty()) return k;
        } else {
            ++k;
        }
    }
    return std::nullopt;
}

std::optional<Value> parse_datum(const std::vector<Tok>& toks, size_t& i) {
    if (i >= toks.size()) return std::nullopt;
    const Tok& t = toks[i];
    if (t.kind == TokKind::Open) {
        ++i;
        Value v;
        v.kind = ValueKind::List;
        while (i < toks.size()) {
            if (toks[i].kind == TokKind::Close) {
                ++i;
                break;
            }
            auto item = parse_datum(toks, i);
            if (item) v.items.push_back(std::move(*item));
        }
        return v;
    }
    if (t.kind == TokKind::Close) {
        ++i;
        return std::nullopt;
    }
    if (t.kind == TokKind::Str) {
        Value v;
        v.kind = ValueKind::Str;
        v.text = t.text;
        ++i;
        return v;
    }
    if (t.kind == TokKind::Atom) {
        Value v;
        v.kind = ValueKind::Atom;
        v.text = t.text;
        ++i;
        return v;
    }
    Value v;
    v.kind = ValueKind::Cmd;
    v.cmd = t.cmd;
    ++i;
    return v;
}

bool is_list_atom(const Value& v) {
    return v.kind == ValueKind::Atom && (v.text == "list" || v.text == "'list");
}

std::optional<std::vector<std::vector<std::string>>> rows_from_list(const Value& v,
                                                                    std::string_view text) {
    if (v.kind != ValueKind::List) return std::nullopt;
    const auto& items = v.items;
    if (items.empty() || !is_list_atom(items[0])) return std::nullopt;
    if (items.size() <= 1) return std::nullopt;
    for (size_t i = 1; i < items.size(); ++i) {
        if (items[i].kind != ValueKind::List) return std::nullopt;
    }
    std::vector<std::vector<std::string>> rows;
    for (size_t i = 1; i < items.size(); ++i) {
        std::vector<std::string> cells;
        for (const auto& c : items[i].items) {
            if (!is_list_atom(c)) cells.push_back(c.cell_text(text));
        }
        rows.push_back(std::move(cells));
    }
    return rows;
}

std::optional<std::vector<std::vector<std::string>>> rows_from_find(const Value& v,
                                                                    std::string_view text) {
    if (auto r = rows_from_list(v, text)) return r;
    if (v.kind == ValueKind::List) {
        for (const auto& x : v.items) {
            if (auto r = rows_from_find(x, text)) return r;
        }
    }
    return std::nullopt;
}

}  // namespace

bool is_ident_byte(uint8_t c) {
    if (ascii_alnum(c)) return true;
    switch (c) {
        case '_': case '-': case '!': case '$': case '%': case '&': case '*': case '+':
        case '.': case '/': case ':': case '<': case '=': case '>': case '?': case '^': case '~':
            return true;
        default:
            break;
    }
    return c >= 0x80;
}

void Tracker::push_line(std::string_view line) {
    size_t n = line.size();
    size_t i = 0;
    if (in_string) {
        size_t e = string_end(line, 0);
        if (e >= n) return;
        in_string = false;
        i = e + 1;
    }
    while (i < n) {
        uint8_t c = (uint8_t)line[i];
        if (c == '@' && i + 1 < n) {
            uint8_t next = (uint8_t)line[i + 1];
            if (next == ';') {
                if (i + 2 < n && line[i + 2] == '{') {
                    stack.push_back('c');
                    i += 3;
                    continue;
                }
                return;
            }
            if (next == '(') {
                stack.push_back('(');
                i += 2;
                continue;
            }
            if (next == '[') {
                stack.push_back('[');
                i += 2;
                continue;
            }
            if (next == '{') {
                ++i;
                continue;
            }
            if (next < 0x80 && !is_ident_byte(next) && next != '|' && next != '"' && next != '\'') {
                // A literal @.
                ++i;
                continue;
            }
            // Skip the command name; its brackets are handled below.
            i += 2;
            while (i < n && is_ident_byte((uint8_t)line[i])) ++i;
            if (i < n && line[i] == '[') {
                stack.push_back('[');
                ++i;
            }
            continue;
        }
        uint8_t top = stack.empty() ? (uint8_t)'t' : stack.back();
        if (top == 'c') {
            if (c == '{') {
                stack.push_back('c');
            } else if (c == '}') {
                stack.pop_back();
            }
        } else if (top == 'h') {
            if (c == '|' && i + 1 < n && line[i + 1] == '#') {
                stack.pop_back();
                i += 2;
                continue;
            }
        } else if (top == '[' || top == '(') {
            if (c == '"') {
                size_t e = string_end(line, i);
                if (e >= n) {
                    in_string = true;
                    return;
                }
                i = e + 1;
                continue;
            }
            if (c == ';') return;
            if (c == '#') {
                if (i + 1 < n && line[i + 1] == '\\') {
                    // Character literal such as #\(.
                    i += 2;
                    if (i < n && ascii_alpha((uint8_t)line[i])) {
                        while (i < n && (ascii_alnum((uint8_t)line[i]) || line[i] == '-')) ++i;
                    } else {
                        ++i;
                    }
                } else if (i + 1 < n && line[i + 1] == '|') {
                    stack.push_back('h');
                    i += 2;
                } else {
                    ++i;
                }
                continue;
            }
            if (c == '(' || c == '[' || c == '{') {
                stack.push_back(c);
            } else if (c == ')' || c == ']' || c == '}') {
                uint8_t wants = c == ')' ? (uint8_t)'(' : (c == ']' ? (uint8_t)'[' : (uint8_t)'{');
                if (!stack.empty() && stack.back() == wants) stack.pop_back();
            }
        } else {
            // Text mode: braces nest, everything else is plain text.
            if (c == '{') {
                stack.push_back('{');
            } else if (c == '}') {
                if (!stack.empty() && stack.back() == '{') stack.pop_back();
            }
        }
        ++i;
    }
}

std::string_view Cmd::name(std::string_view text) const {
    size_t a = start + 1;
    if (a > text.size()) return {};
    size_t b = name_end < a ? a : (name_end > text.size() ? text.size() : name_end);
    return text.substr(a, b - a);
}

std::string_view Cmd::opts_text(std::string_view text) const {
    if (!opts) return {};
    return sub(text, opts->start, opts->end);
}

std::string_view Cmd::body_text(std::string_view text) const {
    if (!body) return {};
    return sub(text, body->start, body->end);
}

size_t Cmd::opener_len() const { return body ? body->start - start : end - start; }

Range Cmd::visible(std::string_view text) const {
    if (body) return *body;
    if (opts) {
        std::vector<Tok> toks = racket_tokens(text, *opts);
        if (!toks.empty() && toks[0].kind == TokKind::Str) return toks[0].range;
    }
    return Range{end, end};
}

bool Cmd::is_multiline(std::string_view text) const {
    return sub(text, start, end).find('\n') != std::string_view::npos;
}

bool Cmd::at_line_start(std::string_view text) const {
    size_t s = start <= text.size() ? start : text.size();
    std::string_view pre = text.substr(0, s);
    size_t p = pre.rfind('\n');
    std::string_view tail = p == std::string_view::npos ? pre : pre.substr(p + 1);
    return str_trim(tail).empty();
}

std::optional<Cmd> command_at(std::string_view text, size_t i, uint32_t depth) {
    size_t n = text.size();
    if (depth > MAX_DEPTH || i >= n || text[i] != '@') return std::nullopt;
    size_t j = i + 1;
    if (j >= n) return std::nullopt;
    uint8_t c = (uint8_t)text[j];
    if (c == ';') {
        if (j + 1 < n && text[j + 1] == '{') {
            auto end = brace_group_end(text, j + 1);
            if (!end) return std::nullopt;
            Cmd cmd;
            cmd.kind = CmdKind::BlockComment;
            cmd.start = i;
            cmd.name_end = j + 2;
            cmd.body = Range{j + 2, *end - 1};
            cmd.end = *end;
            cmd.closer = 1;
            return cmd;
        }
        size_t end = n;
        size_t p = text.find('\n', j);
        if (p != std::string_view::npos) end = p;
        Cmd cmd;
        cmd.kind = CmdKind::LineComment;
        cmd.start = i;
        cmd.name_end = j + 1;
        cmd.body = Range{j + 1, end};
        cmd.end = end;
        cmd.closer = 0;
        return cmd;
    }
    if (c == '(') {
        auto end = racket_group_end(text, j, depth);
        if (!end) return std::nullopt;
        Cmd cmd;
        cmd.kind = CmdKind::Racket;
        cmd.start = i;
        cmd.name_end = j;
        cmd.opts = Range{j + 1, *end - 1};
        cmd.end = *end;
        cmd.closer = 1;
        return cmd;
    }

    size_t name_end;
    if (is_ident_byte(c)) {
        size_t k = j;
        while (k < n && is_ident_byte((uint8_t)text[k])) ++k;
        name_end = k;
    } else {
        name_end = j;
    }
    size_t k = name_end;
    std::optional<Range> opts;
    if (k < n && text[k] == '[') {
        auto close = racket_group_end(text, k, depth);
        if (!close) return std::nullopt;
        opts = Range{k + 1, *close - 1};
        k = *close;
    }

    std::optional<Range> body;
    size_t end = k;
    size_t closer = 0;
    bool prefab = false;
    if (k < n && text[k] == '{') {
        auto close = text_body_end(text, k, std::string_view(), depth);
        if (!close) return std::nullopt;
        body = Range{k + 1, *close - 1};
        end = *close;
        closer = 1;
    } else if (k < n) {
        uint8_t next = (uint8_t)text[k];
        if (ascii_ws(next) || next == ')' || next == ']' || next == '}' || next == '(' || next == '[') {
            // No body.
        } else {
            // Prefab delimiters: everything up to { on this line.
            size_t m = k;
            while (m < n && !ascii_ws((uint8_t)text[m]) && text[m] != '{') ++m;
            if (m < n && text[m] == '{') {
                std::string_view opener = text.substr(k, m - k);
                auto close = text_body_end(text, m, opener, depth);
                if (!close) return std::nullopt;
                body = Range{m + 1, *close - opener.size() - 1};
                end = *close;
                closer = opener.size() + 1;
                prefab = true;
            }
        }
    }
    if (!body.has_value() && !opts.has_value() && name_end == j) return std::nullopt;
    Cmd cmd;
    cmd.kind = CmdKind::Command;
    cmd.start = i;
    cmd.name_end = name_end;
    cmd.opts = opts;
    cmd.body = body;
    cmd.end = end;
    cmd.closer = closer;
    cmd.prefab = prefab;
    return cmd;
}

std::optional<size_t> racket_form_end(std::string_view text, size_t open) {
    return racket_group_end(text, open, 0);
}

std::vector<Tok> racket_tokens(std::string_view text, Range range) {
    size_t n = range.end < text.size() ? range.end : text.size();
    std::vector<Tok> toks;
    size_t i = range.start < n ? range.start : n;
    std::optional<size_t> atom_start;
    auto flush = [&](size_t end) {
        if (atom_start) {
            Tok t;
            t.kind = TokKind::Atom;
            t.range = Range{*atom_start, end};
            t.text = std::string(sub(text, *atom_start, end));
            toks.push_back(std::move(t));
            atom_start.reset();
        }
    };
    while (i < n) {
        uint8_t c = (uint8_t)text[i];
        if (c == '"') {
            flush(i);
            size_t e = string_end(text, i);
            if (e > n) e = n;
            Tok t;
            t.kind = TokKind::Str;
            t.range = Range{i + 1, e};
            t.text = unescape_string(sub(text, i + 1, e));
            toks.push_back(std::move(t));
            i = e + 1;
        } else if (c == ';') {
            flush(i);
            while (i < n && text[i] != '\n') ++i;
        } else if (c == '(' || c == '[' || c == '{') {
            flush(i);
            Tok t;
            t.kind = TokKind::Open;
            t.ch = c;
            toks.push_back(std::move(t));
            ++i;
        } else if (c == ')' || c == ']' || c == '}') {
            flush(i);
            Tok t;
            t.kind = TokKind::Close;
            t.ch = c;
            toks.push_back(std::move(t));
            ++i;
        } else if (c == '@') {
            flush(i);
            auto cmd = command_at(text, i, 0);
            if (cmd && cmd->end <= n) {
                i = cmd->end;
                Tok t;
                t.kind = TokKind::Cmd;
                t.cmd = std::move(*cmd);
                toks.push_back(std::move(t));
            } else {
                atom_start = i;
                ++i;
            }
        } else if (c == '#' && i + 1 < n && text[i + 1] == '|') {
            flush(i);
            i += 2;
            while (i + 1 < n && !(text[i] == '|' && text[i + 1] == '#')) ++i;
            i += 2;
        } else if (ascii_ws(c)) {
            flush(i);
            ++i;
        } else {
            if (!atom_start) atom_start = i;
            ++i;
        }
    }
    if (atom_start) {
        Tok t;
        t.kind = TokKind::Atom;
        t.range = Range{*atom_start, n};
        t.text = std::string(sub(text, *atom_start, n));
        toks.push_back(std::move(t));
    }
    return toks;
}

std::optional<std::string_view> Tok::as_str() const {
    if (kind != TokKind::Str) return std::nullopt;
    return std::string_view(text);
}

std::optional<std::string_view> Tok::source(std::string_view src) const {
    switch (kind) {
        case TokKind::Str: {
            size_t a = range.start > 0 ? range.start - 1 : 0;
            size_t b = range.end + 1;
            return sub(src, a, b);
        }
        case TokKind::Atom:
            return sub(src, range.start, range.end);
        case TokKind::Open:
        case TokKind::Close:
            return std::string_view();
        case TokKind::Cmd:
            return sub(src, cmd.start, cmd.end);
    }
    return std::nullopt;
}

bool Tok::is_atom(std::string_view name) const {
    return kind == TokKind::Atom && text == name;
}

std::vector<std::string_view> strings(const std::vector<Tok>& toks) {
    std::vector<std::string_view> out;
    for (const auto& t : toks) {
        if (t.kind == TokKind::Str) out.push_back(std::string_view(t.text));
    }
    return out;
}

std::optional<std::string> keyword_arg(const std::vector<Tok>& toks, std::string_view text,
                                       std::string_view name) {
    size_t idx = toks.size();
    for (size_t i = 0; i < toks.size(); ++i) {
        if (toks[i].is_atom(name)) {
            idx = i;
            break;
        }
    }
    if (idx == toks.size() || idx + 1 >= toks.size()) return std::nullopt;
    const Tok& t = toks[idx + 1];
    if (t.kind == TokKind::Str) return std::string(t.text);
    auto src = t.source(text);
    if (!src) return std::nullopt;
    return std::string(*src);
}

std::vector<const Cmd*> commands(const std::vector<Tok>& toks) {
    std::vector<const Cmd*> out;
    for (const auto& t : toks) {
        if (t.kind == TokKind::Cmd) out.push_back(&t.cmd);
    }
    return out;
}

std::string Value::cell_text(std::string_view src) const {
    switch (kind) {
        case ValueKind::Str:
            return text;
        case ValueKind::Atom: {
            std::string_view a = text;
            while (!a.empty() && a.front() == '\'') a.remove_prefix(1);
            if (a == "cont") return "";
            return std::string(a);
        }
        case ValueKind::Cmd:
            return std::string(sub(src, cmd.start, cmd.end));
        case ValueKind::List: {
            std::string out;
            for (size_t i = 0; i < items.size(); ++i) {
                if (i > 0) out.push_back(' ');
                out += items[i].cell_text(src);
            }
            return out;
        }
    }
    return {};
}

std::vector<Value> parse_datums(const std::vector<Tok>& toks) {
    std::vector<Value> out;
    size_t i = 0;
    while (i < toks.size()) {
        auto v = parse_datum(toks, i);
        if (v) out.push_back(std::move(*v));
    }
    return out;
}

std::optional<std::vector<std::vector<std::string>>> rows_from(const std::vector<Value>& values,
                                                               std::string_view text) {
    for (const auto& v : values) {
        if (auto r = rows_from_find(v, text)) return r;
    }
    return std::nullopt;
}

std::vector<std::pair<std::string, std::string>> option_pairs(const std::vector<Tok>& toks,
                                                              std::string_view text) {
    std::vector<std::pair<std::string, std::string>> out;
    size_t i = 0;
    while (i < toks.size()) {
        if (toks[i].kind == TokKind::Atom && toks[i].text.size() >= 2 && toks[i].text[0] == '#' &&
            toks[i].text[1] == ':') {
            std::string value;
            if (i + 1 < toks.size()) {
                auto s = toks[i + 1].source(text);
                if (s) value = std::string(*s);
            }
            out.emplace_back(toks[i].text, value);
            i += 2;
            continue;
        }
        ++i;
    }
    return out;
}

}  // namespace scan

// ---------------------------------------------------------------------------
// Reading a block

constexpr uint32_t MAX_BLOCK_LINES = 4000;

struct Block {
    std::string text;
    std::vector<uint32_t> line_starts;
    uint32_t end = 0;
};

Block read_block(const Lines& lines, uint32_t start) {
    uint32_t n = lines.count();
    Block block;
    scan::Tracker tracker;
    uint32_t i = start;
    while (i < n) {
        std::string_view l = lines.get(i);
        if (i > start && is_blank(l) &&
            (tracker.depth() == 0 || i - start >= MAX_BLOCK_LINES)) {
            break;
        }
        block.line_starts.push_back((uint32_t)block.text.size());
        block.text.append(l);
        block.text.push_back('\n');
        tracker.push_line(l);
        ++i;
    }
    block.end = i;
    return block;
}

// ---------------------------------------------------------------------------
// Flow parser

enum class Style { Normal, Centered, Item };

TextKind style_text_kind(Style s) {
    switch (s) {
        case Style::Centered:
            return TextKind::centered();
        case Style::Item:
            return TextKind::list_item();
        case Style::Normal:
        default:
            return TextKind::paragraph();
    }
}

struct BlockKind {
    enum class Tag {
        Title, Heading, Author, Abstract, Para, Centered, Nested, Container, ItemList, Item,
        Table, Figure, Images, Math, Code, Meta
    };
    Tag tag = Tag::Meta;
    uint8_t level = 0;
    std::string lang;
};

struct Class {
    enum class Kind { Inline, Comment, Block } kind = Kind::Inline;
    BlockKind block;
};

Class make_inline() {
    Class c;
    c.kind = Class::Kind::Inline;
    return c;
}

Class make_comment() {
    Class c;
    c.kind = Class::Kind::Comment;
    return c;
}

Class make_block(BlockKind bk) {
    Class c;
    c.kind = Class::Kind::Block;
    c.block = std::move(bk);
    return c;
}

const std::vector<std::pair<std::string_view, std::string_view>>& code_commands() {
    static const std::vector<std::pair<std::string_view, std::string_view>> cmds = {
        {"verbatim", ""},
        {"codeblock", "racket"},
        {"codeblock0", "racket"},
        {"racketblock", "racket"},
        {"racketblock0", "racket"},
        {"racketmod", "racket"},
        {"racketmod0", "racket"},
        {"schemeblock", "racket"},
        {"schemeblock0", "racket"},
        {"interaction", "racket"},
        {"interaction0", "racket"},
    };
    return cmds;
}

bool is_racket_form(std::string_view text, size_t i) {
    static constexpr std::string_view HEADS[] = {"define", "define-", "require", "provide",
                                                  "module", "begin",   "struct",  "library",
                                                  "include", "import", "export"};
    std::string word;
    size_t k = i + 1;
    while (k < text.size()) {
        unsigned char c = (unsigned char)text[k];
        if (c >= 0x80 || !scan::is_ident_byte(c)) break;
        if (word.size() >= 24) break;
        word.push_back((char)c);
        ++k;
    }
    for (std::string_view h : HEADS) {
        if (word == h) return true;
        if (!h.empty() && h.back() == '-' && word.size() >= h.size() &&
            std::string_view(word).substr(0, h.size()) == h) {
            return true;
        }
    }
    return false;
}

ImageItem image_item(const scan::Cmd& cmd, std::string_view text);

struct Flow {
    std::string_view text;
    const std::vector<uint32_t>& line_starts;
    uint32_t base_line;
    std::vector<Element> els;
    BlockDefs defs;
    float indent = 0.0f;
    std::optional<Marker> pending_marker;
    uint8_t pending_gap = 0;

    Flow(std::string_view t, const std::vector<uint32_t>& starts, uint32_t base)
        : text(t), line_starts(starts), base_line(base) {}

    // -- offsets <-> lines ---------------------------------------------------

    size_t line_of(size_t off) const {
        uint32_t x = (uint32_t)off;
        auto it = std::upper_bound(line_starts.begin(), line_starts.end(), x);
        size_t idx = (size_t)(it - line_starts.begin());
        return idx == 0 ? 0 : idx - 1;
    }

    // Exclusive end of the visible content of line k (the byte before its \n).
    size_t line_visible_end(size_t k) const {
        if (k + 1 < line_starts.size()) return (size_t)line_starts[k + 1] - 1;
        return text.empty() ? 0 : text.size() - 1;
    }

    uint32_t line_len(size_t k) const {
        size_t ls = (size_t)line_starts[k];
        size_t le = line_visible_end(k);
        return (uint32_t)(le >= ls ? le - ls : 0);
    }

    LineRange body_lines(size_t s, size_t e) const {
        size_t len = text.size();
        if (s > len) s = len;
        if (e > len) e = len;
        if (s < len && text[s] == '\n') ++s;
        if (e > s && text[e - 1] == '\n') --e;
        if (e <= s) {
            size_t m = s < len ? s : (len > 0 ? len - 1 : 0);
            uint32_t l = base_line + (uint32_t)line_of(m);
            return LineRange{l, l};
        }
        return LineRange{base_line + (uint32_t)line_of(s),
                         base_line + (uint32_t)line_of(e - 1) + 1};
    }

    // A text element whose visible text is text[range]. Whitespace-only lines
    // at both ends of the range are left out.
    Element text_element(scan::Range range, TextKind kind) const {
        size_t s = range.start;
        size_t e = range.end > s ? range.end : s;
        while (e > s) {
            size_t last = line_of(e - 1);
            if (last == line_of(s) || !str_trim(sub(text, line_starts[last], e)).empty()) break;
            e = line_starts[last];
        }
        while (e > s) {
            size_t first = line_of(s);
            size_t le = line_visible_end(first);
            size_t end = le < e ? le : e;
            if (!str_trim(sub(text, s, end)).empty()) break;
            s = end;
            if (s < text.size() && text[s] == '\n') ++s;
        }
        size_t first = line_of(s);
        size_t last = e > s ? line_of(e - 1) : first;
        Element el = Element::text(
            LineRange{base_line + (uint32_t)first, base_line + (uint32_t)last + 1},
            std::move(kind));
        el.hidden_start[0] = (uint32_t)(s - (size_t)line_starts[first]);
        size_t line_end = line_visible_end(last);
        size_t e_min = e < line_end ? e : line_end;
        el.hidden_end[last - first] = (uint32_t)(line_end - e_min);
        // Indentation and trailing blanks of every line are not text.
        for (size_t k = first; k <= last; ++k) {
            size_t ls = (size_t)line_starts[k];
            size_t le = line_visible_end(k);
            std::string_view line = sub(text, ls, le);
            size_t idx = k - first;
            if (idx > 0) {
                el.hidden_start[idx] = trim(line).empty()
                                           ? (uint32_t)line.size()
                                           : (uint32_t)leading_whitespace(line);
            } else {
                uint32_t lw = (uint32_t)leading_whitespace(line);
                if (lw > el.hidden_start[idx]) el.hidden_start[idx] = lw;
            }
            size_t visible_end = le - (size_t)el.hidden_end[idx];
            std::string_view tail = sub(text, ls, visible_end > ls ? visible_end : ls);
            size_t t = tail.size();
            while (t > 0 && (tail[t - 1] == ' ' || tail[t - 1] == '\t')) --t;
            el.hidden_end[idx] += (uint32_t)(tail.size() - t);
        }
        return el;
    }

    // An element covering a whole @ form (all its lines).
    Element frame_element(const scan::Cmd& cmd, ElData data) const {
        size_t l0 = line_of(cmd.start);
        size_t a = cmd.end > 0 ? cmd.end - 1 : 0;
        size_t ln = line_of(a > cmd.start ? a : cmd.start);
        scan::Range vr = cmd.visible(text);
        size_t bs = vr.start;
        size_t be = vr.end;
        size_t size_m1 = text.empty() ? 0 : text.size() - 1;
        size_t lb = line_of(bs < size_m1 ? bs : size_m1);
        size_t b = be > 0 ? be - 1 : 0;
        size_t le = line_of(b > bs ? b : bs);
        Element el = Element::with_data(
            LineRange{base_line + (uint32_t)l0, base_line + (uint32_t)ln + 1}, std::move(data));
        for (size_t k = l0; k < lb; ++k) el.hidden_start[k - l0] = line_len(k);
        el.hidden_start[lb - l0] = (uint32_t)(bs - (size_t)line_starts[lb]);
        for (size_t k = le + 1; k <= ln; ++k) el.hidden_end[k - l0] = line_len(k);
        size_t line_end = line_visible_end(le);
        size_t be_min = be < line_end ? be : line_end;
        el.hidden_end[le - l0] = (uint32_t)(line_end - be_min);
        return el;
    }

    // Apply the pending marker / gap and the container indentation.
    void emit(Element el) {
        el.indent_em += indent;
        if (pending_marker) {
            el.marker = pending_marker;
            pending_marker.reset();
        }
        if (pending_gap > 0) {
            el.gap_before = pending_gap;
            pending_gap = 0;
        }
        els.push_back(std::move(el));
    }

    // Make the elements parsed from the inner range cover the outer range.
    void fold(std::vector<Element>& inner, scan::Range outer, size_t bs, size_t be,
              TextKind empty_kind) const {
        size_t l0 = line_of(outer.start);
        size_t a = outer.end > 0 ? outer.end - 1 : 0;
        size_t ln = line_of(a > outer.start ? a : outer.start);
        if (inner.empty()) {
            Element el = Element::text(
                LineRange{base_line + (uint32_t)l0, base_line + (uint32_t)ln + 1},
                std::move(empty_kind));
            for (size_t k = l0; k <= ln; ++k) {
                el.hide_line((uint32_t)(k - l0), line_len(k));
            }
            inner.push_back(std::move(el));
            return;
        }
        size_t size_m1 = text.empty() ? 0 : text.size() - 1;
        (void)line_of(bs < size_m1 ? bs : size_m1);
        size_t b = be > 0 ? be - 1 : 0;
        size_t le = line_of(b > bs ? b : bs);
        Element& first = inner.front();
        size_t l1 = (size_t)(first.lines.start - base_line);
        for (size_t k = l0; k < l1; ++k) {
            first.hidden_start.insert(first.hidden_start.begin(), 0);
            first.hidden_end.insert(first.hidden_end.begin(), 0);
        }
        size_t take = l1 > l0 ? l1 - l0 : 0;
        for (size_t k = 0; k < take; ++k) first.hidden_start[k] = line_len(l0 + k);
        first.lines.start = base_line + (uint32_t)l0;
        Element& last = inner.back();
        size_t l2 = (size_t)(last.lines.end - 1 - base_line);
        for (size_t k = l2 + 1; k <= ln; ++k) {
            last.hidden_start.push_back(line_len(k));
            last.hidden_end.push_back(0);
        }
        if (l2 == le) {
            size_t n = last.hidden_end.size() - 1;
            size_t line_end = line_visible_end(le);
            size_t be_min = be < line_end ? be : line_end;
            last.hidden_end[n] = (uint32_t)(line_end - be_min);
        }
        last.lines.end = base_line + (uint32_t)ln + 1;
    }

    // -- paragraphs ----------------------------------------------------------

    void range(scan::Range r, Style style, uint32_t depth) {
        size_t end = r.end < text.size() ? r.end : text.size();
        size_t start = r.start < end ? r.start : end;
        if (end <= start) return;
        size_t first_line = line_of(start);
        size_t last_line = line_of(end - 1);
        scan::Tracker tracker;
        size_t para_start = start;
        uint8_t blanks = 0;
        for (size_t k = first_line; k <= last_line; ++k) {
            size_t ls = std::max<size_t>((size_t)line_starts[k], start);
            size_t le = std::min(line_visible_end(k), end);
            std::string_view line = sub(text, ls, le);
            if (k > first_line && trim(line).empty() && tracker.depth() == 0) {
                if (ls > para_start) {
                    pending_gap = blanks;
                    paragraph(scan::Range{para_start, ls}, style, depth);
                }
                if (blanks < 255) ++blanks;
                para_start = le;
            } else {
                tracker.push_line(line);
            }
        }
        if (end > para_start) {
            pending_gap = blanks;
            paragraph(scan::Range{para_start, end}, style, depth);
        }
        pending_gap = 0;
    }

    void paragraph(scan::Range r, Style style, uint32_t depth) {
        size_t to = r.end;
        std::optional<std::string> solo_name = solo(r, depth);
        size_t i = r.start;
        size_t run_start = i;
        while (i < to && i < text.size()) {
            uint8_t c = (uint8_t)text[i];
            if (c == '@') {
                auto cmd = scan::command_at(text, i, depth);
                if (cmd) {
                    Class cls = classify(*cmd, solo_name, run_start);
                    if (cls.kind == Class::Kind::Inline) {
                        i = cmd->end;
                        continue;
                    }
                    if (cls.kind == Class::Kind::Comment) {
                        push_run(scan::Range{run_start, i}, style);
                        Element el =
                            text_element(scan::Range{cmd->start, cmd->end}, TextKind::comment());
                        emit(std::move(el));
                        i = cmd->end;
                        run_start = i;
                        continue;
                    }
                    push_run(scan::Range{run_start, i}, style);
                    block_command(*cmd, cls.block, style, depth);
                    i = cmd->end;
                    run_start = i;
                    continue;
                }
                ++i;
                continue;
            }
            // A Racket form that starts a line and has no text before it in the
            // paragraph is lifted out of the document flow.
            if (c == '(' && str_trim(sub(text, run_start, i)).empty() && at_line_start(i) &&
                is_racket_form(text, i)) {
                auto end = scan::racket_form_end(text, i);
                if (end) {
                    Element el = text_element(scan::Range{i, *end}, TextKind::meta());
                    emit(std::move(el));
                    i = *end;
                    run_start = i;
                    continue;
                }
            }
            ++i;
        }
        push_run(scan::Range{run_start, to}, style);
    }

    void push_run(scan::Range run, Style style) {
        if (run.end <= run.start || str_trim(sub(text, run.start, run.end)).empty()) return;
        Element el = text_element(run, style_text_kind(style));
        emit(std::move(el));
    }

    // Whether nothing but whitespace precedes off on its line.
    bool at_line_start(size_t off) const {
        size_t ls = (size_t)line_starts[line_of(off)];
        return str_trim(sub(text, ls, off)).empty();
    }

    // The name shared by every @ form of the paragraph when nothing else is in
    // it.
    std::optional<std::string> solo(scan::Range r, uint32_t depth) const {
        std::optional<std::string> name;
        size_t i = r.start;
        while (i < r.end && i < text.size()) {
            uint8_t c = (uint8_t)text[i];
            if (c == '@') {
                auto cmd = scan::command_at(text, i, depth);
                if (!cmd) return std::nullopt;
                if (cmd->end > r.end) return std::nullopt;
                std::string n(cmd->name(text));
                if (name && *name != n) return std::nullopt;
                name = std::move(n);
                i = cmd->end;
            } else if (ascii_ws(c)) {
                ++i;
            } else {
                return std::nullopt;
            }
        }
        return name;
    }

    // The @ forms directly inside text-mode range (not descending into their
    // bodies).
    std::vector<scan::Cmd> top_commands(scan::Range r, uint32_t depth) const {
        std::vector<scan::Cmd> out;
        size_t i = r.start;
        while (i < r.end && i < text.size()) {
            if (text[i] == '@') {
                auto c = scan::command_at(text, i, depth);
                if (c) {
                    if (c->end > r.end) break;
                    out.push_back(*c);
                    i = c->end;
                    continue;
                }
            }
            ++i;
        }
        return out;
    }

    Class classify(const scan::Cmd& cmd, const std::optional<std::string>& solo_name,
                   size_t run_start) const {
        using scan::CmdKind;
        using Tag = BlockKind::Tag;
        if (cmd.kind == CmdKind::LineComment) {
            return cmd.at_line_start(text) ? make_comment() : make_inline();
        }
        if (cmd.kind == CmdKind::BlockComment) {
            return (cmd.is_multiline(text) || cmd.at_line_start(text)) ? make_comment()
                                                                        : make_inline();
        }
        if (cmd.kind == CmdKind::Racket) {
            bool alone = str_trim(sub(text, run_start, cmd.start)).empty() &&
                         cmd.at_line_start(text);
            if (alone) {
                BlockKind bk;
                bk.tag = Tag::Meta;
                return make_block(std::move(bk));
            }
            return make_inline();
        }
        std::string_view name = cmd.name(text);
        bool solo_named = solo_name.has_value() && *solo_name == name;
        BlockKind bk;
        if (name == "title") {
            bk.tag = Tag::Title;
        } else if (name == "section" || name == "section*") {
            bk.tag = Tag::Heading;
            bk.level = 1;
        } else if (name == "subsection" || name == "subsection*") {
            bk.tag = Tag::Heading;
            bk.level = 2;
        } else if (name == "subsubsection" || name == "subsubsection*") {
            bk.tag = Tag::Heading;
            bk.level = 3;
        } else if (name == "subsubsub*section") {
            bk.tag = Tag::Heading;
            bk.level = 4;
        } else if (name == "author") {
            bk.tag = Tag::Author;
        } else if (name == "abstract") {
            bk.tag = Tag::Abstract;
        } else if (name == "para") {
            bk.tag = Tag::Para;
        } else if (name == "centered") {
            bk.tag = Tag::Centered;
        } else if (name == "nested") {
            bk.tag = Tag::Nested;
        } else if (name == "itemlist") {
            bk.tag = Tag::ItemList;
        } else if (name == "item") {
            bk.tag = Tag::Item;
        } else if (name == "tabular" || name == "table") {
            bk.tag = Tag::Table;
        } else if (name == "table-of-contents" || name == "local-table-of-contents" ||
                   name == "include-section" || name == "index-section") {
            bk.tag = Tag::Meta;
        } else if (name == "figure" && solo_named) {
            bk.tag = Tag::Figure;
        } else if (name == "image" && solo_named) {
            bk.tag = Tag::Images;
        } else if (name == "math" && solo_named) {
            bk.tag = Tag::Math;
        } else if (name == "code" && solo_named) {
            bk.tag = Tag::Code;
            bk.lang = "";
        } else {
            bool found = false;
            for (const auto& entry : code_commands()) {
                if (name == entry.first) {
                    bk.tag = Tag::Code;
                    bk.lang = std::string(entry.second);
                    found = true;
                    break;
                }
            }
            if (!found) {
                if (solo_named && cmd.body.has_value() && cmd.is_multiline(text)) {
                    bk.tag = Tag::Container;
                } else {
                    return make_inline();
                }
            }
        }
        return make_block(std::move(bk));
    }

    // -- block commands ------------------------------------------------------

    void block_command(const scan::Cmd& cmd, const BlockKind& kind, Style style, uint32_t depth) {
        std::string name(cmd.name(text));
        using Tag = BlockKind::Tag;
        switch (kind.tag) {
            case Tag::Title:
                heading(cmd, TextKind::title_k(), 0);
                break;
            case Tag::Heading:
                heading(cmd, TextKind::heading(kind.level), kind.level);
                break;
            case Tag::Author: {
                Element el = frame_element(cmd, ElData(TextEl{TextKind::author(), nullptr}));
                emit(std::move(el));
                break;
            }
            case Tag::Abstract: {
                Element el = frame_element(cmd, ElData(TextEl{TextKind::abstract_k(), nullptr}));
                emit(std::move(el));
                break;
            }
            case Tag::Para: {
                Element el = frame_element(cmd, ElData(TextEl{TextKind::paragraph(), nullptr}));
                emit(std::move(el));
                break;
            }
            case Tag::Centered:
                container(cmd, Style::Centered, 0.0f, depth);
                break;
            case Tag::Nested:
                container(cmd, style, 1.0f, depth);
                break;
            case Tag::Container:
                container(cmd, style, 0.0f, depth);
                break;
            case Tag::Item:
                item(cmd, depth, std::nullopt);
                break;
            case Tag::ItemList:
                item_list(cmd, depth);
                break;
            case Tag::Table:
                table(cmd);
                break;
            case Tag::Figure:
                figure(cmd);
                break;
            case Tag::Images: {
                Element el = frame_element(cmd, ElData(TextEl{TextKind::paragraph(), nullptr}));
                ImagesEl im;
                im.items.push_back(image_item(cmd, text));
                el.data = ElData(std::move(im));
                emit(std::move(el));
                break;
            }
            case Tag::Math: {
                Element el = frame_element(cmd, ElData(TextEl{TextKind::paragraph(), nullptr}));
                el.data = ElData(MathEl{MathDelim::Scribble});
                emit(std::move(el));
                break;
            }
            case Tag::Code:
                code(cmd, name, kind.lang);
                break;
            case Tag::Meta: {
                Element el = text_element(scan::Range{cmd.start, cmd.end}, TextKind::meta());
                emit(std::move(el));
                break;
            }
        }
    }

    void heading(const scan::Cmd& cmd, TextKind kind, uint8_t level) {
        uint32_t line = base_line + (uint32_t)line_of(cmd.start);
        scan::Range visible = cmd.visible(text);
        HeadingDef h;
        h.line = line;
        h.level = level;
        h.text = plain_text(sub(text, visible.start, visible.end));
        h.style = 0;
        defs.headings.push_back(std::move(h));
        Element el = frame_element(cmd, ElData(TextEl{std::move(kind), nullptr}));
        emit(std::move(el));
    }

    // A command whose body is a flow of its own: parse the body and fold the
    // command syntax into the hidden ranges of the first/last element.
    void container(const scan::Cmd& cmd, Style style, float indent_add, uint32_t depth) {
        if (!cmd.body) {
            Element el = frame_element(cmd, ElData(TextEl{style_text_kind(style), nullptr}));
            emit(std::move(el));
            return;
        }
        scan::Range body = *cmd.body;
        size_t saved = els.size();
        float saved_indent = indent;
        indent += indent_add;
        range(body, style, depth + 1);
        indent = saved_indent;
        std::vector<Element> inner(std::make_move_iterator(els.begin() + (ptrdiff_t)saved),
                                   std::make_move_iterator(els.end()));
        els.resize(saved);
        fold(inner, scan::Range{cmd.start, cmd.end}, body.start, body.end, style_text_kind(style));
        els.insert(els.end(), std::make_move_iterator(inner.begin()),
                   std::make_move_iterator(inner.end()));
    }

    void item(const scan::Cmd& cmd, uint32_t depth, std::optional<Marker> marker) {
        if (!cmd.body) {
            Element el = frame_element(cmd, ElData(TextEl{TextKind::list_item(), nullptr}));
            el.marker = marker ? *marker : Marker::bullet();
            emit(std::move(el));
            return;
        }
        scan::Range body = *cmd.body;
        size_t saved = els.size();
        float saved_indent = indent;
        indent += 1.75f;
        Marker mk = marker ? *marker : Marker::bullet();
        pending_marker = mk;
        range(body, Style::Item, depth + 1);
        pending_marker.reset();
        indent = saved_indent;
        std::vector<Element> inner(std::make_move_iterator(els.begin() + (ptrdiff_t)saved),
                                   std::make_move_iterator(els.end()));
        els.resize(saved);
        // An item without text is an element of its own, the way an empty
        // paragraph is.
        if (inner.empty()) {
            Element el = text_element(body, TextKind::list_item());
            emit(std::move(el));
            indent = saved_indent;
            inner.assign(std::make_move_iterator(els.begin() + (ptrdiff_t)saved),
                         std::make_move_iterator(els.end()));
            els.resize(saved);
        }
        fold(inner, scan::Range{cmd.start, cmd.end}, body.start, body.end, TextKind::list_item());
        if (!inner.empty() && !inner.front().marker.has_value()) inner.front().marker = mk;
        // Shown as markup while the item is active (items may share a line).
        size_t base = (size_t)line_starts[line_of(cmd.start)];
        inner.front().own = LineRange{(uint32_t)(cmd.start - base), (uint32_t)(cmd.end - base)};
        els.insert(els.end(), std::make_move_iterator(inner.begin()),
                   std::make_move_iterator(inner.end()));
    }

    void item_list(const scan::Cmd& cmd, uint32_t depth) {
        if (!cmd.opts) {
            Element el = text_element(scan::Range{cmd.start, cmd.end}, TextKind::meta());
            emit(std::move(el));
            return;
        }
        std::vector<scan::Tok> toks = scan::racket_tokens(text, *cmd.opts);
        auto style_arg = scan::keyword_arg(toks, text, "#:style");
        bool ordered = style_arg.has_value() && style_arg->find("ordered") != std::string::npos;
        std::vector<scan::Cmd> items;
        for (const scan::Cmd* c : scan::commands(toks)) {
            if (c->name(text) == "item") items.push_back(*c);
        }
        if (items.empty()) {
            Element el = text_element(scan::Range{cmd.start, cmd.end}, TextKind::meta());
            emit(std::move(el));
            return;
        }
        size_t saved = els.size();
        for (size_t k = 0; k < items.size(); ++k) {
            std::optional<Marker> marker =
                ordered ? std::optional<Marker>(Marker::number_m((uint32_t)k + 1))
                        : std::optional<Marker>(Marker::bullet());
            item(items[k], depth, marker);
        }
        std::vector<Element> all(std::make_move_iterator(els.begin() + (ptrdiff_t)saved),
                                 std::make_move_iterator(els.end()));
        els.resize(saved);
        size_t first_body = items.front().body ? items.front().body->start : items.front().start;
        size_t last_body = items.back().body ? items.back().body->end : items.back().end;
        fold(all, scan::Range{cmd.start, cmd.end}, first_body, last_body, TextKind::list_item());
        // The first item shows the list's [ with it, the last its ].
        size_t base = (size_t)line_starts[line_of(cmd.start)];
        if (all[0].own) {
            all[0].own = LineRange{(uint32_t)(cmd.start - base), (uint32_t)(items[0].end - base)};
        }
        if (!all.empty() && all.back().own) {
            size_t base2 = (size_t)line_starts[(size_t)(all.back().lines.start - base_line)];
            all.back().own->end = (uint32_t)(cmd.end - base2);
        }
        els.insert(els.end(), std::make_move_iterator(all.begin()),
                   std::make_move_iterator(all.end()));
    }

    void table(const scan::Cmd& cmd) {
        std::string name(cmd.name(text));
        scan::Range opts = cmd.opts ? *cmd.opts : scan::Range{0, 0};
        std::vector<scan::Tok> toks = scan::racket_tokens(text, opts);
        TableSyntax syntax = TableSyntax::ScribbleList;
        // Rows written as @row[@cell{...} ...] live in the options or the body.
        std::vector<scan::Cmd> row_cmds;
        for (const scan::Cmd* c : scan::commands(toks)) {
            if (c->name(text) == "row") row_cmds.push_back(*c);
        }
        if (cmd.body) {
            for (const scan::Cmd& c : top_commands(*cmd.body, 0)) {
                if (c.name(text) == "row") row_cmds.push_back(c);
            }
        }
        std::vector<std::vector<std::string>> rows;
        if (!row_cmds.empty()) {
            syntax = TableSyntax::ScribbleRow;
            for (const auto& row : row_cmds) {
                std::vector<std::string> cells;
                for (int pass = 0; pass < 2; ++pass) {
                    if (pass == 0) {
                        if (!row.opts) continue;
                    } else {
                        if (!row.body) continue;
                    }
                    scan::Range r = pass == 0 ? *row.opts : *row.body;
                    std::vector<scan::Tok> rtoks = scan::racket_tokens(text, r);
                    for (const scan::Cmd* c : scan::commands(rtoks)) {
                        if (c->name(text) == "cell") {
                            cells.push_back(std::string(str_trim(c->body_text(text))));
                        }
                    }
                }
                if (cells.empty()) {
                    std::string joined;
                    bool first_part = true;
                    for (int pass = 0; pass < 2; ++pass) {
                        if (pass == 0) {
                            if (!row.opts) continue;
                        } else {
                            if (!row.body) continue;
                        }
                        scan::Range r = pass == 0 ? *row.opts : *row.body;
                        if (!first_part) joined.push_back(' ');
                        std::string_view part = str_trim(sub(text, r.start, r.end));
                        joined.append(part);
                        first_part = false;
                    }
                    cells.push_back(std::move(joined));
                }
                rows.push_back(std::move(cells));
            }
        } else {
            std::vector<scan::Value> values = scan::parse_datums(toks);
            auto parsed = scan::rows_from(values, text);
            if (parsed) rows = std::move(*parsed);
        }
        size_t cols = 0;
        for (const auto& r : rows) cols = std::max(cols, r.size());
        std::vector<Align> aligns(cols, Align::None);
        // #:column-properties '(left right ...).
        for (size_t ti = 0; ti < toks.size(); ++ti) {
            if (!toks[ti].is_atom("#:column-properties")) continue;
            size_t col = 0;
            for (size_t j = ti + 1; j < toks.size(); ++j) {
                const scan::Tok& t = toks[j];
                if (t.kind == scan::TokKind::Close) break;
                if (t.kind == scan::TokKind::Atom) {
                    if (t.text == "'") continue;
                    std::string_view a = t.text;
                    while (!a.empty() && a.front() == '\'') a.remove_prefix(1);
                    if (col < aligns.size()) {
                        if (a == "left") aligns[col] = Align::Left;
                        else if (a == "right") aligns[col] = Align::Right;
                        else if (a == "center") aligns[col] = Align::Center;
                        else aligns[col] = Align::None;
                    }
                    ++col;
                }
            }
            break;
        }
        // Every option stays, so that rewriting the table keeps the ones the
        // editor does not edit.
        auto options = scan::option_pairs(toks, text);
        Element el = frame_element(cmd, ElData(TextEl{TextKind::paragraph(), nullptr}));
        TableEl t;
        t.syntax = syntax;
        t.rows = std::move(rows);
        t.header_rows = 0;
        t.aligns = std::move(aligns);
        t.indent = "";
        t.head = "@" + name;
        t.options = std::move(options);
        el.data = ElData(std::move(t));
        emit(std::move(el));
    }

    void figure(const scan::Cmd& cmd) {
        scan::Range body = cmd.body ? *cmd.body : scan::Range{0, 0};
        std::vector<ImageItem> items = images_in(body);
        Element el = frame_element(cmd, ElData(TextEl{TextKind::paragraph(), nullptr}));
        ImagesEl im;
        im.items = std::move(items);
        DirectiveInfo di;
        di.name = std::string(cmd.name(text));
        di.head = std::string(sub(text, cmd.start, cmd.name_end));
        di.caption = std::nullopt;
        im.directive = std::move(di);
        el.data = ElData(std::move(im));
        emit(std::move(el));
    }

    // @image forms inside range, at any depth.
    std::vector<ImageItem> images_in(scan::Range range) const {
        std::vector<ImageItem> out;
        size_t i = range.start;
        while (i < range.end && i < text.size()) {
            if (text[i] == '@') {
                auto c = scan::command_at(text, i, 0);
                if (c) {
                    if (c->end > range.end) break;
                    if (c->name(text) == "image") {
                        out.push_back(image_item(*c, text));
                    } else if (c->body) {
                        auto inner = images_in(*c->body);
                        out.insert(out.end(), std::make_move_iterator(inner.begin()),
                                   std::make_move_iterator(inner.end()));
                    }
                    i = c->end;
                    continue;
                }
            }
            ++i;
        }
        return out;
    }

    void code(const scan::Cmd& cmd, const std::string& name, const std::string& default_lang) {
        scan::Range opts = cmd.opts ? *cmd.opts : scan::Range{0, 0};
        std::vector<scan::Tok> toks = scan::racket_tokens(text, opts);
        scan::Range body = cmd.body ? *cmd.body : scan::Range{0, 0};
        // The manual spells the option #:lang; #:language is accepted as a
        // synonym.
        std::string lang;
        auto la = scan::keyword_arg(toks, text, "#:lang");
        if (!la) la = scan::keyword_arg(toks, text, "#:language");
        if (la) lang = std::string(str_trim(*la));
        if (lang.empty()) {
            // A leading #lang ... line names the language of a code block.
            std::string_view head = sub(text, body.start, body.end);
            head = trim_start_sp_tab(head);
            if (sub(head, 0, 6).size() == 6 && head.substr(0, 6) == "#lang ") {
                std::string_view rest = head.substr(6);
                size_t nl = rest.find('\n');
                std::string_view line = nl == std::string_view::npos ? rest : rest.substr(0, nl);
                if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
                lang = std::string(str_trim(line));
            } else {
                lang = default_lang;
            }
        }
        LineRange content = body_lines(body.start, body.end);
        Element el = frame_element(cmd, ElData(TextEl{TextKind::paragraph(), nullptr}));
        CodeEl ce;
        ce.content = content;
        ce.lang = lang;
        ce.info = "";
        ce.style = CodeStyle::scribble(name, std::string(sub(text, opts.start, opts.end)));
        el.data = ElData(std::move(ce));
        // The code itself is shown as written.
        size_t first = (size_t)(el.lines.start - base_line);
        for (size_t k = 0; k < el.hidden_start.size(); ++k) {
            uint32_t line = (uint32_t)(first + k);
            if (line + base_line >= content.start && line < content.end) {
                el.hidden_start[k] = 0;
            }
        }
        emit(std::move(el));
    }

    TopKind top_kind() const {
        if (els.empty()) return TopKind::Paragraph;
        const auto& data = els.front().data;
        if (auto* t = std::get_if<TextEl>(&data)) {
            switch (t->kind.tag) {
                case TextKind::Tag::Title:
                case TextKind::Tag::Heading:
                    return TopKind::Heading;
                case TextKind::Tag::Comment:
                    return TopKind::Comment;
                case TextKind::Tag::Meta:
                    return TopKind::Meta;
                case TextKind::Tag::ListItem:
                    return TopKind::List;
                default:
                    return TopKind::Paragraph;
            }
        }
        if (std::holds_alternative<CodeEl>(data)) return TopKind::Code;
        if (std::holds_alternative<MathEl>(data)) return TopKind::Math;
        if (std::holds_alternative<TableEl>(data)) return TopKind::Table;
        if (std::holds_alternative<ImagesEl>(data)) return TopKind::Images;
        if (std::holds_alternative<RuleData>(data)) return TopKind::Rule;
        return TopKind::Paragraph;
    }
};

// ---------------------------------------------------------------------------
// Helpers

// @image[...]... -> item: the path is the first string of the options (or the
// body when it is a bare path); the body is the alternate text.
ImageItem image_item(const scan::Cmd& cmd, std::string_view text) {
    scan::Range opts = cmd.opts ? *cmd.opts : scan::Range{0, 0};
    std::vector<scan::Tok> toks = scan::racket_tokens(text, opts);
    std::string_view body = str_trim(cmd.body_text(text));
    std::string src;
    for (const auto& t : toks) {
        if (t.kind == scan::TokKind::Str) {
            src = t.text;
            break;
        }
    }
    std::string alt(body);
    if (src.empty() && !body.empty() && !contains_ws(body)) {
        src = std::move(alt);
        alt.clear();
    }
    auto number = [&](std::string_view key) -> std::optional<float> {
        auto v = scan::keyword_arg(toks, text, key);
        if (!v) return std::nullopt;
        std::string_view s = *v;
        while (!s.empty() && s.back() == '%') s.remove_suffix(1);
        s = str_trim(s);
        return parse_f32(s);
    };
    ImageItem item;
    item.src = src;
    item.alt = alt;
    item.title = "";
    if (auto w = number("#:width")) item.width = float_as_u32(*w);
    if (auto sc = number("#:scale")) item.scale = *sc;
    return item;
}

std::string note_command_name(std::string_view name) {
    for (std::string_view n : NOTE_COMMANDS) {
        if (n == name) return std::string(n);
    }
    return "margin-note";
}

NoteSpan note_of(const scan::Cmd& cmd, std::string_view text, size_t base) {
    std::vector<scan::Tok> toks;
    if (cmd.opts) toks = scan::racket_tokens(text, *cmd.opts);
    bool has_option = false;
    bool on = false;
    for (const auto& t : toks) {
        if (t.is_atom("#:footnote?")) has_option = true;
        if (t.is_atom("#t") || t.is_atom("#true")) on = true;
    }
    std::string name = note_command_name(cmd.name(text));
    NoteSpan sp;
    sp.command = name;
    if (cmd.opts) sp.opts = ByteSpan{cmd.opts->start + base, cmd.opts->end + base};
    if (cmd.body) {
        sp.body = ByteSpan{cmd.body->start + base, cmd.body->end + base};
    } else {
        sp.body = ByteSpan{base, base};
    }
    sp.footnote = name == "footnote" || (has_option && on);
    sp.has_footnote_option = has_option;
    sp.text = plain_text(cmd.body_text(text));
    return sp;
}

// Visit every @ form in text-mode text[from..to], bodies and options included.
void walk_commands(std::string_view text, size_t from, size_t to, uint32_t depth,
                   const std::function<void(const scan::Cmd&)>& visit) {
    if (depth > scan::MAX_DEPTH) return;
    size_t i = from;
    while (i < to && i < text.size()) {
        if (text[i] == '@') {
            auto c = scan::command_at(text, i, 0);
            if (c) {
                if (c->end <= to) {
                    visit(*c);
                    if (c->body) {
                        walk_commands(text, c->body->start, c->body->end, depth + 1, visit);
                    }
                    if (c->opts) {
                        walk_commands(text, c->opts->start, c->opts->end, depth + 1, visit);
                    }
                }
                i = c->end;
                continue;
            }
        }
        ++i;
    }
}

// Collect the note anchors of a paragraph into document definitions.
void collect_notes(std::string_view text, size_t from, size_t to, std::vector<NoteDef>& out,
                   const std::function<std::pair<uint32_t, uint32_t>(size_t)>& place_of,
                   uint32_t depth) {
    walk_commands(text, from, to, depth, [&](const scan::Cmd& c) {
        if (is_note_command(c.name(text))) {
            NoteSpan n = note_of(c, text, 0);
            auto place = place_of(c.start);
            NoteDef nd;
            nd.line = place.first;
            nd.column = place.second;
            nd.footnote = n.footnote;
            nd.command = n.command;
            nd.text = n.text;
            out.push_back(std::move(nd));
        }
    });
}

// ---------------------------------------------------------------------------
// Public entry points

bool is_note_command(std::string_view name) {
    for (std::string_view n : NOTE_COMMANDS) {
        if (n == name) return true;
    }
    return false;
}

std::pair<TopBlock, uint32_t> parse_top(const Lines& lines, uint32_t start) {
    Ctx ctx;
    uint32_t next = parse_block(lines, start, ctx);
    return {finish(std::move(ctx), start, next), next};
}

// Parse the paragraph starting at the non-blank line start.
uint32_t parse_block(const Lines& lines, uint32_t start, Ctx& ctx) {
    std::string_view first = lines.get(start);
    std::string_view trimmed = trim_start_sp_tab(first);
    if (trimmed == "#lang" || starts_with(trimmed, "#lang ") || starts_with(trimmed, "#lang\t")) {
        ctx.kind = TopKind::Meta;
        ctx.push(Element::text(LineRange{start, start + 1}, TextKind::meta()));
        return start + 1;
    }

    Block block = read_block(lines, start);
    Flow flow(block.text, block.line_starts, start);
    flow.range(scan::Range{0, block.text.size()}, Style::Normal, 0);
    // Margin notes / footnotes anywhere in the paragraph feed the sidebar.
    if (block.text.find("@margin-note") != std::string::npos ||
        block.text.find("@footnote") != std::string::npos) {
        std::vector<NoteDef> notes;
        const std::vector<uint32_t>& starts = block.line_starts;
        auto place_of = [&](size_t off) -> std::pair<uint32_t, uint32_t> {
            uint32_t o = (uint32_t)off;
            auto it = std::upper_bound(starts.begin(), starts.end(), o);
            size_t i = (size_t)(it - starts.begin());
            if (i == 0) i = 1;
            i -= 1;
            return {start + (uint32_t)i, (uint32_t)(off - (size_t)starts[i])};
        };
        collect_notes(block.text, 0, block.text.size(), notes, place_of, 0);
        flow.defs.notes = std::move(notes);
    }
    ctx.kind = flow.top_kind();
    if (flow.els.empty()) {
        // Only whitespace-only content can get here; keep it editable.
        flow.els.push_back(Element::text(LineRange{start, block.end}, TextKind::paragraph()));
        ctx.kind = TopKind::Paragraph;
    }
    ctx.els.insert(ctx.els.end(), std::make_move_iterator(flow.els.begin()),
                   std::make_move_iterator(flow.els.end()));
    merge_defs(ctx, std::move(flow.defs));
    return block.end;
}

// Visible plain text of Scribble source (commands unwrapped, comments and
// Racket forms dropped).
std::string plain_text(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] == '@') {
            auto c = scan::command_at(text, i, 0);
            if (c) {
                if (c->kind == scan::CmdKind::Command && c->body) {
                    out += plain_text(sub(text, c->body->start, c->body->end));
                }
                i = c->end;
                continue;
            }
        }
        char32_t cp = 0;
        size_t n = utf8_decode(text, i, cp);
        if (n == 0) n = 1;
        out.append(text.data() + i, n);
        i += n;
    }
    return out;
}

// All margin notes / footnotes of the paragraph starting at start_line, with
// absolute byte ranges (used by the annotation sidebar).
std::vector<NoteSpan> notes_in_block(const TextBuffer& buf, uint32_t start_line) {
    BufLines lines(buf);
    Block block = read_block(lines, start_line);
    size_t base = buf.line_start(start_line);
    std::vector<NoteSpan> out;
    walk_commands(block.text, 0, block.text.size(), 0, [&](const scan::Cmd& c) {
        if (is_note_command(c.name(block.text))) {
            out.push_back(note_of(c, block.text, base));
        }
    });
    return out;
}

// Serialize a Scribble table back to @tabular[...]: the options as written
// (one per line when there are several), then either the (list (list ...) ...)
// form, or a body of @row[@cell{...} ...] lines.
std::string render_tabular(const std::vector<std::vector<std::string>>& rows, TableSyntax syntax,
                           const std::string& head,
                           const std::vector<std::pair<std::string, std::string>>& options) {
    std::string pad(head.size() + 1, ' ');
    std::string out;
    if (syntax == TableSyntax::ScribbleRow) {
        out += head;
        out.push_back('[');
        for (size_t i = 0; i < options.size(); ++i) {
            if (i > 0) {
                out.push_back('\n');
                out += pad;
            }
            out += options[i].first;
            if (!options[i].second.empty()) {
                out.push_back(' ');
                out += options[i].second;
            }
        }
        out += "]{\n";
        for (const auto& row : rows) {
            out += pad;
            out += "  @row[";
            for (size_t c = 0; c < row.size(); ++c) {
                if (c > 0) out.push_back(' ');
                out += "@cell{";
                out += row[c];
                out.push_back('}');
            }
            out += "]\n";
        }
        out.push_back('}');
        return out;
    }
    bool first = true;
    for (const auto& kv : options) {
        if (first) {
            out += head;
            out.push_back('[');
            first = false;
        } else {
            out.push_back('\n');
            out += pad;
        }
        out += kv.first;
        if (!kv.second.empty()) {
            out.push_back(' ');
            out += kv.second;
        }
    }
    if (first) {
        out += head;
        out.push_back('[');
    } else {
        out.push_back('\n');
        out += pad;
    }
    out += "(list";
    for (const auto& row : rows) {
        out.push_back('\n');
        out += pad;
        out += "      (list";
        for (const auto& cell : row) {
            out.push_back(' ');
            out += racket_cell(cell);
        }
        out.push_back(')');
    }
    out += ")]";
    return out;
}

// A cell as Racket source: @ forms stay as written, other text becomes a
// string literal.
std::string racket_cell(std::string_view cell) {
    if (!cell.empty() && cell.front() == '@') return std::string(cell);
    std::string out;
    out.reserve(cell.size() + 2);
    out.push_back('"');
    for (char c : cell) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
}

}  // namespace macabea::core::parse::scribble

