#include "core/scoreboard.hpp"

#include <algorithm>
#include <cctype>

namespace es::core {

namespace {
int clamp(int v, int lo, int hi) { return std::min(std::max(v, lo), hi); }
}  // namespace

void Scoreboard::set_home_score(int v) { home_score = clamp(v, 0, 999); }
void Scoreboard::set_visitor_score(int v) { visitor_score = clamp(v, 0, 999); }
void Scoreboard::set_home_fouls(int v) { home_fouls = clamp(v, 0, 99); }
void Scoreboard::set_visitor_fouls(int v) { visitor_fouls = clamp(v, 0, 99); }
void Scoreboard::set_period(int v) { period = clamp(v, 0, 9); }
void Scoreboard::set_shot(int v) { shot = clamp(v, 0, 99); }

ManualState Scoreboard::manual_state(const std::string& home_name, const std::string& opponent_name,
                                     const std::string& weight_class) const {
    ManualState m;
    m.home_score = home_score;
    m.visitor_score = visitor_score;
    m.shot = shot;
    m.home_fouls = home_fouls;
    m.visitor_fouls = visitor_fouls;
    m.period = period;
    m.clock_tenths = clock_tenths;
    m.home_name = home_name;
    m.opponent_name = opponent_name;
    m.weight_class = weight_class;
    return m;
}

void apply_update(Scoreboard& b, const ScoreUpdate& u, bool automatic) {
    b.set_home_score(u.home_score);
    b.set_visitor_score(u.visitor_score);
    // The shot clock digits took (shot // 10) % 10 and shot % 10 unclamped.
    b.shot = ((u.shot % 100) + 100) % 100;
    b.set_home_fouls(u.home_fouls);
    b.set_visitor_fouls(u.visitor_fouls);
    // The period digit was assigned directly; only its first digit arrives.
    b.period = u.period;
    if (u.clock_tenths) {
        int t = *u.clock_tenths;
        if (automatic) {
            b.clock_running = false;
            if (t <= 1) t = 0;
        }
        b.clock_tenths = std::min(t, 59999);
    }
}

std::optional<int> js_parse_int(std::string_view s) {
    std::size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    bool neg = false;
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) neg = s[i++] == '-';
    long v = 0;
    std::size_t digits = 0;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) {
        if (v < 1'000'000'000L) v = v * 10 + (s[i] - '0');
        ++i;
        ++digits;
    }
    if (digits == 0) return std::nullopt;
    return static_cast<int>(neg ? -v : v);
}

bool is_heavyweight(std::string_view w) {
    if (const auto n = js_parse_int(w); n && *n > 199) return true;
    std::size_t i = 0;
    while (i < w.size() && std::isspace(static_cast<unsigned char>(w[i]))) ++i;
    return i < w.size() && (w[i] == 'h' || w[i] == 'H');
}

int weight_class_number(std::string_view w) {
    const auto n = js_parse_int(w);
    if (!n || *n < 0) return 0;
    return std::min(*n, 999);
}

}  // namespace es::core
