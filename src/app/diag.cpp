#include "app/diag.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <mutex>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "app/util.h"

namespace macabea::app::diag {
namespace {

constexpr uint64_t MAX_LOG_BYTES = 4ull << 20;
constexpr size_t KEEP_ERRORS = 20;

std::mutex g_mutex;
FILE* g_file = nullptr;
std::vector<std::string> g_errors;

bool dir_writable(const std::string& dir) {
  std::string probe = join_path(dir, ".macabea-write-probe");
  std::string err;
  if (!write_file_atomic(probe, "", &err)) return false;
  remove_file(probe);
  return true;
}

}  // namespace

std::string log_path() {
  std::string dir = exe_dir();
  if (!dir.empty() && make_dirs(dir) && dir_writable(dir)) return join_path(dir, "macabea.log");
  std::string fallback_dir = app_data_dir();
  make_dirs(fallback_dir);
  return join_path(fallback_dir, "macabea.log");
}

std::string timestamp_utc(uint64_t secs) {
  uint64_t days = secs / 86400;
  uint64_t rem = secs % 86400;
  uint64_t hour = rem / 3600, minute = (rem % 3600) / 60, second = rem % 60;
  // Civil date from days since 1970-01-01 (Howard Hinnant's algorithm).
  int64_t z = int64_t(days) + 719468;
  int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  uint64_t doe = uint64_t(z - era * 146097);
  uint64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t year = int64_t(yoe) + era * 400;
  uint64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  uint64_t mp = (5 * doy + 2) / 153;
  uint64_t day = doy - (153 * mp + 2) / 5 + 1;
  uint64_t month = mp < 10 ? mp + 3 : mp - 9;
  if (month <= 2) year += 1;
  char buf[40];
  std::snprintf(buf, sizeof(buf), "%04lld-%02llu-%02llu %02llu:%02llu:%02llu", (long long)year,
                (unsigned long long)month, (unsigned long long)day, (unsigned long long)hour,
                (unsigned long long)minute, (unsigned long long)second);
  return buf;
}

bool init(std::string* err) {
  std::lock_guard<std::mutex> lock(g_mutex);
  std::string path = log_path();
  std::error_code ec;
  auto u8 = [](const std::string& s) { return std::filesystem::u8path(s); };
  if (std::filesystem::is_regular_file(u8(path), ec)) {
    uintmax_t size = std::filesystem::file_size(u8(path), ec);
    if (!ec && size > MAX_LOG_BYTES) {
      std::filesystem::rename(u8(path), u8(path + ".old"), ec);
      if (ec) MoveFileExW(to_wide(path).c_str(), to_wide(path + ".old").c_str(), MOVEFILE_REPLACE_EXISTING);
    }
  }
  if (g_file) {
    std::fclose(g_file);
    g_file = nullptr;
  }
  g_file = _wfopen(to_wide(path).c_str(), L"ab");
  if (!g_file) {
    if (err) *err = "could not open log file " + path;
    return false;
  }
  return true;
}

void write(const char* level, const char* target, const std::string& message) {
  auto now = std::chrono::system_clock::now();
  uint64_t secs = uint64_t(std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count());
  std::string line = timestamp_utc(secs);
  line += " [";
  std::string lv(level);
  line += lv;
  while (line.size() < 26) line += ' ';
  line += "] ";
  line += target ? target : "";
  line += ": ";
  line += message;
  line += "\n";
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_file) {
    std::fwrite(line.data(), 1, line.size(), g_file);
    std::fflush(g_file);
  }
  if (lv == "ERROR") {
    g_errors.push_back(message);
    if (g_errors.size() > KEEP_ERRORS) g_errors.erase(g_errors.begin(), g_errors.begin() + (g_errors.size() - KEEP_ERRORS));
  }
}

std::vector<std::string> recent_errors() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_errors;
}

void clear_errors() {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_errors.clear();
}

}  // namespace macabea::app::diag
