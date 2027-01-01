#include "app/util.h"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <cwctype>

namespace macabea::app {

std::wstring to_wide(std::string_view utf8) {
  if (utf8.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), nullptr, 0);
  if (n <= 0) return {};
  std::wstring w(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), w.data(), n);
  return w;
}

std::string from_wide(std::wstring_view wide) {
  if (wide.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), int(wide.size()), nullptr, 0, nullptr, nullptr);
  if (n <= 0) return {};
  std::string s(size_t(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide.data(), int(wide.size()), s.data(), n, nullptr, nullptr);
  return s;
}

std::string exe_dir() {
  wchar_t buf[MAX_PATH * 4];
  DWORD n = GetModuleFileNameW(nullptr, buf, DWORD(std::size(buf)));
  if (n == 0 || n >= std::size(buf)) return ".";
  std::wstring s(buf, n);
  size_t slash = s.find_last_of(L"\\/");
  if (slash == std::wstring::npos) return ".";
  return from_wide(s.substr(0, slash));
}

std::string app_data_dir() {
  wchar_t buf[MAX_PATH * 4];
  DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, DWORD(std::size(buf)));
  if (n > 0 && n < std::size(buf)) {
    return join_path(from_wide(std::wstring_view(buf, n)), "Macabea");
  }
  return join_path(exe_dir(), "data");
}

std::string join_path(std::string_view dir, std::string_view name) {
  if (dir.empty()) return std::string(name);
  if (name.empty()) return std::string(dir);
  char last = dir.back();
  if (last == '\\' || last == '/') return std::string(dir) + std::string(name);
  return std::string(dir) + "\\" + std::string(name);
}

std::string dir_name(std::string_view path) {
  size_t pos = path.find_last_of("\\/");
  if (pos == std::string_view::npos) return {};
  if (pos == 0) return std::string(path.substr(0, 1));
  return std::string(path.substr(0, pos));
}

std::string base_name(std::string_view path) {
  size_t pos = path.find_last_of("\\/");
  if (pos == std::string_view::npos) return std::string(path);
  return std::string(path.substr(pos + 1));
}

std::string extension_of(std::string_view path) {
  std::string name = base_name(path);
  size_t dot = name.find_last_of('.');
  if (dot == std::string::npos || dot + 1 >= name.size()) return {};
  std::string ext = name.substr(dot + 1);
  for (char& c : ext) {
    if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
  }
  return ext;
}

std::string absolute_path(std::string_view path) {
  std::wstring w = to_wide(path);
  DWORD need = GetFullPathNameW(w.c_str(), 0, nullptr, nullptr);
  if (need == 0) return std::string(path);
  std::wstring out(need, L'\0');
  DWORD got = GetFullPathNameW(w.c_str(), need, out.data(), nullptr);
  if (got == 0 || got >= need) return std::string(path);
  out.resize(got);
  return from_wide(out);
}

std::string normalized_path(std::string_view path) {
  std::string abs = absolute_path(path);
  for (char& c : abs) {
    if (c == '/') c = '\\';
  }
  return abs;
}

bool path_exists(std::string_view path) {
  DWORD attr = GetFileAttributesW(to_wide(path).c_str());
  return attr != INVALID_FILE_ATTRIBUTES;
}

bool is_directory(std::string_view path) {
  DWORD attr = GetFileAttributesW(to_wide(path).c_str());
  return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool read_file_bytes(const std::string& path, std::string& out, std::string* err) {
  HANDLE h = CreateFileW(to_wide(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    if (err) *err = "cannot open file";
    return false;
  }
  LARGE_INTEGER size{};
  if (!GetFileSizeEx(h, &size) || size.QuadPart < 0 || size.QuadPart > (512LL << 20)) {
    CloseHandle(h);
    if (err) *err = "file too large";
    return false;
  }
  out.resize(size_t(size.QuadPart));
  size_t done = 0;
  while (done < out.size()) {
    DWORD got = 0;
    DWORD want = DWORD(std::min<size_t>(out.size() - done, 1u << 24));
    if (!ReadFile(h, out.data() + done, want, &got, nullptr) || got == 0) {
      CloseHandle(h);
      if (err) *err = "cannot read file";
      return false;
    }
    done += got;
  }
  CloseHandle(h);
  return true;
}

bool make_dirs(const std::string& dir) {
  if (dir.empty()) return true;
  if (is_directory(dir)) return true;
  std::string parent = dir_name(dir);
  if (!parent.empty() && parent != dir && !is_directory(parent)) {
    if (!make_dirs(parent)) return false;
  }
  std::wstring w = to_wide(dir);
  if (CreateDirectoryW(w.c_str(), nullptr)) return true;
  return GetLastError() == ERROR_ALREADY_EXISTS;
}

bool write_file_atomic(const std::string& path, std::string_view bytes, std::string* err) {
  std::string dir = dir_name(path);
  if (!dir.empty() && !make_dirs(dir)) {
    if (err) *err = "cannot create directory";
    return false;
  }
  std::string name = base_name(path);
  std::string tmp = join_path(dir, "." + name + ".macabea-tmp");
  HANDLE h = CreateFileW(to_wide(tmp).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    if (err) *err = "cannot create file";
    return false;
  }
  size_t done = 0;
  bool ok = true;
  while (done < bytes.size()) {
    DWORD wrote = 0;
    DWORD want = DWORD(std::min<size_t>(bytes.size() - done, 1u << 24));
    if (!WriteFile(h, bytes.data() + done, want, &wrote, nullptr) || wrote == 0) {
      ok = false;
      break;
    }
    done += wrote;
  }
  if (ok) FlushFileBuffers(h);
  CloseHandle(h);
  if (!ok) {
    DeleteFileW(to_wide(tmp).c_str());
    if (err) *err = "cannot write file";
    return false;
  }
  if (!MoveFileExW(to_wide(tmp).c_str(), to_wide(path).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(to_wide(tmp).c_str());
    if (err) *err = "cannot replace file";
    return false;
  }
  return true;
}

bool copy_file_path(const std::string& from, const std::string& to, std::string* err) {
  if (!CopyFileW(to_wide(from).c_str(), to_wide(to).c_str(), FALSE)) {
    if (err) *err = "cannot copy file";
    return false;
  }
  return true;
}

bool remove_file(const std::string& path) { return DeleteFileW(to_wide(path).c_str()) != 0; }

DiskStamp disk_stamp(const std::string& path) {
  DiskStamp st;
  WIN32_FILE_ATTRIBUTE_DATA data{};
  if (!GetFileAttributesExW(to_wide(path).c_str(), GetFileExInfoStandard, &data)) return st;
  if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return st;
  st.exists = true;
  st.size = (uint64_t(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
  ULARGE_INTEGER t;
  t.LowPart = data.ftLastWriteTime.dwLowDateTime;
  t.HighPart = data.ftLastWriteTime.dwHighDateTime;
  st.mtime = int64_t(t.QuadPart);
  return st;
}

bool list_directory(const std::string& dir, std::vector<DirEntry>& out, bool doc_files_only) {
  out.clear();
  std::string pattern = join_path(dir, "*");
  WIN32_FIND_DATAW fd{};
  HANDLE h = FindFirstFileExW(to_wide(pattern).c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
  if (h == INVALID_HANDLE_VALUE) return false;
  do {
    std::wstring wn(fd.cFileName);
    if (wn == L"." || wn == L"..") continue;
    DirEntry e;
    e.name = from_wide(wn);
    e.path = join_path(dir, e.name);
    e.is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (e.is_dir) {
      if (e.name.rfind(".", 0) == 0) continue;
    } else if (doc_files_only) {
      // Filtered by the caller (needs DocLang); marker only.
    }
    out.push_back(std::move(e));
  } while (FindNextFileW(h, &fd));
  FindClose(h);
  std::sort(out.begin(), out.end(), [](const DirEntry& a, const DirEntry& b) {
    if (a.is_dir != b.is_dir) return a.is_dir;
    std::wstring wa = to_wide(a.name), wb = to_wide(b.name);
    for (auto& c : wa) c = wchar_t(std::towlower(c));
    for (auto& c : wb) c = wchar_t(std::towlower(c));
    return wa < wb;
  });
  return true;
}

std::vector<std::string> command_line_args() {
  std::vector<std::string> args;
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv) return args;
  // Skip the program path.
  for (int i = 1; i < argc; ++i) args.push_back(from_wide(argv[i]));
  LocalFree(argv);
  return args;
}

uint64_t now_unix_ms() {
  FILETIME ft;
  GetSystemTimeAsFileTime(&ft);
  ULARGE_INTEGER u;
  u.LowPart = ft.dwLowDateTime;
  u.HighPart = ft.dwHighDateTime;
  const uint64_t epoch = 116444736000000000ull;
  return (uint64_t(u.QuadPart) - epoch) / 10000ull;
}

std::string format_timestamp_local(int64_t unix_ms) {
  time_t secs = time_t(unix_ms / 1000);
  tm t{};
  localtime_s(&t, &secs);
  char buf[32];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour,
           t.tm_min, t.tm_sec);
  return buf;
}

}  // namespace macabea::app
