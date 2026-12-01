#pragma once
#include <string>

namespace ervroid::log {
void open(const std::wstring& path);
void info(const char* fmt, ...);
void warn(const char* fmt, ...);
void error(const char* fmt, ...);
// Logs a message only the first time `key` is seen (for per-frame failures).
void once(const std::string& key, const char* fmt, ...);
}  // namespace ervroid::log
