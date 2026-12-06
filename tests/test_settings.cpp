#include <cstdio>
#include <fstream>
#include <string>

#include "core/settings.hpp"
#include "test_support.hpp"

using namespace es::core;

namespace {

std::string temp_path(const char* name) {
#ifdef _WIN32
    const char* dir = std::getenv("TEMP");
    return std::string(dir ? dir : ".") + "\\" + name;
#else
    return std::string("/tmp/") + name;
#endif
}

void test_json_mapping() {
    section("to_json / from_json");
    AppSettings s;
    s.home_color = "#10c600";
    s.weight_class = "285";
    s.background = 2;
    s.manual_mode = true;
    check(AppSettings::from_json(s.to_json()) == s, "round trip");
    check(s.to_json().find("homeColor") && s.to_json().find("sourceIp"), "QSettings key names");

    // What the old app's macOS store actually holds.
    LegacyValues legacy{
        {"background", 0LL}, {"fontFamily", std::string("Serpentine")}, {"homeColor", std::string("#10c600")},
        {"localNames", 1LL}, {"logo", 0LL},  {"manualMode", 1LL},  {"sendMode", 0LL},
        {"shotClock", 0LL},  {"showFouls", 1LL}, {"sourceIp", std::string("")}, {"weightClass", 100LL},
    };
    const AppSettings l = AppSettings::from_json(legacy_to_json(legacy));
    check(l.background == 0 && l.font_family == "Serpentine" && l.home_color == "#10c600", "strings and ints");
    check(l.local_names && !l.logo && l.manual_mode && !l.shot_clock && l.show_fouls, "numeric bools");
    check(l.source_ip.empty(), "empty string kept, not defaulted");
    check(l.weight_class == "100", "numeric weight class becomes text");
    check(l.home_name == "HOME" && l.opponent_color == "blue", "missing keys keep defaults");

    // Windows QSettings writes bools as text.
    LegacyValues win{{"logo", std::string("true")}, {"showFouls", std::string("false")}, {"background", std::string("2")}};
    const AppSettings w = AppSettings::from_json(legacy_to_json(win));
    check(w.logo && !w.show_fouls && w.background == 2, "text bools and ints");

    Json bad = Json::object();
    bad.set("background", 9);
    bad.set("homeName", 3.5);
    const AppSettings b = AppSettings::from_json(bad);
    check(b.background == 1 && b.home_name == "HOME", "out of range / wrong type keep defaults");
}

void test_file() {
    section("save / load");
    const std::string path = temp_path("everscore_test_settings.json");
    std::remove(path.c_str());
    AppSettings s;
    s.home_name = "Geoducks \xe2\x9c\xa8";
    s.opponent_logo = "/Users/x/logo.png";
    std::string err;
    check(save_settings(path, s, &err), "save: " + err);
    bool imported = true;
    check(load_settings(path, &imported) == s, "load what was saved");
    check(!imported, "no import when the file exists");

    {
        std::ofstream(path) << "{ not json";
    }
    check(load_settings(path) == AppSettings{}, "corrupt file -> defaults");
    std::remove(path.c_str());
}

}  // namespace

int main() {
    test_json_mapping();
    test_file();
    return finish("settings");
}
