#pragma once

// Internal helpers for the i18n module; not part of the public interface.

#include "i18n.h"

namespace macabea::i18n::detail {

const char* text_en(Msg msg);
const char* text_es(Msg msg);
const char* text_pt(Msg msg);
const char* text_it(Msg msg);
const char* text_fr(Msg msg);
const char* text_de(Msg msg);
const char* text_ru(Msg msg);
const char* text_zh(Msg msg);

/// Placeholder substitution behind tf(), exposed for direct unit tests.
std::string format_template(std::string_view template_text,
                            const std::vector<std::string>& args);

}  // namespace macabea::i18n::detail
