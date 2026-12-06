#pragma once

#include <map>
#include <optional>
#include <string>
#include <variant>

#include "core/json.hpp"

namespace es::core {

// The persisted settings, with the defaults the Python app used. Stored as a
// JSON object in the per-user preferences directory the frontend chooses.
struct AppSettings {
    std::string home_color = "red";
    std::string opponent_color = "blue";
    std::string home_logo;
    std::string opponent_logo;
    std::string home_name = "HOME";
    std::string opponent_name = "GUEST";
    std::string font_family;
    std::string weight_class;
    bool shot_clock = true;
    bool show_fouls = true;
    bool logo = false;
    bool local_names = true;
    int background = 1;  // 0 volleyball, 1 basketball, 2 wrestling
    bool manual_mode = false;
    // The scorer's table machine is the Windows one, so it sends by default.
#ifdef _WIN32
    bool send_mode = true;
#else
    bool send_mode = false;
#endif
    std::string source_ip;  // empty: accept any sender ("Empty = Auto")

    bool operator==(const AppSettings&) const = default;

    // The keys are the Python app's QSettings keys ("homeColor", ...), so a
    // value imported from it and one saved here mean the same thing.
    Json to_json() const;
    // Starts from the defaults; keys that are missing or the wrong type keep
    // them. Accepts the loose types QSettings stored (bools as "true"/1,
    // numbers as text) as well as strict ones.
    static AppSettings from_json(const Json& j);
};

// A raw value from the old app's store, before typing.
using LegacyValue = std::variant<std::string, long long, bool>;
using LegacyValues = std::map<std::string, LegacyValue>;

// Reads the Python app's QSettings ("The Evergreen State College" /
// "everscore"): the com.the-evergreen-state-college.everscore preferences
// domain on macOS, HKCU\Software\The Evergreen State College\everscore on
// Windows. Empty when there is none (or on other platforms).
LegacyValues read_legacy_settings();
Json legacy_to_json(const LegacyValues& values);

// Loads `path`. When the file does not exist yet, imports the old app's
// settings (if any) and writes them to `path` so the import happens once.
// `imported` reports whether that happened.
AppSettings load_settings(const std::string& path, bool* imported = nullptr);

// Atomic: writes a sibling temp file and renames it over `path`.
bool save_settings(const std::string& path, const AppSettings& s, std::string* error = nullptr);

}  // namespace es::core
