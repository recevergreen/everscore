#include "core/game_packet.hpp"

#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>

namespace es::core {

PacketStamper::PacketStamper() {
    std::random_device rd;
    char buf[16];
    std::snprintf(buf, sizeof buf, "%08x", static_cast<unsigned>(rd()));
    session_id_ = buf;
}

std::string PacketStamper::finish(Json state, std::optional<double> now_unix) {
    const double now =
        now_unix ? *now_unix
                 : std::chrono::duration<double>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count();
    state.set("session_id", session_id_);
    state.set("seq", Json(next_seq_++));
    state.set("timestamp", Json(now));
    return state.dump();
}

Json serial_state_json(const BasketballState& s) {
    Json j = Json::object();
    j.set("home_score", s.home_score);
    j.set("visitor_score", s.visitor_score);
    j.set("home_timeouts", s.home_timeouts);
    j.set("visitor_timeouts", s.visitor_timeouts);
    j.set("clock", s.clock);
    j.set("shot", s.shot_reported ? Json(s.shot) : Json(0));
    j.set("period", s.period_reported ? Json(s.period) : Json(0));
    j.set("home_possesion", s.home_possession);
    j.set("visitor_possesion", s.visitor_possession);
    j.set("home_fouls", s.home_fouls);
    j.set("home_bonus", s.home_bonus);
    j.set("home_double_bonus", s.home_double_bonus);
    j.set("visitor_fouls", s.visitor_fouls);
    j.set("visitor_bonus", s.visitor_bonus);
    j.set("visitor_double_bonus", s.visitor_double_bonus);
    return j;
}

std::string format_clock(int tenths) {
    if (tenths < 0) tenths = 0;
    const int total_seconds = tenths / 10;
    char buf[32];
    if (tenths < 600) {
        std::snprintf(buf, sizeof buf, "%d.%d", total_seconds % 60, tenths % 10);
    } else {
        // Two minute digits on the scorebug, so minutes wrap at 100.
        std::snprintf(buf, sizeof buf, "%d:%02d", (total_seconds / 60) % 100, total_seconds % 60);
    }
    return buf;
}

Json manual_state_json(const ManualState& s) {
    Json j = Json::object();
    j.set("home_score", s.home_score);
    j.set("visitor_score", s.visitor_score);
    j.set("shot", s.shot);
    j.set("home_fouls", s.home_fouls);
    j.set("visitor_fouls", s.visitor_fouls);
    j.set("period", s.period);
    j.set("clock", format_clock(s.clock_tenths));
    j.set("home_name", s.home_name);
    j.set("opponent_name", s.opponent_name);
    j.set("weight_class", s.weight_class);
    return j;
}

int json_to_int(const Json* v, int fallback) {
    if (!v) return fallback;
    switch (v->type()) {
        case Json::Type::Bool: return v->as_bool() ? 1 : 0;
        case Json::Type::Int: {
            const auto i = v->as_int();
            if (i > 1'000'000'000 || i < -1'000'000'000) return fallback;
            return static_cast<int>(i);
        }
        case Json::Type::Double: {
            const double d = v->as_double();
            if (!std::isfinite(d) || std::fabs(d) > 1e9) return fallback;
            return static_cast<int>(std::trunc(d));
        }
        case Json::Type::String: {
            // int("1_000") is legal Python; underscores between digits only.
            std::string t;
            const std::string& s = v->as_string();
            for (std::size_t i = 0; i < s.size(); ++i) {
                const bool between = i > 0 && i + 1 < s.size() &&
                                     std::isdigit(static_cast<unsigned char>(s[i - 1])) &&
                                     std::isdigit(static_cast<unsigned char>(s[i + 1]));
                if (s[i] == '_' && between) continue;
                t += s[i];
            }
            return parse_field_int(t).value_or(fallback);
        }
        default: return fallback;
    }
}

int parse_clock_tenths(std::string_view clock) {
    auto to_int = [](std::string_view s) {
        const Json j{std::string(s)};
        return json_to_int(&j);
    };
    int tenths = 0;
    if (const auto dot = clock.find('.'); dot != std::string_view::npos) {
        const std::string_view frac = clock.substr(dot + 1);
        tenths = to_int(clock.substr(0, dot)) * 10 + (frac.empty() ? 0 : to_int(frac.substr(0, 1)));
    } else if (const auto colon = clock.find(':'); colon != std::string_view::npos) {
        tenths = (to_int(clock.substr(0, colon)) * 60 + to_int(clock.substr(colon + 1))) * 10;
    }
    return tenths < 0 ? 0 : tenths;
}

namespace {

// str(value) for the period, reduced to what matters: its first digit.
int first_digit_of(const Json* v) {
    if (!v || v->is_null() || v->is_bool()) return 0;  // "None", "True", "False"
    const std::string text = v->is_string() ? v->as_string() : v->dump();
    for (char c : text)
        if (c >= '0' && c <= '9') return c - '0';
    return 0;
}

std::optional<std::string> string_member(const Json& packet, const char* key) {
    const Json* v = packet.find(key);
    if (v && v->is_string()) return v->as_string();
    return std::nullopt;
}

}  // namespace

ScoreUpdate decode_update(const Json& p) {
    ScoreUpdate u;
    u.home_score = json_to_int(p.find("home_score"));
    u.visitor_score = json_to_int(p.find("visitor_score"));
    u.shot = json_to_int(p.find("shot"));
    u.home_fouls = json_to_int(p.find("home_fouls"));
    u.visitor_fouls = json_to_int(p.find("visitor_fouls"));
    u.period = first_digit_of(p.find("period"));
    const Json* clock = p.find("clock");
    if (!clock) {
        u.clock_tenths = 0;
    } else if (clock->is_string()) {
        u.clock_tenths = parse_clock_tenths(clock->as_string());
    }
    u.home_name = string_member(p, "home_name");
    u.opponent_name = string_member(p, "opponent_name");
    u.weight_class = string_member(p, "weight_class");
    return u;
}

std::string subscribe_payload() { return R"(["everscore-subscribe", 1])"; }

bool is_subscribe(std::string_view payload) {
    // Cheap reject first: game-state packets are objects.
    std::size_t i = 0;
    while (i < payload.size() && (payload[i] == ' ' || payload[i] == '\n' || payload[i] == '\r' || payload[i] == '\t')) ++i;
    if (i >= payload.size() || payload[i] != '[') return false;
    const auto j = Json::parse(payload);
    return j && j->is_array() && !j->items().empty() && j->items()[0].is_string() &&
           j->items()[0].as_string() == "everscore-subscribe";
}

SequenceFilter::Verdict SequenceFilter::check(const std::string& ip, const Json& packet) {
    const Json* session = packet.find("session_id");
    const Json* seq = packet.find("seq");
    if (!session || session->is_null() || !seq || !seq->is_number()) return Verdict::Accept;

    const std::string sid = session->is_string() ? session->as_string() : session->dump();
    const std::int64_t n = seq->is_int() ? seq->as_int() : static_cast<std::int64_t>(seq->as_double());

    auto it = last_.find(ip);
    if (it != last_.end() && it->second.session == sid) {
        if (n <= it->second.seq) return Verdict::Stale;
        it->second.seq = n;
        return Verdict::Accept;
    }
    last_[ip] = Last{sid, n};
    return Verdict::AcceptNewSession;
}

}  // namespace es::core
