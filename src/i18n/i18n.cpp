#include "i18n.h"

#include "i18n_detail.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace macabea::i18n {
namespace {

// Unicode White_Space.
bool is_unicode_whitespace(char32_t cp) {
    return cp == U' ' || (cp >= 0x09 && cp <= 0x0D) || cp == 0x85 || cp == 0xA0 || cp == 0x1680 ||
           (cp >= 0x2000 && cp <= 0x200A) || cp == 0x2028 || cp == 0x2029 || cp == 0x202F ||
           cp == 0x205F || cp == 0x3000;
}

// Decodes one UTF-8 scalar value at pos; invalid bytes are returned as-is (one byte).
char32_t decode_utf8(std::string_view s, std::size_t pos, std::size_t& len) {
    const unsigned char b0 = static_cast<unsigned char>(s[pos]);
    if (b0 < 0x80) {
        len = 1;
        return b0;
    }
    std::size_t need = 0;
    char32_t cp = 0;
    if ((b0 & 0xE0) == 0xC0) {
        need = 2;
        cp = b0 & 0x1F;
    } else if ((b0 & 0xF0) == 0xE0) {
        need = 3;
        cp = b0 & 0x0F;
    } else if ((b0 & 0xF8) == 0xF0) {
        need = 4;
        cp = b0 & 0x07;
    } else {
        len = 1;
        return b0;
    }
    if (pos + need > s.size()) {
        len = 1;
        return b0;
    }
    for (std::size_t i = 1; i < need; ++i) {
        const unsigned char bi = static_cast<unsigned char>(s[pos + i]);
        if ((bi & 0xC0) != 0x80) {
            len = 1;
            return b0;
        }
        cp = (cp << 6) | (bi & 0x3F);
    }
    len = need;
    return cp;
}

std::size_t previous_char_start(std::string_view s, std::size_t begin, std::size_t pos) {
    std::size_t start = pos - 1;
    while (start > begin && (static_cast<unsigned char>(s[start]) & 0xC0) == 0x80) {
        --start;
    }
    return start;
}

std::string_view trim_unicode_whitespace(std::string_view s) {
    std::size_t begin = 0;
    while (begin < s.size()) {
        std::size_t len = 0;
        const char32_t cp = decode_utf8(s, begin, len);
        if (!is_unicode_whitespace(cp)) break;
        begin += len;
    }
    std::size_t end = s.size();
    while (end > begin) {
        const std::size_t start = previous_char_start(s, begin, end);
        std::size_t len = 0;
        const char32_t cp = decode_utf8(s, start, len);
        if (start + len != end || !is_unicode_whitespace(cp)) break;
        end = start;
    }
    return s.substr(begin, end - begin);
}

// Lowercase only ASCII letters.
std::string ascii_lowercase(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        out.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
    }
    return out;
}

}  // namespace

std::optional<Lang> lang_from_code(std::string_view code) {
    const std::string lowered = ascii_lowercase(trim_unicode_whitespace(code));
    if (lowered == "en" || lowered == "english") return Lang::En;
    if (lowered == "es" || lowered == "spanish" || lowered == "español") return Lang::Es;
    if (lowered == "pt" || lowered == "portuguese" || lowered == "português") return Lang::Pt;
    if (lowered == "it" || lowered == "italian" || lowered == "italiano") return Lang::It;
    if (lowered == "fr" || lowered == "french" || lowered == "français") return Lang::Fr;
    if (lowered == "de" || lowered == "german" || lowered == "deutsch") return Lang::De;
    if (lowered == "ru" || lowered == "russian" || lowered == "русский") return Lang::Ru;
    if (lowered == "zh" || lowered == "chinese" || lowered == "中文") return Lang::Zh;
    return std::nullopt;
}

const char* lang_code(Lang lang) {
    switch (lang) {
        case Lang::En: return "en";
        case Lang::Es: return "es";
        case Lang::Pt: return "pt";
        case Lang::It: return "it";
        case Lang::Fr: return "fr";
        case Lang::De: return "de";
        case Lang::Ru: return "ru";
        case Lang::Zh: return "zh";
    }
    return "";
}

const char* lang_english_name(Lang lang) {
    switch (lang) {
        case Lang::En: return "English";
        case Lang::Es: return "Spanish";
        case Lang::Pt: return "Portuguese";
        case Lang::It: return "Italian";
        case Lang::Fr: return "French";
        case Lang::De: return "German";
        case Lang::Ru: return "Russian";
        case Lang::Zh: return "Chinese";
    }
    return "";
}

const char* lang_native_name(Lang lang) {
    switch (lang) {
        case Lang::En: return "English";
        case Lang::Es: return "Español";
        case Lang::Pt: return "Português";
        case Lang::It: return "Italiano";
        case Lang::Fr: return "Français";
        case Lang::De: return "Deutsch";
        case Lang::Ru: return "Русский";
        case Lang::Zh: return "中文";
    }
    return "";
}

const char* thousands_sep(Lang lang) {
    switch (lang) {
        case Lang::De: return "\xC2\xA0";      // U+00A0 NO-BREAK SPACE
        case Lang::Fr:
        case Lang::Ru: return "\xE2\x80\xAF";  // U+202F NARROW NO-BREAK SPACE
        default: return ",";
    }
}

const char* t(Lang lang, Msg msg) {
    switch (lang) {
        case Lang::En: return detail::text_en(msg);
        case Lang::Es: return detail::text_es(msg);
        case Lang::Pt: return detail::text_pt(msg);
        case Lang::It: return detail::text_it(msg);
        case Lang::Fr: return detail::text_fr(msg);
        case Lang::De: return detail::text_de(msg);
        case Lang::Ru: return detail::text_ru(msg);
        case Lang::Zh: return detail::text_zh(msg);
    }
    return "";
}

std::string tf(Lang lang, Msg msg, const std::vector<std::string>& args) {
    return detail::format_template(t(lang, msg), args);
}

std::size_t param_count(Msg msg) {
    switch (msg) {
        case Msg::Matches:
        case Msg::Replaced:
        case Msg::SaveChanges:
        case Msg::ConfigBroken:
        case Msg::CannotLoadImage:
        case Msg::FormulaError:
        case Msg::UnknownFont:
        case Msg::Words:
        case Msg::Chars:
        case Msg::Version:
        case Msg::ChangedOnDisk:
        case Msg::Reloaded:
            return 1;
        case Msg::LnCol:
        case Msg::CannotOpen:
        case Msg::CannotSave:
        case Msg::TableSize:
            return 2;
        default:
            return 0;
    }
}

std::string group_number(Lang lang, std::uint64_t n) {
    const std::string digits = std::to_string(n);
    const char* sep = thousands_sep(lang);
    const std::size_t sep_len = std::strlen(sep);
    std::string out;
    out.reserve(digits.size() + digits.size() / 3 * sep_len);
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) out.append(sep, sep_len);
        out.push_back(digits[i]);
    }
    return out;
}

namespace detail {
namespace {

// An optional '+', then one or more ASCII digits, nothing else; values
// that overflow size_t fail.
std::optional<std::size_t> parse_usize(std::string_view text) {
    if (text.empty()) return std::nullopt;
    std::size_t i = 0;
    if (text[0] == '+') i = 1;
    if (i >= text.size()) return std::nullopt;
    constexpr std::size_t kMax = static_cast<std::size_t>(-1);
    std::size_t value = 0;
    for (; i < text.size(); ++i) {
        const char c = text[i];
        if (c < '0' || c > '9') return std::nullopt;
        const std::size_t digit = static_cast<std::size_t>(c - '0');
        if (value > (kMax - digit) / 10) return std::nullopt;
        value = value * 10 + digit;
    }
    return value;
}

}  // namespace

std::string format_template(std::string_view template_text, const std::vector<std::string>& args) {
    if (args.empty()) return std::string(template_text);
    std::string out;
    out.reserve(template_text.size());
    std::string_view rest = template_text;
    while (true) {
        const std::size_t open = rest.find('{');
        if (open == std::string_view::npos) break;
        const std::size_t close_rel = rest.substr(open).find('}');
        if (close_rel == std::string_view::npos) break;
        const std::size_t close = open + close_rel;
        const std::optional<std::size_t> index = parse_usize(rest.substr(open + 1, close - open - 1));
        if (index.has_value() && *index < args.size()) {
            out.append(rest.substr(0, open));
            out.append(args[*index]);
        } else {
            out.append(rest.substr(0, close + 1));
        }
        rest.remove_prefix(close + 1);
    }
    out.append(rest);
    return out;
}

}  // namespace detail
}  // namespace macabea::i18n
