// Diagnostics written to macabea.log next to the executable (or in the
// per-user configuration directory when that location is not writable).
// Recent error messages are also kept in memory.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace macabea::app::diag {

// Where the log file goes: beside the executable, else the per-user
// configuration directory.
std::string log_path();

// "YYYY-MM-DD HH:MM:SS" in UTC, from seconds since the Unix epoch.
std::string timestamp_utc(uint64_t unix_secs);

// Install the logger (rotating a log larger than 4 MiB to .log.old).
// Returns an error message on failure; the app still runs.
bool init(std::string* err = nullptr);

void write(const char* level, const char* target, const std::string& message);
inline void debug(const char* target, const std::string& m) { write("DEBUG", target, m); }
inline void info(const char* target, const std::string& m) { write("INFO", target, m); }
inline void warn(const char* target, const std::string& m) { write("WARN", target, m); }
inline void error(const char* target, const std::string& m) { write("ERROR", target, m); }

// The most recent error messages, oldest first.
std::vector<std::string> recent_errors();
void clear_errors();

}  // namespace macabea::app::diag
