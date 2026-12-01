#include "log.hpp"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <set>

namespace ervroid::log {

static std::mutex g_mutex;
static FILE* g_file = nullptr;
static std::set<std::string> g_seen;

void open(const std::wstring& path) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file) fclose(g_file);
    g_file = _wfopen(path.c_str(), L"w");
}

static void write(const char* level, const char* fmt, va_list ap) {
    char buf[2048];
    vsnprintf(buf, sizeof(buf), fmt, ap);
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::lock_guard<std::mutex> lock(g_mutex);
    char line[2200];
    snprintf(line, sizeof(line), "[%02d:%02d:%02d.%03d] %s %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, level, buf);
    if (g_file) { fputs(line, g_file); fflush(g_file); }
    OutputDebugStringA(line);
}

#define ERVROID_LOG_FN(name, level) \
    void name(const char* fmt, ...) { va_list ap; va_start(ap, fmt); write(level, fmt, ap); va_end(ap); }
ERVROID_LOG_FN(info, "INFO ")
ERVROID_LOG_FN(warn, "WARN ")
ERVROID_LOG_FN(error, "ERROR")

void once(const std::string& key, const char* fmt, ...) {
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_seen.insert(key).second) return;
    }
    va_list ap;
    va_start(ap, fmt);
    write("WARN ", fmt, ap);
    va_end(ap);
}

}  // namespace ervroid::log
