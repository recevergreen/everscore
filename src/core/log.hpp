#pragma once

#include <string>

namespace es::core {

// Everything the app reports goes through log_line: to stdout, and to a log
// file once log_open has been called -- on Windows the app has no console, so
// the file is how a problem on another machine gets diagnosed. Lines are
// timestamped and flushed as written. Safe from any thread.
//
// log_open keeps the previous run's file as "<name>.previous<ext>".
void log_open(const std::string& path);
void log_close();
const std::string& log_path();

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 1, 2)))
#endif
void log_line(const char* fmt, ...);

}  // namespace es::core
