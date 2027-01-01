#include "i18n/i18n.h"
#include "i18n/i18n_detail.h"

#include "test_util.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using macabea::i18n::ALL_LANGS;
using macabea::i18n::ALL_MSGS;
using macabea::i18n::Lang;
using macabea::i18n::MSG_COUNT;
using macabea::i18n::Msg;

std::string msg_text(Lang lang, Msg msg) {
    const char* raw = macabea::i18n::t(lang, msg);
    return raw != nullptr ? std::string(raw) : std::string();
}

std::string cstr(const char* s) {
    return s != nullptr ? std::string(s) : std::string();
}

bool has_non_space(const std::string& s) {
    for (const unsigned char c : s) {
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\v' && c != '\f') return true;
    }
    return false;
}

std::string replace_all(std::string s, const std::string& from, const std::string& to) {
    std::size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

// Every brace pair must be an in-range decimal placeholder and no brace may be unmatched.
bool brace_structure_ok(const std::string& text, std::size_t want) {
    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] == '}') return false;
        if (text[i] != '{') {
            ++i;
            continue;
        }
        const std::size_t close = text.find('}', i + 1);
        if (close == std::string::npos) return false;
        const std::string inner = text.substr(i + 1, close - i - 1);
        if (inner.empty()) return false;
        std::size_t index = 0;
        for (const char c : inner) {
            if (c < '0' || c > '9') return false;
            const std::size_t digit = static_cast<std::size_t>(c - '0');
            if (index > (static_cast<std::size_t>(-1) - digit) / 10) return false;
            index = index * 10 + digit;
        }
        if (index >= want) return false;
        i = close + 1;
    }
    return true;
}

// Message table completeness and consistency.
void all_tables_are_complete_and_consistent() {
    T_EQ(MSG_COUNT, static_cast<std::size_t>(194));
    T_CHECK(ALL_MSGS[0] == Msg::MenuFile);
    T_CHECK(ALL_MSGS[MSG_COUNT - 1] == Msg::Version);
    for (std::size_t i = 0; i < MSG_COUNT; ++i) {
        for (std::size_t j = i + 1; j < MSG_COUNT; ++j) {
            T_CHECK(ALL_MSGS[i] != ALL_MSGS[j]);
        }
    }
    for (const Lang lang : ALL_LANGS) {
        for (const Msg msg : ALL_MSGS) {
            const char* raw = macabea::i18n::t(lang, msg);
            T_CHECK(raw != nullptr);
            if (raw == nullptr) continue;
            const std::string text(raw);
            T_CHECK(has_non_space(text));
            const std::size_t want = macabea::i18n::param_count(msg);
            for (std::size_t i = 0; i < want; ++i) {
                T_CHECK(text.find("{" + std::to_string(i) + "}") != std::string::npos);
            }
            if (want == 0) {
                T_CHECK(text.find('{') == std::string::npos);
                T_CHECK(text.find('}') == std::string::npos);
            } else {
                T_CHECK(brace_structure_ok(text, want));
            }
        }
    }
}

// Template formatting, plus the tf() edges exercised via
// detail::format_template.
void formatting_fills_parameters() {
    using macabea::i18n::tf;

    T_EQ(tf(Lang::En, Msg::Words, {"12"}), replace_all(msg_text(Lang::En, Msg::Words), "{0}", "12"));
    T_EQ(tf(Lang::En, Msg::LnCol, {"3", "7"}),
         replace_all(replace_all(msg_text(Lang::En, Msg::LnCol), "{0}", "3"), "{1}", "7"));
    T_EQ(tf(Lang::En, Msg::Save, {}), std::string("Save"));
    T_EQ(tf(Lang::En, Msg::LnCol, {"only one"}), replace_all(msg_text(Lang::En, Msg::LnCol), "{0}", "only one"));

    // Extra arguments are ignored; a missing argument leaves the placeholder raw.
    T_EQ(tf(Lang::En, Msg::LnCol, {"1", "2", "3"}), std::string("Ln 1, Col 2"));
    T_EQ(tf(Lang::En, Msg::LnCol, {"only one"}), std::string("Ln only one, Col {1}"));
    T_EQ(tf(Lang::En, Msg::Save, {"ignored"}), std::string("Save"));
    T_EQ(tf(Lang::En, Msg::CannotOpen, {"a.txt", "denied"}), std::string("Could not open a.txt:\ndenied"));
    T_EQ(tf(Lang::En, Msg::CannotOpen, {"a.txt", "denied"}),
         std::string("Could not open a.txt:") + "\n" + "denied");
    T_EQ(tf(Lang::Fr, Msg::Words, {"12"}), std::string("Mots\u00a0: 12"));
    T_EQ(tf(Lang::De, Msg::Words, {"12"}), std::string("Wörter: 12"));
    T_EQ(tf(Lang::Zh, Msg::LnCol, {"3", "7"}), std::string("行 3，列 7"));

    // Every message: empty args returns the template verbatim; filled output
    // contains every argument and no placeholder braces remain.
    for (const Lang lang : ALL_LANGS) {
        for (const Msg msg : ALL_MSGS) {
            const std::string template_text = msg_text(lang, msg);
            T_EQ(tf(lang, msg, std::vector<std::string>{}), template_text);
            const std::size_t want = macabea::i18n::param_count(msg);
            if (want == 0) continue;
            std::vector<std::string> args;
            for (std::size_t i = 0; i < want; ++i) args.push_back("<arg" + std::to_string(i) + ">");
            const std::string filled = tf(lang, msg, args);
            T_CHECK(filled.find('{') == std::string::npos);
            T_CHECK(filled.find('}') == std::string::npos);
            std::string expected = template_text;
            for (std::size_t i = 0; i < want; ++i) {
                T_CHECK(filled.find(args[i]) != std::string::npos);
                expected = replace_all(expected, "{" + std::to_string(i) + "}", args[i]);
            }
            T_EQ(filled, expected);
        }
    }

    // Direct tests of the placeholder algorithm behind tf().
    const auto fmt = [](std::string_view tmpl, const std::vector<std::string>& args) {
        return macabea::i18n::detail::format_template(tmpl, args);
    };
    // Empty args: template returned verbatim, braces intact.
    T_EQ(fmt("{0} {1}", {}), std::string("{0} {1}"));
    // Repeated placeholders are filled every time.
    T_EQ(fmt("{0} and {0} and {1}", {"A", "B"}), std::string("A and A and B"));
    T_EQ(fmt("{0}{0}{0}", {"x"}), std::string("xxx"));
    // Out-of-range index stays raw, later placeholders still fill.
    T_EQ(fmt("{2} {0}", {"A"}), std::string("{2} A"));
    T_EQ(fmt("{10}", {"A"}), std::string("{10}"));
    // Invalid indices stay raw with their braces.
    T_EQ(fmt("{x} {0}", {"A"}), std::string("{x} A"));
    T_EQ(fmt("{}", {"A"}), std::string("{}"));
    T_EQ(fmt("{ 0 }", {"A"}), std::string("{ 0 }"));
    T_EQ(fmt("{-1}", {"A"}), std::string("{-1}"));
    T_EQ(fmt("{0x1}", {"A"}), std::string("{0x1}"));
    T_EQ(fmt("{+}", {"A"}), std::string("{+}"));
    T_EQ(fmt("{1x}", {"A", "B"}), std::string("{1x}"));
    T_EQ(fmt("{18446744073709551616}", {"A"}), std::string("{18446744073709551616}"));
    // Parsing an index accepts a leading '+' and leading zeros.
    T_EQ(fmt("{+1} {01} {+0}", {"A", "B"}), std::string("B B A"));
    // No closing brace: the whole rest is appended unchanged.
    T_EQ(fmt("tail {0", {"A"}), std::string("tail {0"));
    T_EQ(fmt("a {0 b {1} c", {"A", "B"}), std::string("a {0 b {1} c"));
    // A closing brace without an opening brace is literal text.
    T_EQ(fmt("}", {"A"}), std::string("}"));
    T_EQ(fmt("a } b {0}", {"A"}), std::string("a } b A"));
    // Replacement text is not rescanned for placeholders.
    T_EQ(fmt("{0} {1}", {"{1}", "X"}), std::string("{1} X"));
    // Consecutive placeholders.
    T_EQ(fmt("{0}{1}{2}", {"a", "b"}), std::string("ab{2}"));
    // Ordinary text without braces.
    T_EQ(fmt("no braces", {"A"}), std::string("no braces"));
}

// Number grouping.
void numbers_are_grouped() {
    using macabea::i18n::group_number;
    using macabea::i18n::thousands_sep;

    T_EQ(group_number(Lang::En, 0), std::string("0"));
    T_EQ(group_number(Lang::En, 1234), std::string("1,234"));
    T_EQ(group_number(Lang::En, 1234567), std::string("1,234,567"));
    T_EQ(group_number(Lang::De, 1234), std::string("1\u00a0234"));
    T_EQ(group_number(Lang::En, 123), std::string("123"));
    T_EQ(group_number(Lang::En, 999), std::string("999"));
    T_EQ(group_number(Lang::En, 1000), std::string("1,000"));
    T_EQ(group_number(Lang::En, 999999), std::string("999,999"));
    T_EQ(group_number(Lang::En, 1234567890), std::string("1,234,567,890"));
    T_EQ(group_number(Lang::De, 1234567), std::string("1\u00a0234\u00a0567"));
    T_EQ(group_number(Lang::Fr, 1234), std::string("1\u202f234"));
    T_EQ(group_number(Lang::Fr, 1234567), std::string("1\u202f234\u202f567"));
    T_EQ(group_number(Lang::Ru, 1234567), std::string("1\u202f234\u202f567"));
    T_EQ(group_number(Lang::Es, 1234567), std::string("1,234,567"));
    T_EQ(group_number(Lang::Pt, 1234567), std::string("1,234,567"));
    T_EQ(group_number(Lang::It, 1234567), std::string("1,234,567"));
    T_EQ(group_number(Lang::Zh, 1234567), std::string("1,234,567"));
    T_EQ(group_number(Lang::En, UINT64_MAX), std::string("18,446,744,073,709,551,615"));
    T_EQ(group_number(Lang::De, UINT64_MAX), std::string("18\u00a0446\u00a0744\u00a0073\u00a0709\u00a0551\u00a0615"));
    T_EQ(group_number(Lang::Fr, UINT64_MAX), std::string("18\u202f446\u202f744\u202f073\u202f709\u202f551\u202f615"));
    // Separators are exactly the expected UTF-8 byte sequences.
    T_EQ(cstr(thousands_sep(Lang::De)), std::string("\xC2\xA0"));
    T_EQ(cstr(thousands_sep(Lang::Fr)), std::string("\xE2\x80\xAF"));
    T_EQ(cstr(thousands_sep(Lang::Ru)), std::string("\xE2\x80\xAF"));
}

// Language codes round-trip.
void language_codes_round_trip() {
    using macabea::i18n::lang_code;
    using macabea::i18n::lang_from_code;

    for (const Lang lang : ALL_LANGS) {
        T_EQ(lang_from_code(lang_code(lang)), std::optional<Lang>(lang));
    }
    T_EQ(lang_from_code(" ZH "), std::optional<Lang>(Lang::Zh));
    T_EQ(lang_from_code("kl"), std::optional<Lang>());

    T_EQ(lang_from_code(""), std::optional<Lang>());
    T_EQ(lang_from_code("   \t\n"), std::optional<Lang>());
    T_EQ(lang_from_code("en-US"), std::optional<Lang>());
    T_EQ(lang_from_code("english1"), std::optional<Lang>());
    T_EQ(lang_from_code(" fr "), std::optional<Lang>(Lang::Fr));
    T_EQ(lang_from_code("\tFR\n"), std::optional<Lang>(Lang::Fr));
    T_EQ(lang_from_code("\u00a0zh\u00a0"), std::optional<Lang>(Lang::Zh));
    T_EQ(lang_from_code("\u202fru\u202f"), std::optional<Lang>(Lang::Ru));

    // Aliases from Lang::from_code.
    T_EQ(lang_from_code("en"), std::optional<Lang>(Lang::En));
    T_EQ(lang_from_code("english"), std::optional<Lang>(Lang::En));
    T_EQ(lang_from_code("English"), std::optional<Lang>(Lang::En));
    T_EQ(lang_from_code("es"), std::optional<Lang>(Lang::Es));
    T_EQ(lang_from_code("spanish"), std::optional<Lang>(Lang::Es));
    T_EQ(lang_from_code("español"), std::optional<Lang>(Lang::Es));
    T_EQ(lang_from_code("pt"), std::optional<Lang>(Lang::Pt));
    T_EQ(lang_from_code("portuguese"), std::optional<Lang>(Lang::Pt));
    T_EQ(lang_from_code("português"), std::optional<Lang>(Lang::Pt));
    T_EQ(lang_from_code("it"), std::optional<Lang>(Lang::It));
    T_EQ(lang_from_code("italian"), std::optional<Lang>(Lang::It));
    T_EQ(lang_from_code("italiano"), std::optional<Lang>(Lang::It));
    T_EQ(lang_from_code("fr"), std::optional<Lang>(Lang::Fr));
    T_EQ(lang_from_code("french"), std::optional<Lang>(Lang::Fr));
    T_EQ(lang_from_code("français"), std::optional<Lang>(Lang::Fr));
    T_EQ(lang_from_code("de"), std::optional<Lang>(Lang::De));
    T_EQ(lang_from_code("german"), std::optional<Lang>(Lang::De));
    T_EQ(lang_from_code("deutsch"), std::optional<Lang>(Lang::De));
    T_EQ(lang_from_code("ru"), std::optional<Lang>(Lang::Ru));
    T_EQ(lang_from_code("russian"), std::optional<Lang>(Lang::Ru));
    T_EQ(lang_from_code("русский"), std::optional<Lang>(Lang::Ru));
    T_EQ(lang_from_code("zh"), std::optional<Lang>(Lang::Zh));
    T_EQ(lang_from_code("chinese"), std::optional<Lang>(Lang::Zh));
    T_EQ(lang_from_code("中文"), std::optional<Lang>(Lang::Zh));

    // Only ASCII letters are case-folded; non-ASCII capitals are not folded.
    T_EQ(lang_from_code("ESPAÑOL"), std::optional<Lang>());
    T_EQ(lang_from_code("PORTUGUÊS"), std::optional<Lang>());
    T_EQ(lang_from_code("РУССКИЙ"), std::optional<Lang>());
}

void parameter_counts_match_table() {
    const std::vector<std::pair<Msg, std::size_t>> expected = {
        {Msg::Matches, 1},        {Msg::Replaced, 1},     {Msg::SaveChanges, 1},
        {Msg::ConfigBroken, 1},   {Msg::CannotLoadImage, 1}, {Msg::FormulaError, 1},
        {Msg::UnknownFont, 1},    {Msg::Words, 1},        {Msg::Chars, 1},
        {Msg::Version, 1},        {Msg::ChangedOnDisk, 1}, {Msg::Reloaded, 1},
        {Msg::LnCol, 2},          {Msg::CannotOpen, 2},   {Msg::CannotSave, 2},
        {Msg::TableSize, 2},
    };
    std::size_t ones = 0;
    std::size_t twos = 0;
    std::size_t zeros = 0;
    for (const Msg msg : ALL_MSGS) {
        const std::size_t got = macabea::i18n::param_count(msg);
        T_CHECK(got <= 2);
        if (got == 1) ++ones;
        if (got == 2) ++twos;
        if (got == 0) ++zeros;
        bool listed = false;
        for (const auto& [m, n] : expected) {
            if (m == msg) {
                listed = true;
                T_EQ(got, n);
            }
        }
        if (!listed) T_EQ(got, static_cast<std::size_t>(0));
    }
    T_EQ(ones, static_cast<std::size_t>(12));
    T_EQ(twos, static_cast<std::size_t>(4));
    T_EQ(zeros, static_cast<std::size_t>(178));
    T_EQ(ones + twos + zeros, MSG_COUNT);
}

void language_metadata_matches_table() {
    using macabea::i18n::lang_code;
    using macabea::i18n::lang_english_name;
    using macabea::i18n::lang_native_name;
    using macabea::i18n::thousands_sep;

    struct Meta {
        Lang lang;
        const char* code;
        const char* english;
        const char* native;
        const char* sep;
    };
    const Meta meta[] = {
        {Lang::En, "en", "English", "English", ","},
        {Lang::Es, "es", "Spanish", "Español", ","},
        {Lang::Pt, "pt", "Portuguese", "Português", ","},
        {Lang::It, "it", "Italian", "Italiano", ","},
        {Lang::Fr, "fr", "French", "Français", "\xE2\x80\xAF"},
        {Lang::De, "de", "German", "Deutsch", "\xC2\xA0"},
        {Lang::Ru, "ru", "Russian", "Русский", "\xE2\x80\xAF"},
        {Lang::Zh, "zh", "Chinese", "中文", ","},
    };
    T_EQ(sizeof(meta) / sizeof(meta[0]), static_cast<std::size_t>(8));
    for (std::size_t i = 0; i < 8; ++i) {
        T_CHECK(meta[i].lang == ALL_LANGS[i]);
        T_EQ(cstr(lang_code(meta[i].lang)), std::string(meta[i].code));
        T_EQ(cstr(lang_english_name(meta[i].lang)), std::string(meta[i].english));
        T_EQ(cstr(lang_native_name(meta[i].lang)), std::string(meta[i].native));
        T_EQ(cstr(thousands_sep(meta[i].lang)), std::string(meta[i].sep));
    }
}

// Anchors sampled from the language tables (exact UTF-8, including
// ellipses, curly quotes, guillemets, NBSP and line breaks).
void key_translation_anchors() {
    T_EQ(msg_text(Lang::En, Msg::MenuFile), std::string("File"));
    T_EQ(msg_text(Lang::En, Msg::Save), std::string("Save"));
    T_EQ(msg_text(Lang::En, Msg::Open), std::string("Open…"));
    T_EQ(msg_text(Lang::En, Msg::Words), std::string("Words: {0}"));
    T_EQ(msg_text(Lang::En, Msg::LnCol), std::string("Ln {0}, Col {1}"));
    T_EQ(msg_text(Lang::En, Msg::CannotOpen), std::string("Could not open {0}:\n{1}"));
    T_EQ(msg_text(Lang::En, Msg::ConfigBroken),
         std::string("The configuration file has errors and was set aside as {0}. Default settings are in use."));
    T_EQ(msg_text(Lang::En, Msg::UnknownFont),
         std::string("Font “{0}” was not found; the default is used."));
    T_EQ(msg_text(Lang::En, Msg::About), std::string("About Macabéa"));
    T_EQ(msg_text(Lang::En, Msg::AboutText),
         std::string("A what-you-see-is-what-you-get editor for Markdown, reStructuredText, Scribble and AsciiDoc with typeset mathematics."));
    T_EQ(msg_text(Lang::En, Msg::RecoveredTo), std::string("What was not saved was copied to:"));
    T_EQ(msg_text(Lang::En, Msg::Saving), std::string("Saving…"));
    T_EQ(msg_text(Lang::En, Msg::NoMatches), std::string("No matches"));

    T_EQ(msg_text(Lang::Es, Msg::MenuFile), std::string("Archivo"));
    T_EQ(msg_text(Lang::Es, Msg::Save), std::string("Guardar"));
    T_EQ(msg_text(Lang::Es, Msg::Words), std::string("Palabras: {0}"));
    T_EQ(msg_text(Lang::Es, Msg::LnCol), std::string("Línea {0}, columna {1}"));
    T_EQ(msg_text(Lang::Es, Msg::CannotOpen), std::string("No se pudo abrir {0}:\n{1}"));
    T_EQ(msg_text(Lang::Es, Msg::UnknownFont),
         std::string("No se encontró la fuente «{0}»; se usa la predeterminada."));
    T_EQ(msg_text(Lang::Es, Msg::About), std::string("Acerca de Macabéa"));
    T_EQ(msg_text(Lang::Es, Msg::RecoveredTo), std::string("Lo que no se había guardado se copió a:"));

    T_EQ(msg_text(Lang::Pt, Msg::MenuFile), std::string("Arquivo"));
    T_EQ(msg_text(Lang::Pt, Msg::Save), std::string("Guardar"));
    T_EQ(msg_text(Lang::Pt, Msg::Words), std::string("Palavras: {0}"));
    T_EQ(msg_text(Lang::Pt, Msg::LnCol), std::string("Lin {0}, Col {1}"));
    T_EQ(msg_text(Lang::Pt, Msg::CannotOpen), std::string("Não foi possível abrir {0}:\n{1}"));
    T_EQ(msg_text(Lang::Pt, Msg::UnknownFont),
         std::string("A fonte “{0}” não foi encontrada; é usada a predefinida."));
    T_EQ(msg_text(Lang::Pt, Msg::About), std::string("Acerca de Macabéa"));
    T_EQ(msg_text(Lang::Pt, Msg::Saving), std::string("A guardar…"));
    T_EQ(msg_text(Lang::Pt, Msg::RecoveredTo), std::string("O que não estava guardado foi copiado para:"));

    T_EQ(msg_text(Lang::It, Msg::MenuFile), std::string("File"));
    T_EQ(msg_text(Lang::It, Msg::Save), std::string("Salva"));
    T_EQ(msg_text(Lang::It, Msg::Words), std::string("Parole: {0}"));
    T_EQ(msg_text(Lang::It, Msg::LnCol), std::string("Riga {0}, Colonna {1}"));
    T_EQ(msg_text(Lang::It, Msg::ConfigBroken),
         std::string("Il file di configurazione contiene errori ed è stato messo da parte come {0}. Vengono usate le impostazioni predefinite."));
    T_EQ(msg_text(Lang::It, Msg::UnknownFont),
         std::string("Il carattere “{0}” non è stato trovato; viene usato quello predefinito."));
    T_EQ(msg_text(Lang::It, Msg::About), std::string("Informazioni su Macabéa"));
    T_EQ(msg_text(Lang::It, Msg::Saving), std::string("Salvataggio…"));
    T_EQ(msg_text(Lang::It, Msg::RecoveredTo), std::string("Ciò che non era salvato è stato copiato in:"));

    T_EQ(msg_text(Lang::Fr, Msg::MenuFile), std::string("Fichier"));
    T_EQ(msg_text(Lang::Fr, Msg::Save), std::string("Enregistrer"));
    T_EQ(msg_text(Lang::Fr, Msg::Words), std::string("Mots\u00a0: {0}"));
    T_EQ(msg_text(Lang::Fr, Msg::Matches), std::string("Occurrences\u00a0: {0}"));
    T_EQ(msg_text(Lang::Fr, Msg::LnCol), std::string("Ligne {0}, col. {1}"));
    T_EQ(msg_text(Lang::Fr, Msg::CannotOpen), std::string("Impossible d'ouvrir {0}\u00a0:\n{1}"));
    T_EQ(msg_text(Lang::Fr, Msg::UnknownFont),
         std::string("La police «\u00a0{0}\u00a0» est introuvable\u00a0; la police par défaut est utilisée."));
    T_EQ(msg_text(Lang::Fr, Msg::About), std::string("À propos de Macabéa"));
    T_EQ(msg_text(Lang::Fr, Msg::AboutText),
         std::string("Un éditeur WYSIWYG pour Markdown, reStructuredText, Scribble et AsciiDoc, avec composition des mathématiques."));
    T_EQ(msg_text(Lang::Fr, Msg::RecoveredTo),
         std::string("Ce qui n’était pas enregistré a été copié dans\u00a0:"));

    T_EQ(msg_text(Lang::De, Msg::MenuFile), std::string("Datei"));
    T_EQ(msg_text(Lang::De, Msg::Save), std::string("Speichern"));
    T_EQ(msg_text(Lang::De, Msg::Words), std::string("Wörter: {0}"));
    T_EQ(msg_text(Lang::De, Msg::LnCol), std::string("Z. {0}, Sp. {1}"));
    T_EQ(msg_text(Lang::De, Msg::CannotOpen), std::string("{0} konnte nicht geöffnet werden:\n{1}"));
    T_EQ(msg_text(Lang::De, Msg::UnknownFont),
         std::string("Die Schriftart „{0}“ wurde nicht gefunden; der Standard wird verwendet."));
    T_EQ(msg_text(Lang::De, Msg::About), std::string("Über Macabéa"));
    T_EQ(msg_text(Lang::De, Msg::Saving), std::string("Speichern…"));
    T_EQ(msg_text(Lang::De, Msg::RecoveredTo), std::string("Was nicht gespeichert war, wurde kopiert nach:"));

    T_EQ(msg_text(Lang::Ru, Msg::MenuFile), std::string("Файл"));
    T_EQ(msg_text(Lang::Ru, Msg::Save), std::string("Сохранить"));
    T_EQ(msg_text(Lang::Ru, Msg::Words), std::string("Слов: {0}"));
    T_EQ(msg_text(Lang::Ru, Msg::LnCol), std::string("Строка {0}, столбец {1}"));
    T_EQ(msg_text(Lang::Ru, Msg::CannotOpen), std::string("Не удалось открыть {0}:\n{1}"));
    T_EQ(msg_text(Lang::Ru, Msg::UnknownFont),
         std::string("Шрифт «{0}» не найден; используется шрифт по умолчанию."));
    T_EQ(msg_text(Lang::Ru, Msg::About), std::string("О программе Macabéa"));
    T_EQ(msg_text(Lang::Ru, Msg::Saving), std::string("Сохранение…"));
    T_EQ(msg_text(Lang::Ru, Msg::RecoveredTo), std::string("Несохранённое скопировано в:"));

    T_EQ(msg_text(Lang::Zh, Msg::MenuFile), std::string("文件"));
    T_EQ(msg_text(Lang::Zh, Msg::Save), std::string("保存"));
    T_EQ(msg_text(Lang::Zh, Msg::Words), std::string("字数：{0}"));
    T_EQ(msg_text(Lang::Zh, Msg::LnCol), std::string("行 {0}，列 {1}"));
    T_EQ(msg_text(Lang::Zh, Msg::CannotOpen), std::string("无法打开 {0}：\n{1}"));
    T_EQ(msg_text(Lang::Zh, Msg::ConfigBroken),
         std::string("配置文件有误，已另存为 {0}。当前使用默认设置。"));
    T_EQ(msg_text(Lang::Zh, Msg::UnknownFont), std::string("未找到字体“{0}”，已改用默认字体。"));
    T_EQ(msg_text(Lang::Zh, Msg::About), std::string("关于 Macabéa"));
    T_EQ(msg_text(Lang::Zh, Msg::AboutText),
         std::string("面向 Markdown、reStructuredText、Scribble 和 AsciiDoc 的所见即所得编辑器，支持公式排版。"));
    T_EQ(msg_text(Lang::Zh, Msg::Saving), std::string("保存中…"));
    T_EQ(msg_text(Lang::Zh, Msg::RecoveredTo), std::string("未保存的内容已复制到："));
}

}  // namespace

int run_i18n_tests() {
    const int before = testutil::g_failures;
    all_tables_are_complete_and_consistent();
    formatting_fills_parameters();
    numbers_are_grouped();
    language_codes_round_trip();
    parameter_counts_match_table();
    language_metadata_matches_table();
    key_translation_anchors();
    return testutil::g_failures - before;
}

int main() {
    const int failures = run_i18n_tests();
    std::printf("i18n tests: %d checks, %d failures\n", testutil::g_checks, failures);
    return failures == 0 ? 0 : 1;
}
