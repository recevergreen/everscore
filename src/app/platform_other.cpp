#include "app/platform.hpp"

#include <SDL3/SDL.h>

#include <cstring>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace es::app {

void keep_awake() {
#ifdef _WIN32
    // Like the macOS activity: no idle system sleep while the scoreboard
    // runs. The display may still sleep.
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
#endif
}

std::string system_font_path(const char* postscript_name) {
#ifdef _WIN32
    struct Known {
        const char* postscript;
        const char* file;
    };
    static const Known known[] = {{"SegoeUISymbol", "seguisym.ttf"}};
    const char* windir = SDL_getenv("WINDIR");
    for (const Known& k : known) {
        if (std::strcmp(k.postscript, postscript_name) != 0) continue;
        const std::string path = std::string(windir ? windir : "C:\\Windows") + "\\Fonts\\" + k.file;
        SDL_PathInfo info;
        if (SDL_GetPathInfo(path.c_str(), &info)) return path;
    }
#else
    (void)postscript_name;
#endif
    return {};
}

bool system_font_for_family(const std::string& family, bool bold, SystemFace* out) {
#ifdef _WIN32
    // The Fonts registry key maps "Arial Bold (TrueType)" to "arialbd.ttf";
    // per-user installs live under HKCU with full paths.
    const char* windir = SDL_getenv("WINDIR");
    const std::string font_dir = std::string(windir ? windir : "C:\\Windows") + "\\Fonts\\";
    const std::string names[] = {family + (bold ? " Bold" : "") + " (TrueType)", family + " (TrueType)",
                                 family + (bold ? " Bold" : "") + " (OpenType)", family + " (OpenType)"};
    const HKEY roots[] = {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE};
    for (const std::string& name : names) {
        for (HKEY root : roots) {
            char data[MAX_PATH];
            DWORD size = sizeof data;
            if (RegGetValueA(root, "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts", name.c_str(),
                             RRF_RT_REG_SZ, nullptr, data, &size) != ERROR_SUCCESS)
                continue;
            std::string file = data;
            out->path = (file.find('\\') == std::string::npos && file.find(':') == std::string::npos)
                            ? font_dir + file
                            : file;
            out->family = family;
            out->style = (bold && name.find(" Bold") != std::string::npos) ? "Bold" : "";
            return true;
        }
    }
#else
    (void)family;
    (void)bold;
    (void)out;
#endif
    return false;
}

}  // namespace es::app
