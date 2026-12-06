#include "core/game_packet.hpp"
#include "test_support.hpp"

using namespace es::core;

namespace {

Json parse(const std::string& s) { return Json::parse(s).value_or(Json()); }

void test_stamper() {
    section("stamper");
    PacketStamper a;
    check(a.session_id().size() == 8, "8-char session id");
    PacketStamper st("abcd1234");
    const std::string p0 = st.finish(Json::object(), 100.5);
    const std::string p1 = st.finish(Json::object(), 101.0);
    check(p0 == R"({"session_id": "abcd1234", "seq": 0, "timestamp": 100.5})", "first packet: " + p0);
    check(parse(p1).find("seq")->as_int() == 1, "seq counts up");
}

void test_serial_json() {
    section("serial state wire format");
    BasketballState s;
    const std::string initial = serial_state_json(s).dump();
    check(initial ==
              R"({"home_score": 0, "visitor_score": 0, "home_timeouts": 0, "visitor_timeouts": 0, "clock": "0:00", "shot": 0, "period": 0, "home_possesion": false, "visitor_possesion": false, "home_fouls": 0, "home_bonus": false, "home_double_bonus": false, "visitor_fouls": 0, "visitor_bonus": false, "visitor_double_bonus": false})",
          "initial state matches the Python library's dict: " + initial);
    s.shot = "24  ";
    s.shot_reported = true;
    s.period = " 2nd";
    s.period_reported = true;
    const Json j = serial_state_json(s);
    check(j.find("shot")->as_string() == "24  " && j.find("period")->as_string() == " 2nd",
          "reported shot/period are text");
}

void test_clock_text() {
    section("format_clock / parse_clock_tenths");
    check(format_clock(0) == "0.0", "zero is fast format");
    check(format_clock(599) == "59.9", "just under a minute");
    check(format_clock(600) == "1:00", "one minute");
    check(format_clock(12 * 600 + 345) == "12:34", "12:34");
    check(format_clock(59999) == "99:59", "count-up cap");

    check(parse_clock_tenths("12:34") == 7540, "mm:ss");
    check(parse_clock_tenths("45.6") == 456, "ss.t");
    check(parse_clock_tenths("45.67") == 456, "only first fractional digit");
    check(parse_clock_tenths("45.") == 450, "empty fraction");
    check(parse_clock_tenths("0:00") == 0, "zero");
    check(parse_clock_tenths("") == 0, "empty");
    check(parse_clock_tenths("-1:00") == 0, "never negative");
    check(parse_clock_tenths("1:2:3") == 600, "junk seconds are 0 like int() failing");
    for (int t : {0, 5, 599, 600, 601, 7540, 59990})
        check(parse_clock_tenths(format_clock(t)) == t - (t >= 600 ? t % 10 : 0),
              "round trip " + std::to_string(t));
}

void test_decode() {
    section("decode_update");
    auto u = decode_update(parse(
        R"({"home_score": 45, "visitor_score": "101", "shot": "24  ", "home_fouls": 4.9, "visitor_fouls": true,
            "period": " 2nd", "clock": "45.6", "home_name": "Geoducks", "weight_class": "HWT"})"));
    check(u.home_score == 45 && u.visitor_score == 101, "int and numeric text");
    check(u.shot == 24, "shot text with trailing spaces");
    check(u.home_fouls == 4 && u.visitor_fouls == 1, "float truncates, bool is 0/1");
    check(u.period == 2, "period first digit");
    check(u.clock_tenths == 456, "clock");
    check(u.home_name == "Geoducks" && !u.opponent_name && u.weight_class == "HWT", "names only when present");

    auto e = decode_update(parse(R"({"shot": "", "period": null, "home_score": [1], "visitor_score": "1_000"})"));
    check(e.shot == 0 && e.period == 0 && e.home_score == 0, "junk is 0");
    check(e.visitor_score == 1000, "underscore digits like int()");
    check(e.clock_tenths == 0, "missing clock is 0:00");

    auto n = decode_update(parse(R"({"clock": 12, "period": 10})"));
    check(!n.clock_tenths, "non-text clock leaves the clock alone");
    check(n.period == 1, "period 10 -> first digit 1");

    // Manual packets decode back to what was sent.
    ManualState m;
    m.home_score = 7;
    m.visitor_score = 99;
    m.shot = 14;
    m.home_fouls = 3;
    m.visitor_fouls = 12;
    m.period = 3;
    m.clock_tenths = 4 * 600 + 205;
    m.home_name = "HOME";
    m.opponent_name = "GUEST";
    m.weight_class = "184";
    auto r = decode_update(manual_state_json(m));
    check(r.home_score == 7 && r.visitor_score == 99 && r.shot == 14 && r.home_fouls == 3 &&
              r.visitor_fouls == 12 && r.period == 3 && r.clock_tenths == 4 * 600 + 200,
          "manual round trip (clock to the second above a minute)");
    check(r.weight_class == "184", "weight class");
}

void test_sequence() {
    section("sequence filter");
    SequenceFilter f;
    using V = SequenceFilter::Verdict;
    auto pkt = [](const char* sid, int seq) {
        Json j = Json::object();
        j.set("session_id", sid);
        j.set("seq", seq);
        return j;
    };
    check(f.check("10.0.0.2", pkt("aaaa", 0)) == V::AcceptNewSession, "first packet opens session");
    check(f.check("10.0.0.2", pkt("aaaa", 1)) == V::Accept, "next seq");
    check(f.check("10.0.0.2", pkt("aaaa", 1)) == V::Stale, "duplicate");
    check(f.check("10.0.0.2", pkt("aaaa", 0)) == V::Stale, "out of order");
    check(f.check("10.0.0.3", pkt("aaaa", 0)) == V::AcceptNewSession, "per address");
    check(f.check("10.0.0.2", pkt("bbbb", 0)) == V::AcceptNewSession, "restart resets");
    check(f.check("10.0.0.2", Json::object()) == V::Accept, "unstamped packets always pass");
}

void test_subscribe() {
    section("subscribe message");
    check(is_subscribe(subscribe_payload()), "round trip");
    check(is_subscribe(R"(  ["everscore-subscribe", 2])"), "future versions too");
    check(!is_subscribe(R"({"home_score": 1})"), "game state is not a subscription");
    check(!is_subscribe("[1, 2]") && !is_subscribe("[") && !is_subscribe(""), "other lists and junk");
    // The Python receiver ignores anything that isn't a JSON object.
    const auto j = Json::parse(subscribe_payload());
    check(j && !j->is_object(), "not an object, so old receivers skip it");
}

}  // namespace

int main() {
    test_stamper();
    test_serial_json();
    test_clock_text();
    test_decode();
    test_sequence();
    test_subscribe();
    return finish("game_packet");
}
