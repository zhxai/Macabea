#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace macabea::app {

std::wstring to_wide(std::string_view utf8);
std::string from_wide(std::wstring_view wide);

// UTF-8 path helpers (Windows paths are kept as UTF-8 std::string in the app).
std::string exe_dir();
std::string app_data_dir();        // %APPDATA%\Macabea
std::string join_path(std::string_view dir, std::string_view name);
std::string dir_name(std::string_view path);
std::string base_name(std::string_view path);
std::string extension_of(std::string_view path);  // lower-case, without dot
std::string absolute_path(std::string_view path);
std::string normalized_path(std::string_view path);

bool path_exists(std::string_view path);
bool is_directory(std::string_view path);
bool read_file_bytes(const std::string& path, std::string& out, std::string* err = nullptr);
bool write_file_atomic(const std::string& path, std::string_view bytes, std::string* err = nullptr);
bool copy_file_path(const std::string& from, const std::string& to, std::string* err = nullptr);
bool remove_file(const std::string& path);
bool make_dirs(const std::string& dir);

struct DiskStamp {
  bool exists = false;
  uint64_t size = 0;
  int64_t mtime = 0;  // 100ns ticks since 1601
  bool operator==(const DiskStamp&) const = default;
};
DiskStamp disk_stamp(const std::string& path);

struct DirEntry {
  std::string name;
  std::string path;
  bool is_dir = false;
};
// Lists a directory: folders first, then files, case-insensitive by name.
bool list_directory(const std::string& dir, std::vector<DirEntry>& out, bool doc_files_only = false);

// Arguments as UTF-8 (Unicode command line).
std::vector<std::string> command_line_args();

// Time helpers.
uint64_t now_unix_ms();
std::string format_timestamp_local(int64_t unix_ms);  // "YYYY-MM-DD HH:MM:SS"

}  // namespace macabea::app
