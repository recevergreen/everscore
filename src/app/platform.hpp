#pragma once

#include <string>

namespace es::app {

// Keeps the OS from throttling a live scoreboard: on macOS, opts out of App
// Nap (which would coalesce the 100 ms clock to ~1 Hz when the window is
// covered); on Windows, holds off idle sleep. Call once at startup.
void keep_awake();

// File of an installed font by PostScript name ("AppleSymbols"), or empty.
std::string system_font_path(const char* postscript_name);

// An installed family's file, for team names set in any font from the font
// picker. Fills the file and the face's family/style names (to find it in a
// collection); false when the family is not installed.
struct SystemFace {
    std::string path;
    std::string family;
    std::string style;
};
bool system_font_for_family(const std::string& family, bool bold, SystemFace* out);

}  // namespace es::app
