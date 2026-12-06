#include <cstdio>

#include "app/dialogs.hpp"

namespace es::app {

std::string path_to_file_url(const std::string& path) {
    std::string p = path;
#ifdef _WIN32
    for (char& c : p)
        if (c == '\\') c = '/';
    if (p.size() > 1 && p[1] == ':') p = "/" + p;  // C:/x -> /C:/x
#endif
    std::string out = "file://";
    for (unsigned char c : p) {
        const bool keep = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                          c == '/' || c == '-' || c == '_' || c == '.' || c == '~' || c == ':';
        if (keep) {
            out += static_cast<char>(c);
        } else {
            char buf[4];
            std::snprintf(buf, sizeof buf, "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

}  // namespace es::app
