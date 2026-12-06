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
    s.sport = Sport::Wrestling;
    s.home_name = "Geoducks";
    s.opponent_name = "Saints";
    s.save_preset();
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
    check(l.sport == Sport::Volleyball && l.font_family == "Serpentine" && l.home_color == "#10c600",
          "strings, and background 0 with fouls shown is volleyball");
    check(l.local_names && !l.custom_logo && l.manual_mode, "numeric bools");
    check(l.source_ip.empty(), "empty string kept, not defaulted");
    check(l.weight_class == "100", "numeric weight class becomes text");
    check(l.home_name == "HOME" && l.opponent_color == "blue", "missing keys keep defaults");

    // Windows QSettings writes bools as text.
    LegacyValues win{{"logo", std::string("true")}, {"showFouls", std::string("false")}, {"background", std::string("2")}};
    const AppSettings w = AppSettings::from_json(legacy_to_json(win));
    check(w.custom_logo && w.custom_logo_file.empty() && w.sport == Sport::Wrestling,
          "text bools; the old UEN logo switch becomes the custom logo; background 2 is wrestling");

    LegacyValues soccer{{"background", 1LL}, {"showFouls", 0LL}};
    check(AppSettings::from_json(legacy_to_json(soccer)).sport == Sport::Soccer, "fouls hidden was soccer");

    Json bad = Json::object();
    bad.set("background", 9);
    bad.set("homeName", 3.5);
    const AppSettings b = AppSettings::from_json(bad);
    check(b.sport == Sport::Basketball && b.home_name == "HOME", "out of range / wrong type keep defaults");

    section("sport modes");
    AppSettings m;
    m.sport = Sport::Soccer;
    check(m.background_art() == 0 && !m.shows_fouls(), "soccer: volleyball art, column covered");
    m.sport = Sport::Volleyball;
    check(m.background_art() == 0 && m.shows_fouls(), "volleyball: sets shown");
    m.sport = Sport::Basketball;
    check(m.background_art() == 1 && m.shows_fouls(), "basketball: fouls shown");
    m.sport = Sport::Wrestling;
    check(m.background_art() == 2 && m.shows_fouls() && m.wrestling(), "wrestling");
    for (Sport sp : {Sport::Soccer, Sport::Volleyball, Sport::Basketball, Sport::Wrestling}) {
        m.sport = sp;
        check(m.shows_shot_clock() == (sp == Sport::Basketball), std::string("shot clock only in basketball: ") + sport_key(sp));
    }
    m.custom_logo = true;
    m.custom_logo_file = "file:///x/partner.png";
    const AppSettings mr = AppSettings::from_json(m.to_json());
    check(mr.custom_logo && mr.custom_logo_file == "file:///x/partner.png", "custom logo round trip");
    Json sj = Json::object();
    sj.set("sport", "soccer");
    check(AppSettings::from_json(sj).sport == Sport::Soccer, "sport saved by name");

    section("presets");
    AppSettings p;
    p.home_name = "Geoducks";
    p.home_color = "#266726";
    p.opponent_name = "Saints";
    p.opponent_color = "gold";
    p.opponent_logo = "file:///x/saints.png";
    p.font_family = "Serpentine";
    check(p.save_preset() == 0 && p.presets.size() == 1, "save adds");
    check(p.presets[0].label() == "Geoducks vs Saints", "labelled by matchup");
    check(p.matching_preset() == 0, "current look matches it");
    p.opponent_color = "yellow";
    check(p.matching_preset() == -1, "edited look no longer matches");
    check(p.save_preset() == 0 && p.presets.size() == 1 && p.presets[0].opponent_color == "yellow",
          "saving the same matchup updates it");
    p.opponent_name = "Loggers";
    p.save_preset();
    check(p.presets.size() == 2, "a different matchup adds");
    p.apply_preset(p.presets[0]);
    check(p.opponent_name == "Saints" && p.opponent_color == "yellow" && p.font_family == "Serpentine" &&
              p.opponent_logo == "file:///x/saints.png" && p.home_color == "#266726",
          "applying restores both teams and the font");
    check(AppSettings::from_json(p.to_json()).presets == p.presets, "presets round trip");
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
