// Language registry and Block highlighting, backed by the Pygments lexer
// engine (highlight/pyg_engine). The token kinds, palettes and the public
// Registry/Block API are unchanged; every language comes from Pygments.
#include "highlight/highlight.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "highlight/pyg_engine.h"

namespace macabea::highlight {
namespace {

void ensure_loaded() {
  pyg::Engine::instance().ensure_loaded(nullptr);
}

}  // namespace

class Registry::Impl {};

Registry::Registry() : impl_(std::make_unique<Impl>()) {
  ensure_loaded();
  const auto& langs = pyg::Engine::instance().languages();
  if (langs.empty()) {
    // No lexers.dat: still offer Plain Text so the language picker works.
    impl_languages_.push_back(LanguageInfo{"Plain Text"});
  } else {
    for (const auto& li : langs) impl_languages_.push_back(LanguageInfo{li.name});
  }
}

Registry::~Registry() = default;

const Registry& Registry::global() {
  static Registry reg;
  return reg;
}

const std::vector<LanguageInfo>& Registry::languages() const { return impl_languages_; }

int Registry::resolve(std::string_view name_or_ext) const {
  ensure_loaded();
  return pyg::Engine::instance().resolve(name_or_ext);
}

int Registry::resolve_file(std::string_view path, std::string_view first_line) const {
  ensure_loaded();
  return pyg::Engine::instance().resolve_file(path, first_line);
}

const char* Registry::token_key(Token t) {
  switch (t) {
    case Token::Plain: return "plain";
    case Token::Comment: return "comment";
    case Token::Preproc: return "preproc";
    case Token::String: return "string";
    case Token::Char: return "char";
    case Token::Number: return "number";
    case Token::Keyword: return "keyword";
    case Token::Type: return "type";
    case Token::Function: return "function";
    case Token::Constant: return "constant";
    case Token::Variable: return "variable";
    case Token::Operator: return "operator";
    case Token::Punctuation: return "punctuation";
  }
  return "plain";
}

const std::vector<std::string>& Registry::missing_targets() const {
  static const std::vector<std::string> empty;
  return empty;
}

const std::string& Registry::name(int index) const {
  if (index < 0 || size_t(index) >= impl_languages_.size()) {
    static const std::string empty;
    return empty;
  }
  return impl_languages_[size_t(index)].name;
}

int Registry::count() const { return int(impl_languages_.size()); }

// ----- Block ---------------------------------------------------------------

Block::Block(const Registry& reg, int lang_index) : lang_index_(lang_index) {
  (void)reg;
  state_ = std::make_shared<pyg::LineState>();
}

Block::Block(const Block& other) : lang_index_(other.lang_index_) {
  state_ = std::make_shared<pyg::LineState>();
  if (other.state_) *state_ = *other.state_;
}

Block& Block::operator=(const Block& other) {
  if (this == &other) return *this;
  lang_index_ = other.lang_index_;
  if (!state_) state_ = std::make_shared<pyg::LineState>();
  if (other.state_) *state_ = *other.state_;
  return *this;
}

Block::Block(Block&&) noexcept = default;
Block& Block::operator=(Block&&) noexcept = default;
Block::~Block() = default;

void Block::line(const Registry& reg, std::string_view line, std::vector<Span>& spans) {
  (void)reg;
  ensure_loaded();
  if (!state_) state_ = std::make_shared<pyg::LineState>();
  spans.clear();
  pyg::Engine::instance().highlight_line(lang_index_, line, *state_, spans);
}

}  // namespace macabea::highlight
