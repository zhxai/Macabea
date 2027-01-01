#include "highlight/pyg_engine.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

#include "core/textutil.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace macabea::highlight::pyg {
namespace {

// ---------------------------------------------------------------------------
// Small string / UTF-8 helpers
// ---------------------------------------------------------------------------

bool isAsciiSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

std::string lowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::string_view trimSpace(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && isAsciiSpace(s[a])) ++a;
    while (b > a && isAsciiSpace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::vector<std::string> splitChar(std::string_view s, char sep) {
    std::vector<std::string> out;
    size_t start = 0;
    while (true) {
        size_t p = s.find(sep, start);
        if (p == std::string_view::npos) {
            out.emplace_back(s.substr(start));
            break;
        }
        out.emplace_back(s.substr(start, p - start));
        start = p + 1;
    }
    return out;
}

std::vector<std::string> splitPipeList(std::string_view s) {
    std::vector<std::string> out;
    if (s.empty()) return out;
    size_t start = 0;
    while (true) {
        size_t p = s.find('|', start);
        if (p == std::string_view::npos) {
            out.emplace_back(s.substr(start));
            break;
        }
        out.emplace_back(s.substr(start, p - start));
        start = p + 1;
    }
    return out;
}

std::vector<std::string_view> splitWs(std::string_view s) {
    std::vector<std::string_view> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && isAsciiSpace(s[i])) ++i;
        if (i >= s.size()) break;
        size_t j = i;
        while (j < s.size() && !isAsciiSpace(s[j])) ++j;
        out.push_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

std::string_view basenameOf(std::string_view p) {
    size_t s = p.find_last_of("/\\");
    return s == std::string_view::npos ? p : p.substr(s + 1);
}

// Number of bytes in a UTF-8 sequence given its lead byte (1..4); invalid lead -> 1.
int utf8SeqLen(unsigned char lead) {
    if (lead < 0x80) return 1;
    if ((lead & 0xE0) == 0xC0) return 2;
    if ((lead & 0xF0) == 0xE0) return 3;
    if ((lead & 0xF8) == 0xF0) return 4;
    return 1;
}

bool isValidUtf8(std::string_view s) {
    size_t i = 0, n = s.size();
    while (i < n) {
        unsigned char b = static_cast<unsigned char>(s[i]);
        if (b < 0x80) {
            ++i;
            continue;
        }
        size_t need = 0;
        char32_t cp = 0;
        if ((b & 0xE0) == 0xC0) {
            need = 1;
            cp = b & 0x1Fu;
        } else if ((b & 0xF0) == 0xE0) {
            need = 2;
            cp = b & 0x0Fu;
        } else if ((b & 0xF8) == 0xF0) {
            need = 3;
            cp = b & 0x07u;
        } else {
            return false;
        }
        if (i + need >= n) return false;
        for (size_t k = 1; k <= need; ++k) {
            unsigned char c = static_cast<unsigned char>(s[i + k]);
            if ((c & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (c & 0x3Fu);
        }
        if (need == 1 && cp < 0x80) return false;
        if (need == 2 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) return false;
        if (need == 3 && (cp < 0x10000 || cp > 0x10FFFF)) return false;
        i += need + 1;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Windows path helpers (kept local so this module does not depend on src/app)
// ---------------------------------------------------------------------------

std::string wideToUtf8(std::wstring_view w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::string pathToUtf8(const std::filesystem::path& p) { return wideToUtf8(p.wstring()); }

std::filesystem::path exeDir() {
    static const std::filesystem::path dir = [] {
        std::wstring buf(4096, L'\0');
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0 || n >= buf.size()) return std::filesystem::path();
        buf.resize(n);
        return std::filesystem::path(buf).parent_path();
    }();
    return dir;
}

std::vector<std::filesystem::path> dataFileCandidates() {
    std::vector<std::filesystem::path> out;
    const auto exe = exeDir();
    if (!exe.empty()) out.push_back(exe / L"resources" / L"lexers.dat");
    out.push_back(std::filesystem::path(L"resources") / L"lexers.dat");
    {
        std::wstring env(32768, L'\0');
        DWORD n = GetEnvironmentVariableW(L"MACABEA_LEXERS_DAT", env.data(), static_cast<DWORD>(env.size()));
        if (n > 0 && n < env.size()) {
            env.resize(n);
            out.push_back(std::filesystem::path(env));
        }
    }
    out.push_back(std::filesystem::path(L"..") / L".." / L"resources" / L"lexers.dat");
    return out;
}

// ---------------------------------------------------------------------------
// Lexer database (FCLEX1) - port of FeatherCode LexerDatabase
// ---------------------------------------------------------------------------

struct LexerRule {
    std::string pattern;
    uint32_t pyFlags = 0;
    char actionType = 'X';
    std::string actionData;
    std::string newState;
};

struct LexerState {
    std::string name;
    std::vector<LexerRule> rules;
};

struct LexerDef {
    std::string id;
    std::string kind;  // regex | delegating | fallback
    std::string displayName;
    std::vector<std::string> aliases;
    std::vector<std::string> filenames;
    std::vector<std::string> mimetypes;
    std::string rootId, langId, needle;
    int priority = 0;
    size_t order = 0;
    std::vector<LexerState> states;
};

const std::array<int, 256>& base64Table() {
    static const std::array<int, 256> table = [] {
        std::array<int, 256> t;
        t.fill(-1);
        const char* abc = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; ++i) t[static_cast<unsigned char>(abc[i])] = i;
        return t;
    }();
    return table;
}

std::string base64Decode(std::string_view in) {
    const auto& table = base64Table();
    std::string out;
    out.reserve(in.size() * 3 / 4);
    int val = 0, valb = -8;
    for (unsigned char c : in) {
        if (c == '=') break;
        if (table[c] == -1) continue;
        val = (val << 6) + table[c];
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<char>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

struct Db {
    std::vector<LexerDef> defs;
    std::unordered_map<std::string, const LexerDef*> byId;     // lower(id) -> first def
    std::unordered_map<std::string, const LexerDef*> byAlias;  // lower(alias) -> first def
    const LexerDef* plainDef = nullptr;
    size_t ruleCount = 0;

    const LexerDef* findById(std::string_view id) const {
        auto it = byId.find(lowerAscii(id));
        return it == byId.end() ? nullptr : it->second;
    }

    static bool globMatch(std::string_view pattern, std::string_view text, bool ci = true) {
        auto norm = [ci](char c) -> char {
            if (!ci) return c;
            return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        };
        size_t p = 0, t = 0;
        size_t star = std::string_view::npos, match = 0;
        while (t < text.size()) {
            if (p < pattern.size() && (pattern[p] == '?' || norm(pattern[p]) == norm(text[t]))) {
                ++p;
                ++t;
            } else if (p < pattern.size() && pattern[p] == '*') {
                star = p++;
                match = t;
            } else if (p < pattern.size() && pattern[p] == '[') {
                size_t close = pattern.find(']', p + 1);
                if (close != std::string_view::npos) {
                    bool neg = p + 1 < close && (pattern[p + 1] == '!' || pattern[p + 1] == '^');
                    size_t k = p + 1 + (neg ? 1 : 0);
                    bool found = false;
                    char tc = norm(text[t]);
                    while (k < close) {
                        if (k + 2 < close && pattern[k + 1] == '-') {
                            char a = norm(pattern[k]), b = norm(pattern[k + 2]);
                            if (tc >= a && tc <= b) found = true;
                            k += 3;
                        } else {
                            if (tc == norm(pattern[k])) found = true;
                            ++k;
                        }
                    }
                    if (found != neg) {
                        p = close + 1;
                        ++t;
                        continue;
                    }
                }
                if (star != std::string_view::npos) {
                    p = star + 1;
                    t = ++match;
                } else {
                    return false;
                }
            } else if (star != std::string_view::npos) {
                p = star + 1;
                t = ++match;
            } else {
                return false;
            }
        }
        while (p < pattern.size() && pattern[p] == '*') ++p;
        return p == pattern.size();
    }

    const LexerDef* findForFilename(std::string_view path) const {
        size_t slash = path.find_last_of("/\\");
        std::string_view base = slash == std::string_view::npos ? path : path.substr(slash + 1);
        const LexerDef* best = nullptr;
        long bestScore = -1;
        auto kindRank = [](const std::string& kind) {
            if (kind == "regex") return 0;
            if (kind == "delegating") return 1;
            return 2;
        };
        for (const auto& d : defs) {
            for (const auto& pat : d.filenames) {
                if (!globMatch(pat, base, true)) continue;
                long score = d.priority;
                bool wild = pat.find_first_of("*?[") != std::string::npos;
                if (!wild) {
                    score += 10000 + static_cast<long>(pat.size());
                } else if (pat.rfind("*.", 0) == 0 && pat.find_first_of("*?[", 2) == std::string::npos) {
                    score += 5000 + static_cast<long>(pat.size()) * 10;
                } else {
                    score += 3000 - 50 * static_cast<long>(std::count(pat.begin(), pat.end(), '*')) +
                             static_cast<long>(pat.size());
                }
                // Equal scores (e.g. "*.js" matches both JavaScript and JavaScript+Django/Jinja):
                // prefer the plain regex lexer over delegating/fallback variants.
                if (score > bestScore || (score == bestScore && best && kindRank(d.kind) < kindRank(best->kind))) {
                    bestScore = score;
                    best = &d;
                }
            }
        }
        return best;
    }
};

bool parseDatabaseFile(const std::filesystem::path& path, Db& out, std::string* err) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (err) *err = "cannot open lexer database: " + pathToUtf8(path);
        return false;
    }
    std::string line;
    if (!std::getline(in, line)) {
        if (err) *err = "empty lexer database: " + pathToUtf8(path);
        return false;
    }
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line != "FCLEX1") {
        if (err) *err = "unsupported lexer database signature: " + pathToUtf8(path);
        return false;
    }

    std::vector<LexerDef> defs;
    size_t curDef = SIZE_MAX, curState = SIZE_MAX;
    size_t ruleCount = 0;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        auto f = splitChar(line, '\t');
        if (f[0] == "L" && f.size() >= 11) {
            LexerDef d;
            d.order = defs.size();
            d.id = f[1];
            d.kind = f[2];
            d.displayName = base64Decode(f[3]);
            d.aliases = splitPipeList(base64Decode(f[4]));
            d.filenames = splitPipeList(base64Decode(f[5]));
            d.mimetypes = splitPipeList(base64Decode(f[6]));
            d.rootId = f[7];
            d.langId = f[8];
            d.needle = f[9];
            try {
                d.priority = std::stoi(f[10]);
            } catch (...) {
                d.priority = 0;
            }
            auto dropEmpty = [](std::vector<std::string>& v) {
                v.erase(std::remove_if(v.begin(), v.end(), [](const std::string& s) { return s.empty(); }), v.end());
            };
            dropEmpty(d.aliases);
            dropEmpty(d.filenames);
            dropEmpty(d.mimetypes);
            defs.push_back(std::move(d));
            curDef = defs.size() - 1;
            curState = SIZE_MAX;
        } else if (f[0] == "S" && f.size() >= 2 && curDef != SIZE_MAX) {
            LexerState s;
            s.name = base64Decode(f[1]);
            defs[curDef].states.push_back(std::move(s));
            curState = defs[curDef].states.size() - 1;
        } else if (f[0] == "R" && f.size() >= 6 && curDef != SIZE_MAX && curState != SIZE_MAX) {
            LexerRule r;
            r.pattern = base64Decode(f[1]);
            try {
                r.pyFlags = static_cast<uint32_t>(std::stoul(f[2]));
            } catch (...) {
                r.pyFlags = 0;
            }
            r.actionType = f[3].empty() ? 'X' : f[3][0];
            r.actionData = base64Decode(f[4]);
            r.newState = base64Decode(f[5]);
            defs[curDef].states[curState].rules.push_back(std::move(r));
            ++ruleCount;
        }
    }
    if (defs.empty()) {
        if (err) *err = "no lexers found in database: " + pathToUtf8(path);
        return false;
    }

    // Locate the plain-text lexer (alias "text" / TextLexer); synthesize one if absent.
    size_t plainIdx = SIZE_MAX;
    for (size_t i = 0; i < defs.size() && plainIdx == SIZE_MAX; ++i) {
        for (const auto& a : defs[i].aliases) {
            if (lowerAscii(a) == "text") {
                plainIdx = i;
                break;
            }
        }
    }
    if (plainIdx == SIZE_MAX) {
        for (size_t i = 0; i < defs.size(); ++i) {
            if (defs[i].id == "TextLexer" || lowerAscii(defs[i].displayName) == "text only") {
                plainIdx = i;
                break;
            }
        }
    }
    if (plainIdx == SIZE_MAX) {
        LexerDef d;
        d.id = "TextLexer";
        d.kind = "fallback";
        d.displayName = "Text only";
        d.aliases = {"text"};
        d.filenames = {"*.txt"};
        d.order = defs.size();
        defs.push_back(std::move(d));
        plainIdx = defs.size() - 1;
    }

    out = Db{};
    out.defs = std::move(defs);
    out.plainDef = &out.defs[plainIdx];
    out.ruleCount = ruleCount;
    out.byId.reserve(out.defs.size() * 2);
    out.byAlias.reserve(out.defs.size() * 4);
    for (const auto& d : out.defs) {
        if (!d.id.empty()) {
            std::string idl = lowerAscii(d.id);
            if (!out.byId.count(idl)) out.byId[idl] = &d;
        }
        for (const auto& a : d.aliases) {
            std::string al = lowerAscii(a);
            if (al.empty()) continue;
            if (!out.byAlias.count(al)) out.byAlias[al] = &d;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Highlighter state machine (port of FeatherCode Highlighter)
// ---------------------------------------------------------------------------

struct CompiledRule {
    pcre2_code* code = nullptr;
    char action = 'X';
    std::string data;
    std::string newState;
};

struct CompiledState {
    std::vector<CompiledRule> rules;
};

struct RawTok {
    size_t start = 0;
    size_t len = 0;
    Token tok = Token::Plain;
    bool other = false;
};

using StateStack = std::vector<std::string>;

std::vector<std::string> splitPath(const std::string& path) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        size_t p = path.find('.', start);
        if (p == std::string::npos) {
            parts.push_back(path.substr(start));
            break;
        }
        parts.push_back(path.substr(start, p - start));
        start = p + 1;
    }
    return parts;
}

// Maps a Pygments token path ("Token.Keyword.Type", "Name.Tag", ...) to our 13 token kinds,
// following the FeatherCode token categories.
Token mapTokenPath(const std::string& rawPath) {
    std::string path = rawPath;
    if (path.rfind("Token.", 0) == 0) path = path.substr(6);
    if (path == "Token" || path.empty()) return Token::Plain;
    auto p = splitPath(path);
    const std::string& a = p[0];
    const std::string& b = p.size() > 1 ? p[1] : p[0];
    static const std::string kEmpty;
    const std::string& c = p.size() > 2 ? p[2] : kEmpty;

    if (a == "Text") return Token::Plain;
    if (a == "Whitespace") return Token::Plain;
    if (a == "Escape") return Token::String;
    if (a == "Error") return Token::Plain;
    if (a == "Other") return Token::Plain;
    if (a == "Comment") {
        if (b == "Preproc" || b == "Preprocessor") return Token::Preproc;
        return Token::Comment;  // Single, Multi, Special, Doc, Hashbang, ...
    }
    if (a == "Keyword") {
        if (b == "Type") return Token::Type;
        if (b == "Constant") return Token::Constant;
        return Token::Keyword;
    }
    if (a == "Operator") return Token::Operator;
    if (a == "Punctuation") return Token::Punctuation;
    if (a == "Name") {
        if (b == "Builtin") return (c == "Pseudo") ? Token::Keyword : Token::Function;
        if (b == "Function") return Token::Function;
        if (b == "Class") return Token::Type;
        if (b == "Decorator") return Token::Preproc;
        if (b == "Variable") return (c == "Magic" || c == "Global") ? Token::Constant : Token::Variable;
        if (b == "Constant") return Token::Constant;
        if (b == "Tag") return Token::Keyword;
        if (b == "Attribute") return Token::Variable;
        if (b == "Entity") return Token::Function;
        if (b == "Label") return Token::Keyword;
        if (b == "Namespace") return Token::Type;
        if (b == "Property") return Token::Variable;
        return Token::Variable;
    }
    if (a == "Literal") {
        if (b == "String") return Token::String;  // String + Doc/Escape/Interpol/Affix/Delimiter
        if (b == "Number") return Token::Number;
        return Token::Constant;  // Date, Bool, Constant, ...
    }
    if (a == "String") return Token::String;
    if (a == "Number") return Token::Number;
    if (a == "Generic") {
        if (b == "Heading" || b == "Subheading") return Token::Keyword;
        return Token::Plain;  // Strong, Emph, Deleted, Inserted, Prompt, Output, Error, ...
    }
    return Token::Plain;
}

bool isOtherPath(const std::string& path) { return path == "Other" || path == "Token.Other"; }

// ---------------------------------------------------------------------------
// EngineState: holds the database, language tables and the lazy PCRE2 cache.
// Engine itself is stateless so the public header can stay exactly as specified.
// ---------------------------------------------------------------------------

struct EngineState {
    // --- load state -------------------------------------------------------
    std::once_flag once;
    bool loadOk = false;
    std::string loadError;
    Db db;

    // --- language tables --------------------------------------------------
    std::vector<LexerInfo> languages;
    std::vector<const LexerDef*> langDefs;
    std::unordered_map<const LexerDef*, int> defIndex;
    std::unordered_map<std::string, int> byName;

    // --- lazily compiled PCRE2 rule cache ---------------------------------
    std::mutex compileMutex;
    std::unordered_map<std::string, std::unique_ptr<CompiledState>> compiledStates;
    size_t compiledRuleCount = 0;
    size_t compileFailures = 0;

    EngineState() { resetLanguageTables(); }

    ~EngineState() {
        for (auto& kv : compiledStates) {
            if (!kv.second) continue;
            for (auto& r : kv.second->rules) {
                if (r.code) pcre2_code_free(r.code);
            }
        }
    }

    void resetLanguageTables() {
        languages.clear();
        langDefs.clear();
        defIndex.clear();
        byName.clear();
        languages.push_back(LexerInfo{"text", "Plain Text", {"text"}, {"*.txt"}});
        langDefs.push_back(nullptr);
        byName["text"] = 0;
        byName["plain text"] = 0;
        byName["plaintext"] = 0;
        byName["text only"] = 0;
    }

    void buildLanguages() {
        resetLanguageTables();
        if (db.plainDef) {
            LexerInfo info;
            info.id = "text";
            info.name = "Plain Text";
            info.aliases = db.plainDef->aliases;
            bool hasText = false;
            for (const auto& a : info.aliases) {
                if (lowerAscii(a) == "text") {
                    hasText = true;
                    break;
                }
            }
            if (!hasText) info.aliases.insert(info.aliases.begin(), "text");
            info.filenames = db.plainDef->filenames;
            if (info.filenames.empty()) info.filenames.push_back("*.txt");
            languages[0] = std::move(info);
            langDefs[0] = db.plainDef;
            defIndex[db.plainDef] = 0;
        }

        std::vector<const LexerDef*> cands;
        cands.reserve(db.defs.size());
        std::unordered_set<std::string> seenName = {"plain text", "text only", "text"};
        std::unordered_set<std::string> seenId = {"text"};
        for (const auto& d : db.defs) {
            if (&d == db.plainDef) continue;
            std::string ln = lowerAscii(d.displayName);
            std::string li = lowerAscii(d.id);
            if (seenName.count(ln) || seenId.count(li)) continue;  // duplicate: first wins
            seenName.insert(ln);
            seenId.insert(li);
            cands.push_back(&d);
        }
        std::sort(cands.begin(), cands.end(), [](const LexerDef* x, const LexerDef* y) {
            std::string lx = lowerAscii(x->displayName);
            std::string ly = lowerAscii(y->displayName);
            if (lx != ly) return lx < ly;
            return x->order < y->order;
        });
        for (const LexerDef* d : cands) {
            int idx = static_cast<int>(languages.size());
            languages.push_back(LexerInfo{d->id, d->displayName, d->aliases, d->filenames});
            langDefs.push_back(d);
            defIndex[d] = idx;
            std::string ln = lowerAscii(d->displayName);
            if (!byName.count(ln)) byName[ln] = idx;
        }
        byName["text"] = 0;
        byName["plain text"] = 0;
        byName["plaintext"] = 0;
        byName["text only"] = 0;
    }

    void load() {
        std::vector<std::filesystem::path> cands = dataFileCandidates();
        std::vector<std::string> errors;
        for (const auto& p : cands) {
            std::error_code ec;
            if (!std::filesystem::exists(p, ec) || ec) continue;
            Db tmp;
            std::string err;
            if (parseDatabaseFile(p, tmp, &err)) {
                db = std::move(tmp);
                buildLanguages();
                loadOk = true;
                loadError.clear();
                return;
            }
            errors.push_back(err);
        }
        loadOk = false;
        resetLanguageTables();
        std::string msg;
        if (!errors.empty()) {
            msg = "failed to load lexer database:";
            for (const auto& e : errors) {
                msg += "\n  ";
                msg += e;
            }
        } else {
            msg = "lexer database resources/lexers.dat not found; searched:";
            for (const auto& p : cands) {
                msg += "\n  ";
                msg += pathToUtf8(p);
            }
        }
        loadError = std::move(msg);
    }

    // --- language resolution ---------------------------------------------

    int indexOf(const LexerDef* d) const {
        if (!d) return -1;
        if (d == db.plainDef) return 0;
        auto it = defIndex.find(d);
        if (it != defIndex.end()) return it->second;
        auto nt = byName.find(lowerAscii(d->displayName));
        if (nt != byName.end()) return nt->second;
        return -1;
    }

    const LexerDef* findForFilenameWithExt(std::string_view q) const {
        if (q.empty()) return nullptr;
        if (const LexerDef* d = db.findForFilename(q)) return d;
        std::string probe = "x.";
        probe.append(q);
        return db.findForFilename(probe);
    }

    int resolve(std::string_view raw) const {
        if (!loadOk) return 0;
        std::string_view s = trimSpace(raw);
        while (!s.empty() && s.front() == '.') s.remove_prefix(1);
        if (s.empty()) return -1;
        std::string q = lowerAscii(s);
        if (q == "text" || q == "plain text" || q == "plaintext" || q == "text only") return 0;

        // 1) exact id / alias (case-insensitive)
        if (const LexerDef* d = db.findById(q)) {
            int idx = indexOf(d);
            if (idx >= 0) return idx;
        }
        if (auto it = db.byAlias.find(q); it != db.byAlias.end()) {
            int idx = indexOf(it->second);
            if (idx >= 0) return idx;
        }
        // 2) filename glob / extension
        if (const LexerDef* d = findForFilenameWithExt(q)) {
            int idx = indexOf(d);
            if (idx >= 0) return idx;
        }
        // 3) display name
        auto it = byName.find(q);
        if (it != byName.end()) return it->second;
        return -1;
    }

    int resolveInterpreterName(std::string name) const {
        if (name.empty()) return -1;
        auto tryName = [&](const std::string& n) -> int {
            if (n.empty()) return -1;
            int idx = resolve(n);
            return idx > 0 ? idx : -1;  // plain text is not a useful hint
        };
        int idx = tryName(name);
        if (idx > 0) return idx;
        // "python3.11" -> "python", "php8" -> "php"
        std::string base = name;
        while (!base.empty() &&
               (std::isdigit(static_cast<unsigned char>(base.back())) || base.back() == '.' || base.back() == '-')) {
            base.pop_back();
        }
        if (base.size() >= 2 && base != name) {
            idx = tryName(base);
            if (idx > 0) return idx;
        }
        // Common shebang programs that are not lexer aliases.
        static const std::unordered_map<std::string, const char*> kPrograms = {
            {"node", "javascript"},  {"nodejs", "javascript"}, {"bun", "javascript"},   {"tsx", "typescript"},
            {"deno", "typescript"},  {"ts-node", "typescript"}, {"rscript", "r"},        {"dash", "bash"},
            {"ash", "bash"},         {"python2", "python"},     {"pypy", "python"},      {"pypy3", "python"},
            {"gawk", "awk"},         {"mawk", "awk"},           {"nawk", "awk"},         {"guile", "scheme"},
            {"sbcl", "common-lisp"}, {"clisp", "common-lisp"},  {"escript", "erlang"},   {"tclsh", "tcl"},
            {"wish", "tcl"},         {"jruby", "ruby"},         {"macruby", "ruby"},     {"php8", "php"},
            {"php7", "php"},         {"luajit", "lua"},
        };
        auto lookup = [&](const std::string& n) -> int {
            auto it = kPrograms.find(n);
            if (it == kPrograms.end()) return -1;
            return tryName(it->second);
        };
        idx = lookup(name);
        if (idx > 0) return idx;
        if (base != name) {
            idx = lookup(base);
            if (idx > 0) return idx;
        }
        return -1;
    }

    int detectFromFirstLine(std::string_view firstLine) const {
        std::string_view s = firstLine;
        if (s.empty()) return -1;
        if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF && static_cast<unsigned char>(s[1]) == 0xBB &&
            static_cast<unsigned char>(s[2]) == 0xBF) {
            s.remove_prefix(3);
        }
        size_t nl = s.find_first_of("\r\n");
        if (nl != std::string_view::npos) s = s.substr(0, nl);
        s = trimSpace(s);
        if (s.empty()) return -1;

        // 1) shebang: #!/usr/bin/env python3  /  #!/bin/bash
        if (s.size() >= 2 && s[0] == '#' && s[1] == '!') {
            auto parts = splitWs(trimSpace(s.substr(2)));
            size_t i = 0;
            if (i < parts.size()) {
                std::string prog = lowerAscii(basenameOf(parts[i]));
                if (prog == "env") {
                    ++i;
                    while (i < parts.size()) {
                        std::string_view tok = parts[i];
                        if (tok == "-S" || tok == "-i" || tok == "-0" || tok == "--") {
                            ++i;
                            continue;
                        }
                        if (tok == "-u" || tok == "-C" || tok == "-P") {
                            i += 2;
                            continue;
                        }
                        if (tok.size() > 1 && tok[0] == '-') {
                            ++i;
                            continue;
                        }
                        if (tok.find('=') != std::string_view::npos) {
                            ++i;
                            continue;
                        }
                        break;
                    }
                }
                if (i < parts.size()) {
                    std::string name = lowerAscii(basenameOf(parts[i]));
                    if (int idx = resolveInterpreterName(name); idx > 0) return idx;
                }
            }
            return -1;
        }

        // 2) #lang <language> (Racket and friends)
        if (s.rfind("#lang", 0) == 0 && s.size() > 5 && isAsciiSpace(s[5])) {
            std::string_view rest = trimSpace(s.substr(5));
            size_t sp = rest.find_first_of(" \t");
            std::string_view lang = sp == std::string_view::npos ? rest : rest.substr(0, sp);
            std::string full = lowerAscii(lang);
            if (int idx = resolveInterpreterName(full); idx > 0) return idx;
            size_t slash = full.find('/');
            if (slash != std::string::npos) {
                if (int idx = resolveInterpreterName(full.substr(0, slash)); idx > 0) return idx;
            }
        }

        // 3) Emacs mode line: -*- mode: python; -*-  or  -*- python -*-
        {
            size_t a = s.find("-*-");
            if (a != std::string_view::npos) {
                size_t b = s.find("-*-", a + 3);
                if (b != std::string_view::npos) {
                    std::string inner = lowerAscii(trimSpace(s.substr(a + 3, b - a - 3)));
                    std::vector<std::string> vals;  // explicit mode: values first
                    std::vector<std::string> bare;
                    size_t start = 0;
                    while (start <= inner.size()) {
                        size_t semi = inner.find(';', start);
                        std::string chunk =
                            inner.substr(start, semi == std::string::npos ? std::string::npos : semi - start);
                        for (std::string_view tok : splitWs(chunk)) {
                            std::string t(tok);
                            if (t.rfind("mode:", 0) == 0) {
                                vals.push_back(t.substr(5));
                            } else if (t.find(':') == std::string::npos) {
                                bare.push_back(t);
                            }
                        }
                        if (semi == std::string::npos) break;
                        start = semi + 1;
                    }
                    for (const auto& bv : bare) vals.push_back(bv);
                    for (std::string v : vals) {
                        if (v.size() >= 2 && ((v.front() == '"' && v.back() == '"') ||
                                              (v.front() == '\'' && v.back() == '\''))) {
                            v = v.substr(1, v.size() - 2);
                        }
                        while (v.size() > 5 && v.compare(v.size() - 5, 5, "-mode") == 0) v.resize(v.size() - 5);
                        if (int idx = resolveInterpreterName(v); idx > 0) return idx;
                    }
                }
            }
        }

        // 4) Vim modeline: # vim: set ft=python :  (also filetype= / syntax=)
        {
            std::string low = lowerAscii(s);
            if (low.find("ft=") != std::string::npos || low.find("filetype=") != std::string::npos ||
                low.find("syntax=") != std::string::npos) {
                static const char* const kKeys[] = {"filetype=", "syntax=", "ft="};
                for (const char* key : kKeys) {
                    size_t klen = std::strlen(key);
                    size_t p = 0;
                    while ((p = low.find(key, p)) != std::string::npos) {
                        bool okBefore =
                            (p == 0) || !(std::isalnum(static_cast<unsigned char>(low[p - 1])) || low[p - 1] == '_');
                        size_t vs = p + klen;
                        if (okBefore && vs < low.size()) {
                            size_t ve = vs;
                            while (ve < low.size() && !isAsciiSpace(low[ve]) && low[ve] != ':' && low[ve] != ';' &&
                                   low[ve] != ',') {
                                ++ve;
                            }
                            std::string val = low.substr(vs, ve - vs);
                            if (int idx = resolveInterpreterName(val); idx > 0) return idx;
                        }
                        p += klen;
                    }
                }
            }
        }
        return -1;
    }

    int resolveFile(std::string_view path, std::string_view firstLine) const {
        if (!loadOk) return 0;
        const LexerDef* byPath = nullptr;
        if (!path.empty()) byPath = db.findForFilename(path);
        if (byPath && byPath != db.plainDef) {
            int idx = indexOf(byPath);
            if (idx > 0) return idx;
        }
        if (int idx = detectFromFirstLine(firstLine); idx > 0) return idx;
        if (byPath) {
            int idx = indexOf(byPath);
            if (idx >= 0) return idx;
        }
        return 0;
    }

    // --- regex engine -----------------------------------------------------

    std::string convertPattern(const std::string& in) {
        std::string out;
        out.reserve(in.size() + 8);
        for (size_t i = 0; i < in.size(); ++i) {
            char ch = in[i];
            if (ch == '\\' && i + 1 < in.size()) {
                char n = in[i + 1];
                if (n == 'Z') {
                    out += "\\z";
                    ++i;
                    continue;
                }
                out.push_back(ch);
                out.push_back(n);
                ++i;
                continue;
            }
            out.push_back(ch);
        }
        return out;
    }

    CompiledState* compileState(const LexerDef* lexer, const std::string& stateName) {
        std::lock_guard<std::mutex> lock(compileMutex);
        std::string key = lexer->id + "\x1f" + stateName;
        auto it = compiledStates.find(key);
        if (it != compiledStates.end()) return it->second.get();
        auto holder = std::make_unique<CompiledState>();
        CompiledState* cs = holder.get();
        compiledStates.emplace(std::move(key), std::move(holder));
        const LexerState* src = nullptr;
        for (const auto& s : lexer->states) {
            if (s.name == stateName) {
                src = &s;
                break;
            }
        }
        if (!src) return cs;
        cs->rules.reserve(src->rules.size());
        for (const auto& r : src->rules) {
            uint32_t opts = PCRE2_UTF | PCRE2_UCP | PCRE2_ANCHORED;
            if (r.pyFlags & 2u) opts |= PCRE2_CASELESS;
            if (r.pyFlags & 8u) opts |= PCRE2_MULTILINE;
            if (r.pyFlags & 16u) opts |= PCRE2_DOTALL;
            if (r.pyFlags & 64u) opts |= PCRE2_EXTENDED;
            uint32_t extra = 0;
            if (r.pyFlags & 256u) {
                extra |= PCRE2_EXTRA_ASCII_BSD | PCRE2_EXTRA_ASCII_BSS | PCRE2_EXTRA_ASCII_BSW |
                         PCRE2_EXTRA_ASCII_DIGIT | PCRE2_EXTRA_ASCII_POSIX;
            }
            std::string pat = convertPattern(r.pattern);
            pcre2_compile_context* cctx = pcre2_compile_context_create(nullptr);
            if (cctx && extra) pcre2_set_compile_extra_options(cctx, extra);
            int errcode = 0;
            PCRE2_SIZE erroff = 0;
            pcre2_code* code = pcre2_compile(reinterpret_cast<PCRE2_SPTR>(pat.data()), pat.size(), opts, &errcode,
                                             &erroff, cctx);
            if (cctx) pcre2_compile_context_free(cctx);
            if (!code) {
                ++compileFailures;
                continue;
            }
            // JIT compile for speed (ignore failures, e.g. unsupported constructs).
            pcre2_jit_compile(code, PCRE2_JIT_COMPLETE);
            CompiledRule cr;
            cr.code = code;
            cr.action = r.actionType;
            cr.data = r.actionData;
            cr.newState = r.newState;
            cs->rules.push_back(std::move(cr));
            ++compiledRuleCount;
        }
        return cs;
    }

    void applyNewState(const std::string& ns, StateStack& stack) {
        if (ns.empty()) return;
        if (ns[0] == 'P' && ns.size() > 2 && ns[1] == ':') {
            int k = 0;
            try {
                k = std::stoi(ns.substr(2));
            } catch (...) {
                k = -1;
            }
            int pop = -k;
            if (pop <= 0) return;
            if (static_cast<int>(stack.size()) <= pop) {
                if (!stack.empty()) stack.resize(1);
            } else {
                stack.resize(stack.size() - static_cast<size_t>(pop));
            }
            if (stack.empty()) stack.push_back("root");
            return;
        }
        if (ns[0] == 'H') {
            if (stack.empty()) stack.push_back("root");
            stack.push_back(stack.back());
            return;
        }
        if (ns[0] == 'M' && ns.size() > 2 && ns[1] == ':') {
            std::string list = ns.substr(2);
            size_t start = 0;
            while (true) {
                size_t comma = list.find(',', start);
                std::string item = list.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
                std::string decoded = base64Decode(item);
                if (decoded == "#pop") {
                    if (stack.size() > 1) stack.pop_back();
                } else if (decoded == "#push") {
                    if (!stack.empty()) stack.push_back(stack.back());
                } else if (!decoded.empty()) {
                    stack.push_back(decoded);
                }
                if (comma == std::string::npos) break;
                start = comma + 1;
            }
            if (stack.empty()) stack.push_back("root");
        }
    }

    static std::vector<std::string> splitTopLevel(const std::string& s, char sep) {
        std::vector<std::string> out;
        int depth = 0;
        size_t start = 0;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '(') {
                ++depth;
            } else if (s[i] == ')') {
                --depth;
            } else if (s[i] == sep && depth == 0) {
                out.push_back(s.substr(start, i - start));
                start = i + 1;
            }
        }
        out.push_back(s.substr(start));
        return out;
    }

    // Parse a using spec "TARGET:stackcsv".
    static void parseUsingSpec(const std::string& spec, std::string& target, StateStack& stack) {
        size_t c = spec.find(':');
        target = c == std::string::npos ? spec : spec.substr(0, c);
        std::string st = c == std::string::npos ? "" : spec.substr(c + 1);
        stack.clear();
        if (!st.empty()) {
            size_t start = 0;
            while (true) {
                size_t k = st.find(',', start);
                stack.push_back(st.substr(start, k == std::string::npos ? std::string::npos : k - start));
                if (k == std::string::npos) break;
                start = k + 1;
            }
        }
        if (stack.empty()) stack.push_back("root");
    }

    const LexerDef* resolveTarget(const std::string& target, const LexerDef* current) const {
        if (target == "THIS" || target.empty()) return current;
        return db.findById(target);
    }

    void fillGaps(std::string_view text, std::vector<RawTok>& toks, Token fillTok = Token::Plain,
                  bool fillOther = false) {
        std::vector<RawTok> out;
        out.reserve(toks.size() + 4);
        size_t pos = 0;
        for (const auto& t : toks) {
            if (t.start < pos) continue;
            if (t.start > pos) out.push_back({pos, t.start - pos, fillTok, fillOther});
            if (t.len > 0) {
                out.push_back(t);
                pos = t.start + t.len;
            }
        }
        if (pos < text.size()) out.push_back({pos, text.size() - pos, fillTok, fillOther});
        toks.swap(out);
    }

    // bygroups items processing.
    void emitByGroups(const LexerDef* lexer, std::string_view text, const CompiledRule& rule, PCRE2_SIZE* ovec,
                      int rcPairs, size_t matchStart, std::vector<RawTok>& out, int depth) {
        (void)matchStart;
        auto items = splitTopLevel(rule.data, '|');
        for (size_t gi = 0; gi < items.size(); ++gi) {
            const std::string& item = items[gi];
            if (item.empty() || item == "s" || item == "x") continue;
            int group = static_cast<int>(gi) + 1;
            if (group >= rcPairs) continue;
            PCRE2_SIZE gs = ovec[group * 2], ge = ovec[group * 2 + 1];
            if (gs == PCRE2_UNSET || ge == PCRE2_UNSET || ge < gs) continue;
            if (item[0] == 't' && item.size() > 2 && item[1] == ':') {
                std::string path = item.substr(2);
                if (ge > gs) {
                    out.push_back({static_cast<size_t>(gs), static_cast<size_t>(ge - gs), mapTokenPath(path),
                                   isOtherPath(path)});
                }
            } else if (item[0] == 'u' && item.size() > 2 && item[1] == ':') {
                std::string target;
                StateStack st;
                parseUsingSpec(item.substr(2), target, st);
                const LexerDef* td = resolveTarget(target, lexer);
                if (ge > gs && depth < 24) {
                    std::vector<RawTok> sub;
                    std::string_view piece = text.substr(static_cast<size_t>(gs), static_cast<size_t>(ge - gs));
                    if (td) {
                        runLexer(td, piece, st, sub, depth + 1);
                    } else {
                        runFallback(piece, sub);
                    }
                    for (const auto& t : sub) {
                        out.push_back({t.start + static_cast<size_t>(gs), t.len, t.tok, t.other});
                    }
                }
            } else if (item[0] == 'b' && item.size() > 2 && item[1] == '(' && item.back() == ')') {
                // Nested bygroups: approximate by flattening to the first token type.
                std::string inner = item.substr(2, item.size() - 3);
                for (const auto& sub : splitTopLevel(inner, '|')) {
                    if (sub.size() > 2 && sub[0] == 't' && sub[1] == ':') {
                        std::string path = sub.substr(2);
                        if (ge > gs) {
                            out.push_back({static_cast<size_t>(gs), static_cast<size_t>(ge - gs), mapTokenPath(path),
                                           isOtherPath(path)});
                        }
                        break;
                    }
                }
            }
        }
    }

    void runLexer(const LexerDef* lexer, std::string_view text, StateStack& stack, std::vector<RawTok>& out,
                  int depth) {
        if (!lexer) {
            runFallback(text, out);
            return;
        }
        if (lexer->kind == "regex") {
            runRegex(lexer, text, stack, out, depth);
            return;
        }
        if (lexer->kind == "delegating") {
            runDelegating(lexer, text, out, depth);
            return;
        }
        runFallback(text, out);
    }

    void runDelegating(const LexerDef* lexer, std::string_view text, std::vector<RawTok>& out, int depth) {
        const LexerDef* root = db.findById(lexer->rootId);
        const LexerDef* lang = db.findById(lexer->langId);
        if (!root || !lang || depth > 24) {
            runFallback(text, out);
            return;
        }
        StateStack langStack;
        langStack.push_back("root");
        std::vector<RawTok> langToks;
        runLexer(lang, text, langStack, langToks, depth + 1);
        fillGaps(text, langToks, Token::Plain, true);
        // Build buffered Other text and insertions.
        struct Ins {
            size_t pos;
            RawTok tok;
        };
        std::string buffer;
        std::vector<Ins> insertions;
        for (const auto& t : langToks) {
            if (t.start + t.len > text.size()) continue;
            if (t.other) {
                buffer.append(text.data() + t.start, t.len);
            } else {
                Ins in;
                in.pos = buffer.size();
                in.tok = t;
                insertions.push_back(in);
            }
        }
        StateStack rootStack;
        rootStack.push_back("root");
        std::vector<RawTok> rootToks;
        runLexer(root, buffer, rootStack, rootToks, depth + 1);
        fillGaps(buffer, rootToks, Token::Plain, false);
        // Merge root tokens with insertions.
        struct Seg {
            Token tok;
            size_t len;
        };
        std::vector<Seg> segs;
        segs.reserve(rootToks.size() + insertions.size());
        size_t ri = 0, rootPos = 0;
        auto emitRootUntil = [&](size_t target) {
            while (ri < rootToks.size() && rootPos < target) {
                const RawTok& rt = rootToks[ri];
                if (rt.len == 0) {
                    ++ri;
                    continue;
                }
                size_t rtEnd = rt.start + rt.len;
                if (rtEnd <= rootPos) {
                    ++ri;
                    continue;
                }
                size_t takeEnd = std::min(rtEnd, target);
                if (takeEnd > rootPos) {
                    segs.push_back({rt.tok, takeEnd - rootPos});
                    rootPos = takeEnd;
                }
                if (rootPos >= rtEnd) ++ri;
            }
            if (rootPos < target) rootPos = target;
        };
        for (size_t k = 0; k < insertions.size();) {
            size_t pos = insertions[k].pos;
            emitRootUntil(pos);
            while (k < insertions.size() && insertions[k].pos == pos) {
                if (insertions[k].tok.len > 0) segs.push_back({insertions[k].tok.tok, insertions[k].tok.len});
                ++k;
            }
        }
        emitRootUntil(buffer.size());
        // Assign output positions sequentially.
        size_t pos = 0;
        for (const auto& s : segs) {
            out.push_back({pos, s.len, s.tok, false});
            pos += s.len;
        }
        if (pos < text.size()) out.push_back({pos, text.size() - pos, Token::Plain, false});
    }

    void runRegex(const LexerDef* lexer, std::string_view text, StateStack& stack, std::vector<RawTok>& out,
                  int depth) {
        if (!lexer) {
            runFallback(text, out);
            return;
        }
        if (stack.empty()) stack.push_back("root");
        pcre2_match_data* md = pcre2_match_data_create(64, nullptr);
        if (!md) return;
        size_t pos = 0;
        const size_t total = text.size();
        // Skipping per-match UTF-8 validation is only legal when the subject itself is valid UTF-8.
        const int matchFlags = isValidUtf8(text) ? PCRE2_NO_UTF_CHECK : 0;
        int zeroSteps = 0;
        while (pos < total) {
            const std::string& stateName = stack.back();
            CompiledState* cs = compileState(lexer, stateName);
            bool matched = false;
            for (const auto& rule : cs->rules) {
                if (!rule.code) continue;
                int rc = pcre2_match(rule.code, reinterpret_cast<PCRE2_SPTR>(text.data()), total, pos, matchFlags, md,
                                     nullptr);
                if (rc < 0) continue;
                PCRE2_SIZE* ovec = pcre2_get_ovector_pointer(md);
                size_t mstart = static_cast<size_t>(ovec[0]), mend = static_cast<size_t>(ovec[1]);
                if (mstart != pos) continue;  // anchored should guarantee
                int pairs = static_cast<int>(pcre2_get_ovector_count(md));
                size_t beforeSize = out.size();
                StateStack beforeStack = stack;
                if (rule.action == 'T') {
                    if (mend > mstart) {
                        out.push_back({mstart, mend - mstart, mapTokenPath(rule.data), isOtherPath(rule.data)});
                    }
                } else if (rule.action == 'G') {
                    emitByGroups(lexer, text, rule, ovec, pairs, mstart, out, depth);
                } else if (rule.action == 'U') {
                    std::string target;
                    StateStack st;
                    parseUsingSpec(rule.data, target, st);
                    const LexerDef* td = resolveTarget(target, lexer);
                    if (mend > mstart && depth < 24) {
                        std::vector<RawTok> sub;
                        std::string_view piece = text.substr(mstart, mend - mstart);
                        if (td) {
                            runLexer(td, piece, st, sub, depth + 1);
                        } else {
                            runFallback(piece, sub);
                        }
                        for (const auto& t : sub) out.push_back({t.start + mstart, t.len, t.tok, t.other});
                    }
                } else if (rule.action == 'X') {
                    if (mend > mstart) out.push_back({mstart, mend - mstart, Token::Plain, false});
                }
                // ('N' and unknown actions emit no token but still apply the state change.)
                applyNewState(rule.newState, stack);
                if (stack.empty()) stack.push_back("root");
                // Guard against zero-width loops without progress.
                bool stuck = (mend == mstart && out.size() == beforeSize && stack == beforeStack);
                if (stuck) {
                    if (++zeroSteps > 8) {
                        if (pos < total) {
                            size_t len = static_cast<size_t>(utf8SeqLen(static_cast<unsigned char>(text[pos])));
                            if (len > total - pos) len = total - pos;
                            if (len < 1) len = 1;
                            out.push_back({pos, len, Token::Plain, false});
                            pos += len;
                        }
                        zeroSteps = 0;
                    } else {
                        pos = mend;
                    }
                } else {
                    zeroSteps = 0;
                    pos = mend;
                }
                matched = true;
                break;
            }
            if (!matched) {
                // Like Pygments: an unmatched character yields an Error (plain) token; the state stack is kept.
                size_t len = static_cast<size_t>(utf8SeqLen(static_cast<unsigned char>(text[pos])));
                if (len > total - pos) len = total - pos;
                if (len < 1) len = 1;
                out.push_back({pos, len, Token::Plain, false});
                pos += len;
                zeroSteps = 0;
            }
        }
        pcre2_match_data_free(md);
    }

    // Generic fallback highlighter: comments, strings, numbers, YAML keys.
    void runFallback(std::string_view text, std::vector<RawTok>& out) {
        size_t i = 0, n = text.size();
        auto push = [&](size_t s, size_t e, Token tok) {
            if (e > s) out.push_back({s, e - s, tok, false});
        };
        // YAML-like key prefix: optional spaces, optional "- ", key, ':'
        {
            size_t p = 0;
            while (p < n && (text[p] == ' ' || text[p] == '\t')) ++p;
            size_t q = p;
            if (q + 1 < n && text[q] == '-' && text[q + 1] == ' ') {
                q += 2;
                while (q < n && text[q] == ' ') ++q;
            }
            size_t ks = q;
            bool quote = (q < n && (text[q] == '"' || text[q] == '\''));
            if (quote) ++q;
            while (q < n && (std::isalnum(static_cast<unsigned char>(text[q])) || text[q] == '_' || text[q] == '-' ||
                             text[q] == '.' || text[q] == '/' ||
                             static_cast<int>(static_cast<unsigned char>(text[q])) >= 0x80)) {
                ++q;
            }
            if (q > ks + (quote ? 1 : 0) && q < n && text[q] == ':' &&
                (q + 1 >= n || text[q + 1] == ' ' || text[q + 1] == '\t' || text[q + 1] == '\n' ||
                 text[q + 1] == '\r')) {
                push(ks, q, Token::Keyword);
                push(q, q + 1, Token::Punctuation);
                i = q + 1;
            }
        }
        while (i < n) {
            char c = text[i];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                size_t s = i;
                while (i < n && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n')) ++i;
                push(s, i, Token::Plain);
                continue;
            }
            if (c == '#') {
                push(i, n, Token::Comment);
                break;
            }
            if (c == '/' && i + 1 < n && text[i + 1] == '/') {
                push(i, n, Token::Comment);
                break;
            }
            if (c == '-' && i + 1 < n && text[i + 1] == '-') {
                push(i, n, Token::Comment);
                break;
            }
            if (c == '"' || c == '\'' || c == '\x60') {
                char q = c;
                size_t s = i++;
                while (i < n) {
                    if (text[i] == '\\' && i + 1 < n) {
                        i += 2;
                        continue;
                    }
                    if (text[i] == q) {
                        ++i;
                        break;
                    }
                    if (text[i] == '\n') break;
                    ++i;
                }
                push(s, i, Token::String);
                continue;
            }
            if (std::isdigit(static_cast<unsigned char>(c))) {
                size_t s = i;
                ++i;
                while (i < n &&
                       (std::isalnum(static_cast<unsigned char>(text[i])) || text[i] == '.' || text[i] == '_')) {
                    ++i;
                }
                push(s, i, Token::Number);
                continue;
            }
            if (std::isalpha(static_cast<unsigned char>(c)) || c == '_' ||
                static_cast<unsigned char>(c) >= 0x80) {
                size_t s = i;
                if (static_cast<unsigned char>(c) >= 0x80) {
                    char32_t cp = 0;
                    i += core::utf8_decode(text, i, cp);
                } else {
                    while (i < n && (std::isalnum(static_cast<unsigned char>(text[i])) || text[i] == '_')) ++i;
                }
                std::string lw = lowerAscii(text.substr(s, i - s));
                Token tok = Token::Variable;
                if (lw == "true" || lw == "false" || lw == "null" || lw == "none" || lw == "nil" || lw == "yes" ||
                    lw == "no") {
                    tok = Token::Constant;
                } else if (lw == "if" || lw == "else" || lw == "for" || lw == "while" || lw == "return" ||
                           lw == "def" || lw == "class" || lw == "end" || lw == "function" || lw == "let" ||
                           lw == "var" || lw == "const" || lw == "import" || lw == "from" || lw == "do" ||
                           lw == "then" || lw == "begin" || lw == "match" || lw == "case" || lw == "when") {
                    tok = Token::Keyword;
                }
                push(s, i, tok);
                continue;
            }
            push(i, i + 1, Token::Operator);
            ++i;
        }
    }
};

EngineState& engineState() {
    static EngineState state;
    return state;
}

}  // namespace

// ---------------------------------------------------------------------------
// Engine public API
// ---------------------------------------------------------------------------

Engine& Engine::instance() {
    static Engine engine;
    return engine;
}

bool Engine::ensure_loaded(std::string* err) {
    EngineState& st = engineState();
    std::call_once(st.once, [&st] { st.load(); });
    if (!st.loadOk) {
        if (err) *err = st.loadError;
        return false;
    }
    if (err) err->clear();
    return true;
}

bool Engine::loaded() const { return engineState().loadOk; }

const std::vector<LexerInfo>& Engine::languages() const { return engineState().languages; }

int Engine::resolve(std::string_view name_or_ext) const { return engineState().resolve(name_or_ext); }

int Engine::resolve_file(std::string_view path, std::string_view first_line) const {
    return engineState().resolveFile(path, first_line);
}

void Engine::highlight_line(int lang_index, std::string_view line, LineState& state, std::vector<Span>& out) {
    EngineState& es = engineState();
    if (lang_index <= 0 || !es.loadOk) return;
    if (static_cast<size_t>(lang_index) >= es.langDefs.size()) return;
    const LexerDef* lexer = es.langDefs[static_cast<size_t>(lang_index)];
    if (!lexer) return;

    // The API takes a line without its newline; FeatherCode's rules expect a trailing '\n'
    // (end-of-line rules, state resets), so lex content + "\n" but report offsets relative to
    // the newline-free line and never beyond its length.
    std::string_view content = line;
    if (!content.empty() && content.back() == '\n') {
        content.remove_suffix(1);
        if (!content.empty() && content.back() == '\r') content.remove_suffix(1);
    } else if (!content.empty() && content.back() == '\r') {
        content.remove_suffix(1);
    }

    std::string subject;
    subject.reserve(content.size() + 1);
    subject.append(content.data(), content.size());
    subject.push_back('\n');

    std::vector<RawTok> raw;
    raw.reserve(32);
    if (lexer->kind == "regex") {
        if (state.stack.empty()) state.stack.push_back("root");
        es.runRegex(lexer, subject, state.stack, raw, 0);
    } else if (lexer->kind == "delegating") {
        es.runDelegating(lexer, subject, raw, 0);
    } else {
        es.runFallback(subject, raw);
    }
    if (raw.empty()) return;

    std::stable_sort(raw.begin(), raw.end(), [](const RawTok& a, const RawTok& b) { return a.start < b.start; });
    const size_t limit = std::min<size_t>(content.size(), static_cast<size_t>(0xFFFFFFFFu));
    const size_t base = out.size();
    size_t lastEnd = 0;
    for (const RawTok& t : raw) {
        if (t.len == 0) continue;
        if (t.start >= limit) break;
        size_t s = t.start;
        size_t e = t.start + t.len;
        if (e > limit) e = limit;
        if (e <= s || s < lastEnd) continue;  // drop overlaps / out-of-order fragments
        lastEnd = e;
        if (t.tok == Token::Plain) continue;
        if (out.size() > base && out.back().token == t.tok && out.back().end == static_cast<uint32_t>(s)) {
            out.back().end = static_cast<uint32_t>(e);  // merge adjacent spans of one kind
        } else {
            out.push_back(Span{static_cast<uint32_t>(s), static_cast<uint32_t>(e), t.tok});
        }
    }
}

}  // namespace macabea::highlight::pyg
