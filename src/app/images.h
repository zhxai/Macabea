#pragma once
#include <cstddef>
#include <cstdint>
#include <list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "app/theme.h"
#include "app/util.h"

namespace macabea::app {

// Decoded image pixels: straight (non-premultiplied) RGBA, row-major, 4 bytes
// per pixel; size = width * height * 4.
struct ImageData {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> rgba;
};

// Decodes a local image file (png/jpg/jpeg/gif/bmp/tiff/webp best effort via
// GDI+; svg rasterised with Fl_SVG_Image). Returns true on success; on failure
// writes *err and leaves `out` empty. http(s):// and data: sources fail
// immediately ("not loaded").
bool decode_image(const std::string& path, ImageData& out, std::string* err = nullptr, float svg_scale = 1.0f);

// Decodes image bytes held in memory (clipboard / tests) through a GDI+ memory
// stream; SVG bytes are rasterised with Fl_SVG_Image when GDI+ rejects them.
bool decode_image_bytes(std::string_view bytes, ImageData& out, std::string* err = nullptr);

// Writes straight RGBA pixels as a PNG (GDI+ encoder; UTF-8 paths including
// CJK are supported). Creates missing parent folders; replaces an existing
// file atomically.
bool write_png_rgba(const std::string& path, int width, int height, const uint8_t* rgba, std::string* err = nullptr);

// Scales `in` down so its width is at most max_width, keeping the aspect ratio
// (never upscales; a copy is returned when in.width <= max_width). Alpha is
// averaged premultiplied. Returns an empty ImageData for invalid input or
// max_width <= 0.
ImageData scale_image_to_width(const ImageData& in, int max_width);

// Cached image library. Entries are keyed by normalised path (or identifier)
// and checked against the file's disk stamp, so edits on disk are picked up on
// the next get(). Both decoded images and failures are cached; the LRU keeps
// total pixel bytes and entry count within the given budgets (the entry just
// inserted is kept even if it alone exceeds max_bytes).
class ImageStore {
 public:
  explicit ImageStore(size_t max_bytes = 64u * 1024 * 1024, size_t max_entries = 256);

  struct Result {
    enum class State { Ready, Error } state = State::Error;
    const ImageData* image = nullptr;  // valid while the entry remains cached
    std::string error;                 // why the image could not be used (not Ready)
    int width = 0;
    int height = 0;
    bool operator==(const Result&) const = default;
  };

  // Looks `path` up (decoding and caching on a miss or when the file changed
  // on disk); http(s):// and data: sources return Error without being cached.
  // generation() grows whenever a cache entry is added, replaced, re-decoded
  // after a disk change, or cleared.
  Result get(const std::string& path);

  // Stores an already decoded image under `key` (a path, or an identifier
  // such as "clipboard:1"); an existing entry for the key is replaced.
  void put(const std::string& key, ImageData image);

  void clear();
  uint64_t generation() const { return generation_; }
  size_t bytes() const { return bytes_; }

  ImageStore(const ImageStore&) = delete;
  ImageStore& operator=(const ImageStore&) = delete;

 private:
  struct Entry {
    std::string key;
    ImageData image;          // Ready entries only
    bool error = false;
    std::string error_text;   // Error entries only
    DiskStamp stamp;
    bool track_disk = false;  // false for identifier keys: never expires
  };
  using EntryList = std::list<Entry>;

  Result result_of(const Entry& entry) const;
  void touch(EntryList::iterator it);
  void erase_entry(EntryList::iterator it);
  void enforce_budget(const Entry* keep);

  EntryList entries_;  // most recently used first
  std::unordered_map<std::string, EntryList::iterator> index_;
  size_t max_bytes_ = 64u * 1024 * 1024;
  size_t max_entries_ = 256;
  uint64_t generation_ = 0;
  size_t bytes_ = 0;
};

// A pasted clipboard image: straight RGBA, row-major.
struct ClipboardImage {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> rgba;
};

// Copies an Fl_RGB_Image (the pointer Fl::event_clipboard() yields for image
// pastes; takes void* so callers need not include FLTK headers) into RGBA.
// Supports 1 (gray), 2 (gray+alpha), 3 (RGB) and 4 (RGBA) channels.
bool clipboard_image_to_rgba(const void* fl_rgb_image, ClipboardImage& out);

// ---- Storing pasted / chosen images beside the document ----

// Cleans a file-name stem: drops characters illegal on Windows (< > : " / \ | ? *)
// and control characters, trims leading/trailing whitespace and dots, limits
// the stem to 60 Unicode characters (never splitting a UTF-8 sequence), and
// falls back to "image" when nothing is left.
std::string sanitize_image_stem(std::string_view name);

// Lower-case extension with dot for the allow-list png/jpg/jpeg/gif/webp/bmp/svg;
// anything else (including no extension) becomes ".png".
std::string image_extension(std::string_view path_or_name);

// Stores the raw bytes of a chosen image beside the document. The destination
// folder is save_dir when set (relative to the document's folder, or absolute),
// otherwise "assets" beside the document; a free name stem.ext, stem-2.ext, ...
// is picked (stem derived from `source_name` and sanitised). out_src is what the
// document writes: relative to the document folder with '/' separators
// ("assets/x.png" or "<save_dir>/x.png"), an absolute '/' path when save_dir
// is absolute, or an absolute '/' path when there is no document path.
bool store_image_copy(const std::string& doc_path, const std::string& save_dir, const std::string& source_name,
                      std::string_view original_bytes, const std::string& extension,
                      std::string& out_src, std::string& out_abs_path, std::string* err = nullptr);

// The same for already decoded RGBA pixels written as PNG (clipboard paste).
bool store_rgba_as_png(const std::string& doc_path, const std::string& save_dir, const std::string& source_name,
                       int width, int height, const uint8_t* rgba,
                       std::string& out_src, std::string& out_abs_path, std::string* err = nullptr);

// Resolves an image src from a document to a path on disk: http(s):// and
// data: yield "", absolute paths are returned as written, relative paths are
// joined to the document's folder (or to the current directory when the
// document has no path; ImageStore::get then accepts the relative path too).
std::string resolve_image_path(const std::string& doc_path, std::string_view src);

}  // namespace macabea::app
