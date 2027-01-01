// Tests for the Pygments lexer engine (src/highlight/pyg_engine.*).
// Standalone: compile with tests/pyg_tests.cpp + src/highlight/pyg_engine.cpp + src/core/textutil.cpp
#include "highlight/pyg_engine.h"

#include <cstdio>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

using macabea::highlight::Span;
using macabea::highlight::Token;
using macabea::highlight::pyg::Engine;
using macabea::highlight::pyg::LexerInfo;

namespace {

int g_checks = 0;
int g_failures = 0;

const char* tokName(Token t) {
    switch (t) {
        case Token::Plain: return "Plain";
        case Token::Comment: return "Comment";
        case Token::Preproc: return "Preproc";
        case Token::String: return "String";
        case Token::Char: return "Char";
        case Token::Number: return "Number";
        case Token::Keyword: return "Keyword";
        case Token::Type: return "Type";
        case Token::Function: return "Function";
        case Token::Constant: return "Constant";
        case Token::Variable: return "Variable";
        case Token::Operator: return "Operator";
        case Token::Punctuation: return "Punctuation";
    }
    return "?";
}

std::string esc(std::string_view s) {
    std::string out;
    for (char c : s) {
        if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else out.push_back(c);
    }
    return out;
}

void fail(int line, const std::string& msg) {
    ++g_failures;
    std::printf("FAIL (line %d): %s\n", line, msg.c_str());
}

bool check(bool ok, int line, const char* expr) {
    ++g_checks;
    if (!ok) fail(line, expr);
    return ok;
}

void checkEqInt(long long got, long long want, int line, const char* expr) {
    ++g_checks;
    if (got != want) {
        fail(line, std::string(expr) + " (got " + std::to_string(got) + ", want " + std::to_string(want) + ")");
    }
}

void checkEqStr(const std::string& got, const std::string& want, int line, const char* expr) {
    ++g_checks;
    if (got != want) fail(line, std::string(expr) + " (got \"" + got + "\", want \"" + want + "\")");
}

#define CHECK(cond) ::check((cond), __LINE__, #cond)
#define CHECK_INT(got, want) ::checkEqInt((long long)(got), (long long)(want), __LINE__, #got " == " #want)
#define CHECK_STR(got, want) ::checkEqStr((got), (want), __LINE__, #got " == " #want)

void dumpSpans(std::string_view line, const std::vector<Span>& spans) {
    std::printf("  line=\"%s\" (%zu bytes), spans=%zu\n", esc(line).c_str(), line.size(), spans.size());
    for (const Span& s : spans) {
        std::string_view piece;
        if (s.start <= line.size() && s.end <= line.size() && s.start <= s.end) {
            piece = line.substr(s.start, s.end - s.start);
        }
        std::printf("    [%u,%u) %-11s \"%s\"\n", s.start, s.end, tokName(s.token), esc(piece).c_str());
    }
}

// Every span is in-bounds, non-empty, non-Plain, sorted and disjoint.
bool validSpans(std::string_view line, const std::vector<Span>& spans, size_t from = 0) {
    bool ok = true;
    size_t prevEnd = 0;
    for (size_t i = from; i < spans.size(); ++i) {
        const Span& s = spans[i];
        if (s.start >= s.end || s.end > line.size() || s.token == Token::Plain || (i > from && s.start < prevEnd)) {
            ok = false;
        }
        prevEnd = s.end;
    }
    ++g_checks;
    if (!ok) {
        dumpSpans(line, spans);
        fail(__LINE__, "span invariant broken");
    }
    return ok;
}

Token tokenAt(const std::vector<Span>& spans, size_t pos) {
    for (const Span& s : spans) {
        if (pos >= s.start && pos < s.end) return s.token;
    }
    return Token::Plain;
}

void expectTok(std::string_view line, const std::vector<Span>& spans, size_t pos, Token want, int srcLine) {
    ++g_checks;
    Token got = tokenAt(spans, pos);
    if (got != want) {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "token at byte %zu = %s, want %s", pos, tokName(got), tokName(want));
        dumpSpans(line, spans);
        fail(srcLine, buf);
    }
}
#define EXPECT_TOK(line, spans, pos, tok) ::expectTok((line), (spans), (pos), (tok), __LINE__)

bool hasSpan(const std::vector<Span>& spans, uint32_t start, uint32_t end, Token tok) {
    for (const Span& s : spans) {
        if (s.start == start && s.end == end && s.token == tok) return true;
    }
    return false;
}

bool allToken(std::string_view line, const std::vector<Span>& spans, Token want) {
    if (line.empty()) return spans.empty();
    size_t covered = 0;
    for (const Span& s : spans) {
        if (s.token == want) covered += s.end - s.start;
    }
    return covered == line.size();
}

std::string lowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

struct Highlighted {
    std::vector<Span> spans;
};

Highlighted run(Engine& eng, int lang, std::string_view line, Engine::LineState& st) {
    Highlighted r;
    eng.highlight_line(lang, line, st, r.spans);
    validSpans(line, r.spans);
    return r;
}

int runAll() {
    Engine& eng = Engine::instance();

    // ---- loading and language list ----------------------------------------
    std::string err = "sentinel";
    bool ok = eng.ensure_loaded(&err);
    CHECK(ok);
    if (!ok) {
        std::printf("ensure_loaded failed: %s\n", err.c_str());
        return 1;
    }
    CHECK(eng.loaded());

    std::string err2 = "sentinel";
    CHECK(eng.ensure_loaded(&err2));  // repeatable
    CHECK(err2.empty());

    const auto& langs = eng.languages();
    CHECK(langs.size() > 500);
    CHECK_STR(langs[0].id, "text");
    CHECK_STR(langs[0].name, "Plain Text");

    bool sorted = true;
    std::unordered_set<std::string> seen;
    bool unique = true;
    for (size_t i = 1; i < langs.size(); ++i) {
        if (i >= 2 && lowerAscii(langs[i - 1].name) > lowerAscii(langs[i].name)) sorted = false;
        if (!seen.insert(lowerAscii(langs[i].name)).second) unique = false;
    }
    CHECK(sorted);
    CHECK(unique);

    // ---- resolve ------------------------------------------------------------
    auto idOf = [&](std::string_view q) -> std::string {
        int i = eng.resolve(q);
        return (i >= 0 && static_cast<size_t>(i) < langs.size()) ? langs[static_cast<size_t>(i)].id
                                                                  : std::string("<invalid>");
    };
    CHECK_INT(eng.resolve("text"), 0);
    CHECK_INT(eng.resolve("Plain Text"), 0);
    CHECK_INT(eng.resolve(" .TXT "), 0);
    CHECK_INT(eng.resolve("txt"), 0);
    CHECK_INT(eng.resolve("zzz_no_such_language_xyz"), -1);
    CHECK_INT(eng.resolve(""), -1);
    CHECK_INT(eng.resolve("..."), -1);

    const int py = eng.resolve("python");
    const int rs = eng.resolve("rust");
    const int cpp = eng.resolve("cpp");
    const int js = eng.resolve("javascript");
    const int c = eng.resolve("c");
    const int html = eng.resolve("html");
    const int json = eng.resolve("json");
    CHECK(py > 0);
    CHECK(rs > 0);
    CHECK(cpp > 0);
    CHECK(js > 0);
    CHECK(c > 0);
    CHECK(html > 0);
    CHECK(json > 0);

    CHECK_STR(idOf("python"), "PythonLexer");
    CHECK_STR(idOf("py"), "PythonLexer");
    CHECK_STR(idOf("rust"), "RustLexer");
    CHECK_STR(idOf("rs"), "RustLexer");
    CHECK_STR(idOf("c++"), "CppLexer");
    CHECK_STR(idOf("cpp"), "CppLexer");
    CHECK_STR(idOf("javascript"), "JavascriptLexer");
    CHECK_STR(idOf("js"), "JavascriptLexer");
    CHECK_STR(idOf("  .PY  "), "PythonLexer");
    CHECK_STR(idOf("Python"), "PythonLexer");
    CHECK_STR(idOf(".rs"), "RustLexer");
    CHECK_STR(idOf("PythonLexer"), "PythonLexer");
    CHECK_STR(idOf("html"), "HtmlLexer");
    CHECK_STR(idOf("json"), "JsonLexer");
    CHECK_STR(idOf("c"), "CLexer");
    CHECK_STR(idOf("C++"), "CppLexer");
    CHECK_INT(eng.resolve("py"), py);
    CHECK_INT(eng.resolve("rs"), rs);
    CHECK_INT(eng.resolve("c++"), cpp);
    CHECK_INT(eng.resolve("js"), js);

    // ---- resolve_file -------------------------------------------------------
    CHECK_INT(eng.resolve_file("a.py"), py);
    CHECK_INT(eng.resolve_file("a.rs"), rs);
    CHECK_INT(eng.resolve_file("C:\\proj\\src\\dir\\main.cpp"), cpp);
    CHECK_INT(eng.resolve_file("app.js"), js);
    CHECK_INT(eng.resolve_file("main.c"), c);
    CHECK_INT(eng.resolve_file("index.html"), html);
    CHECK_INT(eng.resolve_file("data.json"), json);
    CHECK_INT(eng.resolve_file("notes.txt"), 0);
    CHECK_INT(eng.resolve_file("no_such_ext.zzzzz"), 0);
    CHECK_INT(eng.resolve_file("README"), 0);
    CHECK_INT(eng.resolve_file(""), 0);
    CHECK_INT(eng.resolve_file("script", "#!/usr/bin/env python3"), py);
    CHECK_INT(eng.resolve_file("script", "#!/usr/bin/python3.11 -u"), py);
    CHECK_INT(eng.resolve_file("script", "#!/bin/bash"), eng.resolve("bash"));
    CHECK_INT(eng.resolve_file("script", "#!/usr/bin/env node"), js);
    CHECK_INT(eng.resolve_file("build.script", "#lang racket\n"), eng.resolve("racket"));
    CHECK_INT(eng.resolve_file("mystery", "# -*- mode: python; -*-"), py);
    CHECK_INT(eng.resolve_file("mystery", "# vim: set ft=rust :"), rs);
    CHECK_INT(eng.resolve_file("Makefile"), eng.resolve("make"));
    CHECK_INT(eng.resolve_file("tool.txt", "#!/usr/bin/env python3"), py);
    CHECK(eng.resolve("bash") > 0);
    CHECK(eng.resolve("racket") > 0);
    CHECK(eng.resolve("make") > 0);

    // ---- Python: basic lines and cross-line triple-quoted string ----------
    {
        Engine::LineState st;
        std::string l1 = "def f(x):";
        auto r1 = run(eng, py, l1, st);
        EXPECT_TOK(l1, r1.spans, 0, Token::Keyword);   // def
        EXPECT_TOK(l1, r1.spans, 2, Token::Keyword);   // f in def
        EXPECT_TOK(l1, r1.spans, 4, Token::Function);  // f
        CHECK(hasSpan(r1.spans, 0, 3, Token::Keyword));
        CHECK(hasSpan(r1.spans, 4, 5, Token::Function));
        CHECK_INT(st.stack.size(), 1);
        CHECK_STR(st.stack[0], "root");

        std::string l2 = "    return \"hi\" # c";
        auto r2 = run(eng, py, l2, st);
        EXPECT_TOK(l2, r2.spans, 4, Token::Keyword);  // return
        EXPECT_TOK(l2, r2.spans, 11, Token::String);  // opening quote
        EXPECT_TOK(l2, r2.spans, 12, Token::String);  // h
        EXPECT_TOK(l2, r2.spans, 13, Token::String);  // i
        EXPECT_TOK(l2, r2.spans, 14, Token::String);  // closing quote
        EXPECT_TOK(l2, r2.spans, 15, Token::Plain);   // space
        EXPECT_TOK(l2, r2.spans, 16, Token::Comment); // #
        EXPECT_TOK(l2, r2.spans, 18, Token::Comment); // c
        CHECK(hasSpan(r2.spans, 4, 10, Token::Keyword));
        CHECK(hasSpan(r2.spans, 11, 15, Token::String));
        CHECK(hasSpan(r2.spans, 16, 19, Token::Comment));
    }
    {
        Engine::LineState st;
        std::string l1 = "x = \"\"\"start";
        auto r1 = run(eng, py, l1, st);
        EXPECT_TOK(l1, r1.spans, 4, Token::String);
        EXPECT_TOK(l1, r1.spans, 7, Token::String);  // 's' of start
        CHECK(st.stack.size() > 1);
        CHECK(st.stack.back() != "root");

        std::string l2 = "middle \"quote\" line";
        auto r2 = run(eng, py, l2, st);
        CHECK(allToken(l2, r2.spans, Token::String));

        std::string l3 = "end\"\"\" + 1";
        auto r3 = run(eng, py, l3, st);
        EXPECT_TOK(l3, r3.spans, 0, Token::String);
        EXPECT_TOK(l3, r3.spans, 3, Token::String);
        EXPECT_TOK(l3, r3.spans, 7, Token::Operator);  // +
        EXPECT_TOK(l3, r3.spans, 9, Token::Number);    // 1
        CHECK_INT(st.stack.size(), 1);
        CHECK_STR(st.stack[0], "root");

        std::string l4 = "y = 2";
        auto r4 = run(eng, py, l4, st);
        EXPECT_TOK(l4, r4.spans, 0, Token::Variable);  // y
        EXPECT_TOK(l4, r4.spans, 2, Token::Operator);  // =
        EXPECT_TOK(l4, r4.spans, 4, Token::Number);    // 2
    }
    {
        // UTF-8 content keeps byte offsets valid.
        Engine::LineState st;
        std::string l = "s = \"\xE4\xBD\xA0\xE5\xA5\xBD\"";  // s = "你好"
        auto r = run(eng, py, l, st);
        CHECK_INT(l.size(), 12);
        EXPECT_TOK(l, r.spans, 4, Token::String);
        EXPECT_TOK(l, r.spans, 5, Token::String);
        EXPECT_TOK(l, r.spans, 8, Token::String);
        EXPECT_TOK(l, r.spans, 11, Token::String);
    }

    // ---- Rust ---------------------------------------------------------------
    {
        Engine::LineState st;
        std::string l = "fn main() { let x: i32 = 1; }";
        auto r = run(eng, rs, l, st);
        EXPECT_TOK(l, r.spans, 0, Token::Keyword);   // fn
        EXPECT_TOK(l, r.spans, 3, Token::Function);  // main
        EXPECT_TOK(l, r.spans, 12, Token::Keyword);  // let
        EXPECT_TOK(l, r.spans, 19, Token::Type);     // i32
        EXPECT_TOK(l, r.spans, 23, Token::Operator); // =
        EXPECT_TOK(l, r.spans, 25, Token::Number);   // 1
        CHECK(hasSpan(r.spans, 0, 2, Token::Keyword));
        CHECK(hasSpan(r.spans, 3, 7, Token::Function));
        CHECK(hasSpan(r.spans, 19, 22, Token::Type));
        CHECK(hasSpan(r.spans, 25, 26, Token::Number));
        // Rust's root state pushes a persistent "base" state; "root" stays at the bottom.
        CHECK(!st.stack.empty());
        CHECK_STR(st.stack.front(), "root");
        CHECK_STR(st.stack.back(), "base");
    }

    // ---- C ------------------------------------------------------------------
    {
        Engine::LineState st;
        std::string l = "int main(){return 0;}";
        auto r = run(eng, c, l, st);
        EXPECT_TOK(l, r.spans, 0, Token::Type);      // int
        EXPECT_TOK(l, r.spans, 4, Token::Function);  // main
        EXPECT_TOK(l, r.spans, 11, Token::Keyword);  // return
        EXPECT_TOK(l, r.spans, 18, Token::Number);   // 0
        CHECK(hasSpan(r.spans, 0, 3, Token::Type));
        CHECK(hasSpan(r.spans, 4, 8, Token::Function));
        CHECK(hasSpan(r.spans, 11, 17, Token::Keyword));
        CHECK(hasSpan(r.spans, 18, 19, Token::Number));
    }
    {
        // Rust block comments are modelled with a "comment" state, so they carry across lines.
        Engine::LineState st;
        std::string r1 = "let x = 1; /* start";
        auto q1 = run(eng, rs, r1, st);
        EXPECT_TOK(r1, q1.spans, 0, Token::Keyword);   // let
        EXPECT_TOK(r1, q1.spans, 8, Token::Number);    // 1
        EXPECT_TOK(r1, q1.spans, 11, Token::Comment);  // /*
        CHECK(hasSpan(q1.spans, 11, 19, Token::Comment));
        CHECK(st.stack.size() > 1);
        CHECK_STR(st.stack.back(), "comment");

        std::string r2 = "still comment";
        auto q2 = run(eng, rs, r2, st);
        CHECK(allToken(r2, q2.spans, Token::Comment));
        CHECK_STR(st.stack.back(), "comment");

        std::string r3 = "end */ let y = 2;";
        auto q3 = run(eng, rs, r3, st);
        EXPECT_TOK(r3, q3.spans, 0, Token::Comment);
        EXPECT_TOK(r3, q3.spans, 4, Token::Comment);
        EXPECT_TOK(r3, q3.spans, 7, Token::Keyword);   // let
        EXPECT_TOK(r3, q3.spans, 15, Token::Number);   // 2
        CHECK(hasSpan(q3.spans, 0, 6, Token::Comment));
        CHECK(hasSpan(q3.spans, 7, 10, Token::Keyword));
        CHECK(hasSpan(q3.spans, 15, 16, Token::Number));
        bool commentStateLeft = false;
        for (const auto& name : st.stack) {
            if (name == "comment") commentStateLeft = true;
        }
        CHECK(!commentStateLeft);
        CHECK(!st.stack.empty());
        CHECK_STR(st.stack.front(), "root");
    }

    // ---- HTML ---------------------------------------------------------------
    {
        Engine::LineState st;
        std::string l = "<div class=\"x\">hi</div>";
        auto r = run(eng, html, l, st);
        EXPECT_TOK(l, r.spans, 0, Token::Punctuation);  // <
        EXPECT_TOK(l, r.spans, 1, Token::Keyword);      // div (Name.Tag)
        EXPECT_TOK(l, r.spans, 5, Token::Variable);     // class (Name.Attribute)
        EXPECT_TOK(l, r.spans, 10, Token::Operator);    // =
        EXPECT_TOK(l, r.spans, 11, Token::String);      // "x"
        EXPECT_TOK(l, r.spans, 15, Token::Plain);       // text
        EXPECT_TOK(l, r.spans, 19, Token::Keyword);     // div (Name.Tag)
        CHECK_INT(st.stack.size(), 1);
        CHECK_STR(st.stack[0], "root");
    }

    // ---- JSON (fallback lexer in the database) ------------------------------
    {
        Engine::LineState st;
        std::string l = "{\"a\": 1, \"b\": true}";
        auto r = run(eng, json, l, st);
        EXPECT_TOK(l, r.spans, 1, Token::String);    // "a"
        EXPECT_TOK(l, r.spans, 6, Token::Number);    // 1
        EXPECT_TOK(l, r.spans, 9, Token::String);    // "b"
        EXPECT_TOK(l, r.spans, 14, Token::Constant); // true
        CHECK(hasSpan(r.spans, 1, 4, Token::String));
        CHECK(hasSpan(r.spans, 6, 7, Token::Number));
        CHECK(hasSpan(r.spans, 9, 12, Token::String));
        CHECK(hasSpan(r.spans, 14, 18, Token::Constant));
    }

    // ---- JavaScript ---------------------------------------------------------
    {
        Engine::LineState st;
        std::string l = "const x = 42; // c";
        auto r = run(eng, js, l, st);
        EXPECT_TOK(l, r.spans, 0, Token::Keyword);   // const
        EXPECT_TOK(l, r.spans, 10, Token::Number);   // 42
        EXPECT_TOK(l, r.spans, 14, Token::Comment);  // // c
        EXPECT_TOK(l, r.spans, 17, Token::Comment);  // c
        CHECK(hasSpan(r.spans, 0, 5, Token::Keyword));
        CHECK(hasSpan(r.spans, 10, 12, Token::Number));
        CHECK(hasSpan(r.spans, 14, 18, Token::Comment));
    }

    // ---- newline handling and out-append semantics -------------------------
    {
        Engine::LineState st;
        std::vector<Span> spans;
        eng.highlight_line(py, std::string_view("return 7\n"), st, spans);
        validSpans("return 7", spans);
        CHECK(hasSpan(spans, 0, 6, Token::Keyword));
        CHECK(hasSpan(spans, 7, 8, Token::Number));

        std::vector<Span> spans2;
        eng.highlight_line(py, std::string_view("return 7\r\n"), st, spans2);
        validSpans("return 7", spans2);
        CHECK(hasSpan(spans2, 0, 6, Token::Keyword));
        CHECK(hasSpan(spans2, 7, 8, Token::Number));
    }
    {
        Engine::LineState st;
        std::vector<Span> out;
        out.push_back(Span{100, 101, Token::Comment});
        eng.highlight_line(py, std::string_view("return 8"), st, out);
        CHECK_INT(out.size(), 3);
        CHECK(out[0] == (Span{100, 101, Token::Comment}));
        CHECK(out.size() >= 3 && out[1] == (Span{0, 6, Token::Keyword}) && out[2] == (Span{7, 8, Token::Number}));
    }

    // ---- plain / unknown indexes --------------------------------------------
    {
        Engine::LineState st;
        std::vector<Span> out;
        eng.highlight_line(0, std::string_view("def f(): pass"), st, out);
        CHECK(out.empty());
        eng.highlight_line(-1, std::string_view("def f(): pass"), st, out);
        CHECK(out.empty());
        eng.highlight_line(999999, std::string_view("def f(): pass"), st, out);
        CHECK(out.empty());
        CHECK(st.stack.empty());

        Engine::LineState st0;
        auto r = run(eng, 0, "int main() {}", st0);
        CHECK(r.spans.empty());
    }
    {
        Engine::LineState st;
        std::vector<Span> out;
        eng.highlight_line(py, std::string_view(""), st, out);
        CHECK(out.empty());
        CHECK_INT(st.stack.size(), 1);
    }

    if (g_failures == 0) {
        std::printf("PASS: %zu languages loaded, %d checks, %d failures\n", langs.size(), g_checks, g_failures);
    } else {
        std::printf("FAILED: %zu languages loaded, %d checks, %d failures\n", langs.size(), g_checks, g_failures);
    }
    return g_failures == 0 ? 0 : 1;
}

}  // namespace

int main() { return runAll(); }
