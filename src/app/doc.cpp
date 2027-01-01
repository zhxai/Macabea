#include "app/doc.h"

#include <windows.h>

#include <algorithm>
#include <cmath>

#include "app/util.h"

namespace macabea::app {
namespace {

bool wide_to_utf8(const wchar_t* w, int n, std::string& out) {
  if (n <= 0) { out.clear(); return true; }
  int bytes = WideCharToMultiByte(CP_UTF8, 0, w, n, nullptr, 0, nullptr, nullptr);
  if (bytes <= 0) return false;
  out.resize(size_t(bytes));
  WideCharToMultiByte(CP_UTF8, 0, w, n, out.data(), bytes, nullptr, nullptr);
  return true;
}

bool decode_codepage(unsigned cp, std::string_view bytes, std::string& out) {
  if (bytes.empty()) { out.clear(); return true; }
  int n = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, bytes.data(), int(bytes.size()), nullptr, 0);
  if (n <= 0) return false;
  std::wstring w(size_t(n), L'\0');
  MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, bytes.data(), int(bytes.size()), w.data(), n);
  return wide_to_utf8(w.data(), int(w.size()), out);
}

std::string decode_utf16(std::string_view bytes, bool big_endian) {
  std::wstring w;
  w.reserve((bytes.size() - 2) / 2);
  for (size_t i = 2; i + 1 < bytes.size(); i += 2) {
    unsigned char a = static_cast<unsigned char>(bytes[i]);
    unsigned char b = static_cast<unsigned char>(bytes[i + 1]);
    wchar_t unit = big_endian ? wchar_t((a << 8) | b) : wchar_t(a | (b << 8));
    w.push_back(unit);
  }
  std::string out;
  wide_to_utf8(w.data(), int(w.size()), out);
  return out;
}

bool is_cjk_word(char32_t c) {
  if (!core::is_cjk(c)) return false;
  if (c >= 0x2E80 && c <= 0x303F) return false;
  if (c >= 0xFF00 && c <= 0xFFEF) return false;
  return true;
}

}  // namespace

const char* encoding_label(Encoding e) {
  switch (e) {
    case Encoding::Utf8: return "UTF-8";
    case Encoding::Utf8Bom: return "UTF-8 BOM";
    case Encoding::Utf16Le: return "UTF-16 LE";
    case Encoding::Utf16Be: return "UTF-16 BE";
    case Encoding::Gb18030: return "GB18030";
    case Encoding::Windows1252: return "Windows-1252";
  }
  return "UTF-8";
}

bool utf8_valid(std::string_view s) {
  size_t i = 0;
  const size_t n = s.size();
  while (i < n) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) { i++; continue; }
    int len = 0;
    uint32_t cp = 0;
    if ((c & 0xE0) == 0xC0) { len = 2; cp = c & 0x1F; }
    else if ((c & 0xF0) == 0xE0) { len = 3; cp = c & 0x0F; }
    else if ((c & 0xF8) == 0xF0) { len = 4; cp = c & 0x07; }
    else return false;
    if (i + size_t(len) > n) return false;
    for (int k = 1; k < len; ++k) {
      unsigned char b = static_cast<unsigned char>(s[i + size_t(k)]);
      if ((b & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (b & 0x3F);
    }
    if (len == 2 && cp < 0x80) return false;
    if (len == 3 && cp < 0x800) return false;
    if (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) return false;
    if (cp >= 0xD800 && cp <= 0xDFFF) return false;
    i += size_t(len);
  }
  return true;
}

bool looks_chinese(std::string_view bytes) {
  size_t pairs = 0;
  size_t i = 0;
  while (i < bytes.size()) {
    unsigned char b = static_cast<unsigned char>(bytes[i]);
    if (b >= 0x81 && b <= 0xFE) {
      if (i + 1 >= bytes.size()) return false;
      unsigned char t = static_cast<unsigned char>(bytes[i + 1]);
      if (t >= 0x40 && t <= 0xFE && t != 0x7F) {
        pairs++;
        i += 2;
      } else {
        return false;
      }
    } else {
      i++;
    }
  }
  return pairs >= 4;
}

std::pair<std::string, Encoding> decode_bytes(std::string_view bytes) {
  if (utf8_valid(bytes)) {
    if (bytes.size() >= 3 && (unsigned char)bytes[0] == 0xEF && (unsigned char)bytes[1] == 0xBB &&
        (unsigned char)bytes[2] == 0xBF) {
      return {std::string(bytes.substr(3)), Encoding::Utf8Bom};
    }
    return {std::string(bytes), Encoding::Utf8};
  }
  if (bytes.size() >= 2 && (unsigned char)bytes[0] == 0xFF && (unsigned char)bytes[1] == 0xFE) {
    return {decode_utf16(bytes, false), Encoding::Utf16Le};
  }
  if (bytes.size() >= 2 && (unsigned char)bytes[0] == 0xFE && (unsigned char)bytes[1] == 0xFF) {
    return {decode_utf16(bytes, true), Encoding::Utf16Be};
  }
  if (looks_chinese(bytes)) {
    std::string text;
    if (decode_codepage(54936, bytes, text)) return {text, Encoding::Gb18030};
  }
  std::string text;
  decode_codepage(1252, bytes, text);
  return {text, Encoding::Windows1252};
}

Document Document::from_parts(const std::string& path, core::DocLang lang, core::TextBuffer buffer,
                              Encoding encoding) {
  Document doc;
  doc.path = path;
  doc.lang = lang;
  doc.buffer = std::move(buffer);
  doc.encoding = encoding;
  doc.structure = core::parse::parse_document(doc.buffer, lang);
  doc.refresh_stamp();
  return doc;
}

void Document::refresh_stamp() {
  if (path.empty()) {
    stamp_ = Stamp{};
    return;
  }
  DiskStamp ds = disk_stamp(path);
  stamp_ = Stamp{ds.exists, ds.size, ds.mtime};
}

Document Document::new_empty(core::DocLang lang) {
  return from_parts("", lang, core::TextBuffer(), Encoding::Utf8);
}

Document Document::from_text(const std::string& path, core::DocLang lang, std::string_view text) {
  if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB &&
      (unsigned char)text[2] == 0xBF) {
    text.remove_prefix(3);
  }
  return from_parts(path, lang, core::TextBuffer::from_text(text), Encoding::Utf8);
}

bool Document::from_bytes(const std::string& path, std::string_view bytes, core::DocLang default_lang,
                          Document& out, std::string* err) {
  auto [text, enc] = decode_bytes(bytes);
  core::DocLang lang = default_lang;
  if (auto l = core::lang::from_path(path)) lang = *l;
  else {
    // #lang scribble shebang
    size_t pos = 0;
    while (pos <= text.size()) {
      size_t nl = text.find('\n', pos);
      std::string_view line = nl == std::string::npos ? std::string_view(text).substr(pos)
                                                      : std::string_view(text).substr(pos, nl - pos);
      std::string trimmed(core::trim(line));
      if (!trimmed.empty()) {
        if (trimmed.rfind("#lang", 0) == 0) {
          std::string_view rest(trimmed);
          rest.remove_prefix(5);
          rest = core::trim(rest);
          if (rest.rfind("scribble", 0) == 0) lang = core::DocLang::Scribble;
        }
        break;
      }
      if (nl == std::string::npos) break;
      pos = nl + 1;
    }
  }
  out = from_text(path, lang, text);
  out.encoding = enc;
  if (err) err->clear();
  return true;
}

bool Document::open(const std::string& path, core::DocLang default_lang, Document& out,
                    std::string* err) {
  std::string bytes;
  std::string e;
  if (!read_file_bytes(path, bytes, &e)) {
    if (err) *err = e.empty() ? "cannot read file" : e;
    return false;
  }
  return from_bytes(path, bytes, default_lang, out, err);
}

void Document::mark_full() {
  last_splice = std::make_pair(structure.version, core::parse::Splice{0, structure.tops.size(), true});
}

std::string Document::file_name() const {
  if (path.empty()) return {};
  return base_name(path);
}

std::string Document::display_name() const {
  if (!path.empty()) return file_name();
  return std::string("Untitled.") + core::lang::extension(lang);
}

bool Document::reload(std::string* err) {
  if (path.empty()) {
    if (err) *err = "no file";
    return false;
  }
  Document fresh;
  if (!Document::open(path, lang, fresh, err)) return false;
  buffer = fresh.buffer;
  history = core::History();
  structure = fresh.structure;
  structure.version += 1;
  inline_cache.clear();
  last_edit.reset();
  saved_version_ = buffer.version();
  stamp_ = fresh.stamp_;
  last_group_.reset();
  last_caret_ = 0;
  mark_full();
  return true;
}

void Document::acknowledge_disk() { refresh_stamp(); }

bool Document::changed_on_disk() const {
  if (path.empty()) return false;
  DiskStamp now = disk_stamp(path);
  Stamp s{now.exists, now.size, now.mtime};
  if (s.exists && stamp_.exists) return !(s == stamp_);
  if (!s.exists && stamp_.exists) return true;
  return false;
}

void Document::set_language(core::DocLang new_lang) {
  if (new_lang == lang) return;
  lang = new_lang;
  structure = core::parse::parse_document(buffer, lang);
  inline_cache.clear();
  last_edit.reset();
  mark_full();
}

size_t Document::floor_off(size_t offset) const {
  offset = std::min(offset, buffer.len());
  if (buffer.is_boundary(offset)) return offset;
  return buffer.prev_boundary(offset);
}

size_t Document::ceil_off(size_t offset) const {
  offset = std::min(offset, buffer.len());
  if (buffer.is_boundary(offset)) return offset;
  return buffer.next_boundary(offset);
}

std::pair<size_t, size_t> Document::snap(size_t start, size_t end) const {
  size_t len = buffer.len();
  start = std::min(start, len);
  end = std::min(end, len);
  if (start >= end) {
    size_t p = floor_off(start);
    return {p, p};
  }
  return {floor_off(start), ceil_off(end)};
}

std::pair<size_t, size_t> Document::edit(size_t start, size_t end, std::string_view text) {
  auto r = edit_ops({Op{{start, end}, std::string(text)}}, 0);
  return r;
}

std::pair<size_t, size_t> Document::type_text(size_t start, size_t end, std::string_view text,
                                              uint64_t group) {
  auto [s, e] = snap(start, end);
  bool merge = last_group_.has_value() && *last_group_ == group && last_caret_ == s;
  core::EditOp op = buffer.replace(s, e, text);
  size_t caret = op.start + op.inserted_len();
  history.push(core::Transaction::single(op, s, caret, group), merge);
  after_change(op.start, op.removed.size(), op.inserted.size());
  last_group_ = group;
  last_caret_ = caret;
  return {op.new_start(), op.new_end()};
}

std::pair<size_t, size_t> Document::rewrite(size_t start, size_t end, std::string_view text,
                                            size_t caret_before, size_t caret_after, uint64_t group) {
  auto [s, e] = snap(start, end);
  bool merge = last_group_.has_value() && *last_group_ == group && last_caret_ == caret_before;
  core::EditOp op = buffer.replace(s, e, text);
  history.push(core::Transaction::single(op, caret_before, caret_after, group), merge);
  after_change(op.start, op.removed.size(), op.inserted.size());
  last_group_ = group;
  last_caret_ = caret_after;
  return {op.new_start(), op.new_end()};
}

std::pair<size_t, size_t> Document::edit_ops(std::vector<Op> ops, uint64_t group) {
  if (ops.empty()) return {0, 0};
  struct Applied {
    size_t start, end;
    std::string text;
  };
  std::vector<Applied> snap_ops;
  snap_ops.reserve(ops.size());
  for (auto& [range, text] : ops) {
    auto [s, e] = snap(range.first, range.second);
    snap_ops.push_back(Applied{s, e, std::move(text)});
  }
  std::stable_sort(snap_ops.begin(), snap_ops.end(),
                   [](const Applied& a, const Applied& b) { return a.start < b.start; });
  std::vector<core::EditOp> applied;
  size_t first_start = SIZE_MAX;
  size_t last_old_end = 0;
  size_t removed = 0, inserted = 0;
  for (auto it = snap_ops.rbegin(); it != snap_ops.rend(); ++it) {
    if (it->start == it->end && it->text.empty()) continue;
    core::EditOp op = buffer.replace(it->start, it->end, it->text);
    first_start = std::min(first_start, op.start);
    last_old_end = std::max(last_old_end, it->end);
    removed += op.removed.size();
    inserted += op.inserted.size();
    applied.push_back(std::move(op));
  }
  if (applied.empty()) return {0, 0};
  size_t caret_after = applied.front().new_end();
  core::Transaction txn;
  txn.ops = std::move(applied);
  txn.caret_before = first_start;
  txn.caret_after = caret_after;
  txn.group = group;
  history.push(std::move(txn), false);
  long long new_end_l = static_cast<long long>(last_old_end) + static_cast<long long>(inserted) -
                        static_cast<long long>(removed);
  size_t new_end = new_end_l > 0 ? static_cast<size_t>(new_end_l) : 0;
  after_change(first_start, last_old_end - first_start, new_end - first_start);
  last_group_.reset();
  return {first_start, new_end};
}

void Document::after_change(size_t start, size_t removed, size_t inserted) {
  core::parse::Splice sp = core::parse::update(structure, buffer, start, removed, inserted);
  last_splice = std::make_pair(structure.version, sp);
  last_edit = EditInfo{start, removed, inserted};
}

std::optional<core::Jump> Document::undo() {
  auto jump = history.undo(buffer);
  if (!jump) return std::nullopt;
  size_t span = jump->end > jump->start ? jump->end - jump->start : 0;
  after_change(jump->start, span, span);
  last_group_.reset();
  return jump;
}

std::optional<core::Jump> Document::redo() {
  auto jump = history.redo(buffer);
  if (!jump) return std::nullopt;
  size_t span = jump->end > jump->start ? jump->end - jump->start : 0;
  after_change(jump->start, span, span);
  last_group_.reset();
  return jump;
}

void Document::replace_all(std::string_view text) {
  if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB &&
      (unsigned char)text[2] == 0xBF) {
    text.remove_prefix(3);
  }
  buffer = core::TextBuffer::from_text(text);
  structure = core::parse::parse_document(buffer, lang);
  inline_cache.clear();
  history.clear();
  last_edit.reset();
  mark_full();
  last_group_.reset();
}

std::string Document::text(size_t start, size_t end) const {
  auto [s, e] = snap(start, end);
  return std::string(buffer.slice(s, e));
}

std::pair<size_t, size_t> Document::line_col(size_t offset) const {
  size_t off = floor_off(offset);
  size_t line = buffer.line_of_offset(off);
  size_t start = buffer.line_start(line);
  size_t column = core::utf8_count(buffer.slice(start, off)) + 1;
  return {line + 1, column};
}

size_t Document::line_start(size_t line) const {
  size_t last = buffer.line_count() > 0 ? buffer.line_count() - 1 : 0;
  return buffer.line_start(std::min(line, last));
}

size_t Document::line_start_of(size_t offset) const {
  size_t line = buffer.line_of_offset(floor_off(offset));
  return buffer.line_start(line);
}

size_t Document::line_end_of(size_t offset) const {
  size_t line = buffer.line_of_offset(floor_off(offset));
  return buffer.line_end(line);
}

std::string Document::line_text(size_t line) const {
  if (line >= buffer.line_count()) return {};
  return std::string(buffer.line_text(line));
}

Counts Document::counts() const {
  Counts c;
  size_t lines = buffer.line_count();
  for (size_t line = 0; line < lines; ++line) {
    std::string_view t = buffer.line_text(line);
    bool in_word = false;
    size_t i = 0;
    while (i < t.size()) {
      char32_t ch = 0;
      size_t adv = core::utf8_decode(t, i, ch);
      if (adv == 0) { i++; continue; }
      i += adv;
      if (is_cjk_word(ch)) {
        c.words++;
        c.chars++;
        in_word = false;
      } else if (core::is_word_char(ch)) {
        if (!in_word) c.words++;
        in_word = true;
        c.chars++;
      } else {
        in_word = false;
        c.chars++;
      }
    }
  }
  return c;
}

std::vector<uint8_t> Document::encode() const {
  std::string text = buffer.to_file_text();
  std::vector<uint8_t> out;
  switch (encoding) {
    case Encoding::Utf8:
      out.assign(text.begin(), text.end());
      return out;
    case Encoding::Utf8Bom:
      out = {0xEF, 0xBB, 0xBF};
      out.insert(out.end(), text.begin(), text.end());
      return out;
    case Encoding::Utf16Le:
    case Encoding::Utf16Be: {
      bool big = encoding == Encoding::Utf16Be;
      std::wstring w = to_wide(text);
      out.push_back(0xFF);
      out.push_back(big ? 0xFE : 0xFE);
      if (big) { out[0] = 0xFE; out[1] = 0xFF; } else { out[0] = 0xFF; out[1] = 0xFE; }
      for (wchar_t ch : w) {
        uint16_t u = static_cast<uint16_t>(ch);
        if (big) {
          out.push_back(uint8_t(u >> 8));
          out.push_back(uint8_t(u & 0xFF));
        } else {
          out.push_back(uint8_t(u & 0xFF));
          out.push_back(uint8_t(u >> 8));
        }
      }
      return out;
    }
    case Encoding::Gb18030:
    case Encoding::Windows1252: {
      unsigned cp = encoding == Encoding::Gb18030 ? 54936u : 1252u;
      std::wstring w = to_wide(text);
      if (w.empty()) return out;
      BOOL used_default = FALSE;
      int n = WideCharToMultiByte(cp, WC_NO_BEST_FIT_CHARS, w.data(), int(w.size()), nullptr, 0, nullptr,
                                  &used_default);
      if (n > 0 && !used_default) {
        out.resize(size_t(n));
        if (WideCharToMultiByte(cp, WC_NO_BEST_FIT_CHARS, w.data(), int(w.size()),
                                reinterpret_cast<char*>(out.data()), n, nullptr, &used_default) > 0 &&
            !used_default) {
          return out;
        }
      }
      out.assign(text.begin(), text.end());
      return out;
    }
  }
  out.assign(text.begin(), text.end());
  return out;
}

bool Document::write_to(const std::string& target, std::string* err) {
  std::vector<uint8_t> bytes = encode();
  std::string e;
  std::string_view view(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  if (!write_file_atomic(target, view, &e)) {
    if (err) *err = e;
    return false;
  }
  saved_version_ = buffer.version();
  if (path == target) refresh_stamp();
  else {
    DiskStamp ds = disk_stamp(target);
    stamp_ = Stamp{ds.exists, ds.size, ds.mtime};
  }
  return true;
}

bool Document::save(std::string* err) {
  if (path.empty()) {
    if (err) *err = "no file name";
    return false;
  }
  return write_to(path, err);
}

bool Document::save_as(const std::string& new_path, std::string* err) {
  if (!write_to(new_path, err)) return false;
  if (auto l = core::lang::from_path(new_path)) lang = *l;
  path = new_path;
  refresh_stamp();
  return true;
}

}  // namespace macabea::app
