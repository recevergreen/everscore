#include "core/settings.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

#include "core/daktronics.hpp"  // parse_field_int

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace es::core {

namespace {

struct StringField { const char* key; std::string AppSettings::*member; };
struct BoolField { const char* key; bool AppSettings::*member; };

constexpr StringField kStrings[] = {
    {"homeColor", &AppSettings::home_color},
    {"opponentColor", &AppSettings::opponent_color},
    {"homeLogo", &AppSettings::home_logo},
    {"opponentLogo", &AppSettings::opponent_logo},
    {"homeName", &AppSettings::home_name},
    {"opponentName", &AppSettings::opponent_name},
    {"fontFamily", &AppSettings::font_family},
    {"weightClass", &AppSettings::weight_class},
    {"sourceIp", &AppSettings::source_ip},
    {"customLogoFile", &AppSettings::custom_logo_file},
};
constexpr BoolField kBools[] = {
    {"customLogo", &AppSettings::custom_logo},
    {"localNames", &AppSettings::local_names},
    {"manualMode", &AppSettings::manual_mode},
    {"sendMode", &AppSettings::send_mode},
};
// Read only, from older settings: the artwork index (0 volleyball,
// 1 basketball, 2 wrestling), the fouls switch, and the logo switch (on meant
// the UEN logo, which became the custom logo).
constexpr const char* kLegacyKeys[] = {"background", "showFouls", "logo"};

struct PresetField { const char* key; std::string Preset::*member; };
constexpr PresetField kPresetFields[] = {
    {"homeName", &Preset::home_name},         {"homeColor", &Preset::home_color},
    {"homeLogo", &Preset::home_logo},         {"opponentName", &Preset::opponent_name},
    {"opponentColor", &Preset::opponent_color}, {"opponentLogo", &Preset::opponent_logo},
    {"fontFamily", &Preset::font_family},
};

std::optional<bool> loose_bool(const Json& v) {
    if (v.is_bool()) return v.as_bool();
    if (v.is_number()) return v.as_double() != 0.0;
    if (v.is_string()) {
        if (v.as_string() == "true" || v.as_string() == "1") return true;
        if (v.as_string() == "false" || v.as_string() == "0") return false;
    }
    return std::nullopt;
}

std::optional<int> loose_int(const Json& v) {
    if (v.is_int()) return static_cast<int>(v.as_int());
    if (v.is_number()) return static_cast<int>(v.as_double());
    if (v.is_string()) return parse_field_int(v.as_string());
    return std::nullopt;
}

std::optional<std::string> loose_string(const Json& v) {
    if (v.is_string()) return v.as_string();
    if (v.is_int()) return std::to_string(v.as_int());  // weightClass = 100
    return std::nullopt;
}

}  // namespace

const char* sport_key(Sport s) {
    switch (s) {
        case Sport::Soccer: return "soccer";
        case Sport::Volleyball: return "volleyball";
        case Sport::Basketball: return "basketball";
        case Sport::Wrestling: return "wrestling";
    }
    return "basketball";
}

const char* sport_label(Sport s) {
    switch (s) {
        case Sport::Soccer: return "Soccer";
        case Sport::Volleyball: return "Volleyball";
        case Sport::Basketball: return "Basketball";
        case Sport::Wrestling: return "Wrestling";
    }
    return "Basketball";
}

std::optional<Sport> sport_from_key(std::string_view key) {
    for (Sport s : {Sport::Soccer, Sport::Volleyball, Sport::Basketball, Sport::Wrestling})
        if (key == sport_key(s)) return s;
    return std::nullopt;
}

int AppSettings::background_art() const {
    switch (sport) {
        case Sport::Soccer:
        case Sport::Volleyball: return 0;
        case Sport::Basketball: return 1;
        case Sport::Wrestling: return 2;
    }
    return 1;
}

Preset AppSettings::current_preset() const {
    return {home_name, home_color, home_logo, opponent_name, opponent_color, opponent_logo, font_family};
}

void AppSettings::apply_preset(const Preset& p) {
    home_name = p.home_name;
    home_color = p.home_color;
    home_logo = p.home_logo;
    opponent_name = p.opponent_name;
    opponent_color = p.opponent_color;
    opponent_logo = p.opponent_logo;
    font_family = p.font_family;
}

std::size_t AppSettings::save_preset() {
    const Preset p = current_preset();
    for (std::size_t i = 0; i < presets.size(); ++i) {
        if (presets[i].label() == p.label()) {
            presets[i] = p;
            return i;
        }
    }
    presets.push_back(p);
    return presets.size() - 1;
}

int AppSettings::matching_preset() const {
    const Preset p = current_preset();
    for (std::size_t i = 0; i < presets.size(); ++i)
        if (presets[i] == p) return static_cast<int>(i);
    return -1;
}

Json AppSettings::to_json() const {
    Json j = Json::object();
    for (const auto& f : kStrings) j.set(f.key, this->*f.member);
    for (const auto& f : kBools) j.set(f.key, this->*f.member);
    j.set("sport", sport_key(sport));
    Json list = Json::array();
    for (const Preset& p : presets) {
        Json o = Json::object();
        for (const auto& f : kPresetFields) o.set(f.key, p.*f.member);
        list.push_back(std::move(o));
    }
    j.set("presets", std::move(list));
    return j;
}

AppSettings AppSettings::from_json(const Json& j) {
    AppSettings s;
    if (!j.is_object()) return s;
    for (const auto& f : kStrings)
        if (const Json* v = j.find(f.key))
            if (auto x = loose_string(*v)) s.*f.member = *x;
    for (const auto& f : kBools)
        if (const Json* v = j.find(f.key))
            if (auto x = loose_bool(*v)) s.*f.member = *x;
    const Json* sport = j.find("sport");
    if (sport && sport->is_string() && sport_from_key(sport->as_string())) {
        s.sport = *sport_from_key(sport->as_string());
    } else {
        // Older settings: the artwork index, with the fouls switch off on
        // the non-wrestling artwork meaning soccer.
        int art = 1;
        if (const Json* v = j.find("background"))
            if (auto x = loose_int(*v); x && *x >= 0 && *x <= 2) art = *x;
        bool fouls = true;
        if (const Json* v = j.find("showFouls"))
            if (auto x = loose_bool(*v)) fouls = *x;
        s.sport = art == 2 ? Sport::Wrestling : !fouls ? Sport::Soccer : art == 0 ? Sport::Volleyball : Sport::Basketball;
    }
    if (!j.find("customLogo"))
        if (const Json* v = j.find("logo"))
            if (auto x = loose_bool(*v)) s.custom_logo = *x;
    if (const Json* list = j.find("presets"); list && list->is_array()) {
        for (const Json& item : list->items()) {
            if (!item.is_object()) continue;
            Preset p;
            for (const auto& f : kPresetFields)
                if (const Json* v = item.find(f.key); v && v->is_string()) p.*f.member = v->as_string();
            s.presets.push_back(std::move(p));
        }
    }
    return s;
}

Json legacy_to_json(const LegacyValues& values) {
    Json j = Json::object();
    for (const auto& [k, v] : values) {
        if (const auto* s = std::get_if<std::string>(&v)) j.set(k, *s);
        else if (const auto* n = std::get_if<long long>(&v)) j.set(k, Json(static_cast<std::int64_t>(*n)));
        else if (const auto* b = std::get_if<bool>(&v)) j.set(k, *b);
    }
    return j;
}

// ---------------------------------------------------------------------------
// Legacy store
// ---------------------------------------------------------------------------

namespace {

template <typename F>
void for_each_key(F&& f) {
    for (const auto& x : kStrings) f(x.key);
    for (const auto& x : kBools) f(x.key);
    for (const char* k : kLegacyKeys) f(k);
}

}  // namespace

#if defined(__APPLE__)

LegacyValues read_legacy_settings() {
    LegacyValues out;
    const CFStringRef app = CFSTR("com.the-evergreen-state-college.everscore");
    for_each_key([&](const char* key) {
        CFStringRef k = CFStringCreateWithCString(nullptr, key, kCFStringEncodingUTF8);
        CFPropertyListRef v = CFPreferencesCopyAppValue(k, app);
        CFRelease(k);
        if (!v) return;
        const CFTypeID t = CFGetTypeID(v);
        if (t == CFStringGetTypeID()) {
            char buf[2048];
            if (CFStringGetCString(static_cast<CFStringRef>(v), buf, sizeof buf, kCFStringEncodingUTF8))
                out[key] = std::string(buf);
        } else if (t == CFBooleanGetTypeID()) {
            out[key] = CFBooleanGetValue(static_cast<CFBooleanRef>(v)) != 0;
        } else if (t == CFNumberGetTypeID()) {
            long long n = 0;
            CFNumberGetValue(static_cast<CFNumberRef>(v), kCFNumberLongLongType, &n);
            out[key] = n;
        }
        CFRelease(v);
    });
    return out;
}

#elif defined(_WIN32)

LegacyValues read_legacy_settings() {
    LegacyValues out;
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\The Evergreen State College\\everscore", 0,
                      KEY_READ, &key) != ERROR_SUCCESS)
        return out;
    for_each_key([&](const char* name) {
        wchar_t wname[64];
        MultiByteToWideChar(CP_UTF8, 0, name, -1, wname, 64);
        DWORD type = 0;
        BYTE data[4096];
        DWORD size = sizeof data - sizeof(wchar_t);
        if (RegQueryValueExW(key, wname, nullptr, &type, data, &size) != ERROR_SUCCESS) return;
        if (type == REG_DWORD && size == sizeof(DWORD)) {
            DWORD n;
            std::memcpy(&n, data, sizeof n);
            out[name] = static_cast<long long>(n);
        } else if (type == REG_QWORD && size == 8) {
            long long n;
            std::memcpy(&n, data, sizeof n);
            out[name] = n;
        } else if (type == REG_SZ || type == REG_EXPAND_SZ) {
            data[size] = 0;
            data[size + 1] = 0;
            const auto* w = reinterpret_cast<const wchar_t*>(data);
            const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
            std::string s(static_cast<std::size_t>(n > 0 ? n - 1 : 0), '\0');
            if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
            out[name] = s;
        }
    });
    RegCloseKey(key);
    return out;
}

#else

LegacyValues read_legacy_settings() { return {}; }

#endif

// ---------------------------------------------------------------------------
// File I/O
// ---------------------------------------------------------------------------

AppSettings load_settings(const std::string& path, bool* imported) {
    if (imported) *imported = false;
    std::ifstream in(path, std::ios::binary);
    if (in) {
        std::stringstream ss;
        ss << in.rdbuf();
        if (auto j = Json::parse(ss.str())) return AppSettings::from_json(*j);
        // A corrupt file falls back to defaults rather than re-importing:
        // the user has already moved on from the old app.
        return AppSettings{};
    }
    const LegacyValues legacy = read_legacy_settings();
    AppSettings s = AppSettings::from_json(legacy_to_json(legacy));
    if (!legacy.empty()) {
        if (imported) *imported = true;
        save_settings(path, s);
    }
    return s;
}

bool save_settings(const std::string& path, const AppSettings& s, std::string* error) {
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (error) *error = "cannot write " + tmp;
            return false;
        }
        out << s.to_json().dump() << '\n';
        if (!out.flush()) {
            if (error) *error = "write failed: " + tmp;
            return false;
        }
    }
#ifdef _WIN32
    if (!MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
#else
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
#endif
        if (error) *error = "cannot replace " + path;
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

}  // namespace es::core
