#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/buffer.h"
#include "core/history.h"
#include "core/inline.h"
#include "core/model.h"
#include "core/parse.h"

namespace macabea::app {

enum class Encoding { Utf8, Utf8Bom, Utf16Le, Utf16Be, Gb18030, Windows1252 };
const char* encoding_label(Encoding e);

// Decode raw file bytes: UTF-8 (with or without BOM), UTF-16 by BOM, then a
// guess between GB18030 and Windows-1252.
std::pair<std::string, Encoding> decode_bytes(std::string_view bytes);
bool utf8_valid(std::string_view s);
bool looks_chinese(std::string_view bytes);

struct EditInfo {
  size_t start = 0;
  size_t removed = 0;
  size_t inserted = 0;
};

struct Counts {
  uint64_t words = 0;
  uint64_t chars = 0;
};

class Document {
 public:
  std::string path;  // UTF-8, empty when untitled
  core::DocLang lang = core::DocLang::Markdown;
  core::TextBuffer buffer;
  core::History history;
  core::Structure structure;
  core::InlineCache inline_cache;
  Encoding encoding = Encoding::Utf8;
  std::optional<EditInfo> last_edit;
  std::optional<std::pair<uint64_t, core::parse::Splice>> last_splice;

  static Document new_empty(core::DocLang lang);
  static Document from_text(const std::string& path, core::DocLang lang, std::string_view text);
  static bool open(const std::string& path, core::DocLang default_lang, Document& out, std::string* err);
  static bool from_bytes(const std::string& path, std::string_view bytes, core::DocLang default_lang,
                         Document& out, std::string* err);

  bool is_dirty() const { return buffer.version() != saved_version_; }
  void forget_changes() { saved_version_ = buffer.version(); }
  bool can_undo() const { return history.can_undo(); }
  bool can_redo() const { return history.can_redo(); }
  std::string display_name() const;
  std::string file_name() const;
  size_t len() const { return buffer.len(); }
  bool reload(std::string* err);
  void acknowledge_disk();
  bool changed_on_disk() const;
  void set_language(core::DocLang new_lang);
  void break_merge() { last_group_.reset(); }

  // ----- editing ---------------------------------------------------------
  std::pair<size_t, size_t> edit(size_t start, size_t end, std::string_view text);
  std::pair<size_t, size_t> type_text(size_t start, size_t end, std::string_view text, uint64_t group);
  std::pair<size_t, size_t> rewrite(size_t start, size_t end, std::string_view text, size_t caret_before,
                                    size_t caret_after, uint64_t group);
  using Op = std::pair<std::pair<size_t, size_t>, std::string>;
  std::pair<size_t, size_t> edit_ops(std::vector<Op> ops, uint64_t group);
  std::optional<core::Jump> undo();
  std::optional<core::Jump> redo();
  void replace_all(std::string_view text);

  // ----- text helpers ----------------------------------------------------
  std::string text(size_t start, size_t end) const;
  std::pair<size_t, size_t> line_col(size_t offset) const;  // 1-based line and character column
  size_t line_start(size_t line) const;
  size_t line_start_of(size_t offset) const;
  size_t line_end_of(size_t offset) const;
  std::string line_text(size_t line) const;
  Counts counts() const;

  // ----- files -----------------------------------------------------------
  bool save(std::string* err);
  bool save_as(const std::string& new_path, std::string* err);

 private:
  uint64_t saved_version_ = 0;
  struct Stamp {
    bool exists = false;
    uint64_t size = 0;
    int64_t mtime = 0;
    bool operator==(const Stamp&) const = default;
  };
  Stamp stamp_{};
  std::optional<uint64_t> last_group_;
  size_t last_caret_ = 0;

  static Document from_parts(const std::string& path, core::DocLang lang, core::TextBuffer buffer,
                             Encoding encoding);
  void mark_full();
  size_t floor_off(size_t offset) const;
  size_t ceil_off(size_t offset) const;
  std::pair<size_t, size_t> snap(size_t start, size_t end) const;
  void after_change(size_t start, size_t removed, size_t inserted);
  std::vector<uint8_t> encode() const;
  bool write_to(const std::string& target, std::string* err);
  void refresh_stamp();
};

}  // namespace macabea::app
