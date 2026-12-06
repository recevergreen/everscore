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
struct IntField { const char* key; int AppSettings::*member; };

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
};
constexpr BoolField kBools[] = {
    {"shotClock", &AppSettings::shot_clock},
    {"showFouls", &AppSettings::show_fouls},
    {"logo", &AppSettings::logo},
    {"localNames", &AppSettings::local_names},
    {"manualMode", &AppSettings::manual_mode},
    {"sendMode", &AppSettings::send_mode},
};
constexpr IntField kInts[] = {
    {"background", &AppSettings::background},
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

Json AppSettings::to_json() const {
    Json j = Json::object();
    for (const auto& f : kStrings) j.set(f.key, this->*f.member);
    for (const auto& f : kBools) j.set(f.key, this->*f.member);
    for (const auto& f : kInts) j.set(f.key, this->*f.member);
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
    for (const auto& f : kInts)
        if (const Json* v = j.find(f.key))
            if (auto x = loose_int(*v)) s.*f.member = *x;
    if (s.background < 0 || s.background > 2) s.background = 1;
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
    for (const auto& x : kInts) f(x.key);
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
