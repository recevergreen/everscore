#include "core/log.hpp"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <mutex>

namespace es::core {

namespace {

std::mutex g_mutex;
std::FILE* g_file = nullptr;
std::string g_path;

std::string timestamp() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const std::time_t t = system_clock::to_time_t(now);
    const int ms = static_cast<int>(duration_cast<milliseconds>(now.time_since_epoch()).count() % 1000);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[40];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d %02d:%02d:%02d.%03d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec, ms);
    return buf;
}

}  // namespace

void log_open(const std::string& path) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file) std::fclose(g_file);
    // Keep the previous run: "everscore.log" -> "everscore.previous.log".
    const auto dot = path.rfind('.');
    const std::string previous = dot == std::string::npos ? path + ".previous"
                                                          : path.substr(0, dot) + ".previous" + path.substr(dot);
    std::remove(previous.c_str());
    std::rename(path.c_str(), previous.c_str());
    g_file = std::fopen(path.c_str(), "w");
    g_path = g_file ? path : std::string();
}

void log_close() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file) std::fclose(g_file);
    g_file = nullptr;
}

const std::string& log_path() { return g_path; }

void log_line(const char* fmt, ...) {
    char msg[2048];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(msg, sizeof msg, fmt, args);
    va_end(args);
    // Callers may or may not end with a newline; write exactly one.
    std::size_t n = std::char_traits<char>::length(msg);
    while (n > 0 && (msg[n - 1] == '\n' || msg[n - 1] == '\r')) msg[--n] = '\0';

    const std::string ts = timestamp();
    std::lock_guard<std::mutex> lock(g_mutex);
    std::printf("%s\n", msg);
    std::fflush(stdout);
    if (g_file) {
        std::fprintf(g_file, "[%s] %s\n", ts.c_str(), msg);
        std::fflush(g_file);
    }
}

}  // namespace es::core
