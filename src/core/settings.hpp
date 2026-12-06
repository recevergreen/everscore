#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "core/json.hpp"

namespace es::core {

// The four sport modes, as the settings page's toggles order them. Each picks
// the score bug artwork and whether the small fouls/sets column shows.
enum class Sport { Soccer, Volleyball, Basketball, Wrestling };
const char* sport_key(Sport s);   // "soccer", ...
const char* sport_label(Sport s); // "Soccer", ...
std::optional<Sport> sport_from_key(std::string_view key);

// A saved matchup: both teams' look and the team-name font. Presets are
// shared by every sport.
struct Preset {
    std::string home_name, home_color, home_logo;
    std::string opponent_name, opponent_color, opponent_logo;
    std::string font_family;

    bool operator==(const Preset&) const = default;
    // How it's listed and matched: "Geoducks vs Saints".
    std::string label() const { return home_name + " vs " + opponent_name; }
};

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
    // The picture in the shot-clock box for every sport but basketball: the
    // Geoduck, or an image of the user's choosing.
    bool custom_logo = false;
    std::string custom_logo_file;  // file URL, like the team logos
    bool local_names = true;
    Sport sport = Sport::Basketball;
    std::vector<Preset> presets;
    bool manual_mode = false;
    // The scorer's table machine is the Windows one, so it sends by default.
#ifdef _WIN32
    bool send_mode = true;
#else
    bool send_mode = false;
#endif
    std::string source_ip;  // empty: accept any sender ("Empty = Auto")

    bool operator==(const AppSettings&) const = default;

    // Artwork index: 0 volleyball (soccer shares it), 1 basketball, 2 wrestling.
    int background_art() const;
    bool wrestling() const { return sport == Sport::Wrestling; }
    // Soccer covers the fouls/sets column; every other sport shows it (sets,
    // fouls, or the wrestling team score).
    bool shows_fouls() const { return sport != Sport::Soccer; }
    // Only basketball has a shot clock; other sports show the logo there.
    bool shows_shot_clock() const { return sport == Sport::Basketball; }

    // The current look as a preset, and applying one.
    Preset current_preset() const;
    void apply_preset(const Preset& p);
    // Saves the current look, replacing a preset with the same label.
    // Returns its index.
    std::size_t save_preset();
    // Index of the preset matching the current look exactly, or -1.
    int matching_preset() const;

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
