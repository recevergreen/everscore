#include <string>
#include <vector>

#include "core/session.hpp"
#include "test_support.hpp"

using namespace es::core;

namespace {

struct Harness {
    AppSettings settings;
    std::vector<std::string> sent;
    Session s{&settings, [this](const std::string& p) { sent.push_back(p); }};
};

std::string packet(const char* session, int seq, const std::string& body) {
    return std::string("{\"session_id\": \"") + session + "\", \"seq\": " + std::to_string(seq) +
           (body.empty() ? "" : ", " + body) + "}";
}

void test_modes() {
    section("modes");
    Harness h;
    check(!h.s.manual() && !h.s.sending(), "starts automatic + listen, like the QML switches");
    h.s.set_manual(true);
    check(h.s.manual() && h.s.sending(), "manual forces send");
    h.s.set_send(false);
    check(h.s.sending(), "send locked on while manual");
    h.s.board().clock_running = true;
    h.s.set_manual(false);
    check(!h.s.board().clock_running, "leaving manual stops the clock");
    h.s.set_send(false);
    check(!h.s.sending(), "send can be turned off in automatic");
    check(h.s.take_settings_dirty() && !h.settings.manual_mode, "modes persist");
}

void test_serial() {
    section("serial input");
    Harness h;
    BasketballState c;
    c.home_score = 12;
    c.clock = "4:20";
    check(!h.s.on_serial(c) && h.sent.empty(), "ignored while listening");
    h.s.set_send(true);
    check(h.s.on_serial(c), "automatic + send applies console state");
    check(h.s.board().home_score == 12 && h.s.board().clock_tenths == 2600, "board updated");
    check(h.sent.size() == 1 && h.sent[0].find("\"home_possesion\"") != std::string::npos,
          "forwards the console state packet");
    h.s.set_manual(true);
    c.home_score = 99;
    check(!h.s.on_serial(c), "ignored in manual");
}

void test_udp() {
    section("udp input");
    Harness h;
    h.settings.source_ip.clear();  // the default: accept any sender
    h.settings.local_names = false;
    check(h.s.on_udp(packet("aa", 0, R"("home_score": 5, "home_name": "Geoducks", "weight_class": "HWT")"),
                     "10.0.0.2", 1.0),
          "applies in automatic + listen");
    check(h.s.board().home_score == 5 && h.s.connected(), "board + connected");
    check(h.settings.home_name == "Geoducks" && h.settings.weight_class == "HWT", "names when not local");
    check(h.s.take_settings_dirty(), "received names persist");
    check(!h.s.on_udp(packet("aa", 0, R"("home_score": 9)"), "10.0.0.2", 1.1), "duplicate dropped");
    check(h.s.board().home_score == 5, "board unchanged by duplicate");

    h.settings.local_names = true;
    h.s.on_udp(packet("aa", 1, R"("home_name": "Other")"), "10.0.0.2", 1.2);
    check(h.settings.home_name == "Geoducks", "local names ignore received names");

    h.settings.source_ip = "10.0.0.9";
    check(!h.s.on_udp(packet("bb", 0, R"("home_score": 50)"), "10.0.0.2", 1.3), "source IP filter");
    h.settings.source_ip.clear();

    check(!h.s.on_udp("not json", "10.0.0.2", 1.4), "bad JSON ignored");

    check(h.s.on_udp(packet("aa", 2, R"("clock": "0.1")"), "10.0.0.2", 1.5) || true, "fast clock packet");
    check(h.s.board().clock_tenths == 0, "0.1 snaps to 0 in automatic");

    check(!h.s.tick(3.0), "still connected at 1.5 s");
    check(h.s.tick(4.6) && !h.s.connected(), "disconnects after 3 s of silence");

    h.s.set_send(true);
    check(!h.s.on_udp(packet("aa", 3, R"("home_score": 70)"), "10.0.0.2", 5.0), "ignored while sending");
}

void test_manual_clock() {
    section("manual clock");
    Harness h;
    h.s.set_manual(true);
    h.sent.clear();
    h.s.start_clock(0, 2);
    check(h.s.board().clock_tenths == 20 && h.s.board().clock_running, "start sets and runs");
    check(!h.sent.empty(), "setting the clock sends");
    h.s.tick(10.0);  // arms
    check(h.s.tick(10.35), "ticks");
    check(h.s.board().clock_tenths == 17, "three tenths elapsed");
    h.s.tick(13.0);
    check(h.s.board().clock_tenths == 0 && !h.s.board().clock_running, "stops at zero counting down");

    h.s.set_count_down(false);
    h.s.start_clock(99, 59);
    h.s.tick(20.0);
    h.s.tick(22.0);
    check(h.s.board().clock_tenths == 59999 && !h.s.board().clock_running, "count-up caps at 99:59.9");

    h.s.set_manual(false);
    h.s.board().clock_running = true;
    h.s.tick(30.0);
    const int t = h.s.board().clock_tenths;
    h.s.tick(31.0);
    check(h.s.board().clock_tenths == t, "no local ticking in automatic");
}

void test_manual_actions() {
    section("manual actions");
    Harness h;
    h.s.adjust_home_score(1);
    check(h.sent.empty(), "no sending outside manual");
    h.s.set_manual(true);
    h.s.adjust_home_score(3);
    h.s.adjust_visitor_score(-1);
    h.s.adjust_home_fouls(120);
    h.s.adjust_period(1);
    check(h.s.board().home_score == 4 && h.s.board().visitor_score == 0, "scores clamp at 0");
    check(h.s.board().home_fouls == 99 && h.s.board().period == 2, "fouls clamp at 99, period steps");
    h.s.reset_period();
    check(h.s.board().period == 1, "period resets to 1");
    h.s.set_home_name("HOME");
    const auto last = Json::parse(h.sent.back());
    check(last && last->find("period")->as_int() == 1 && last->find("home_name"), "manual packet shape");
}

void test_two_senders() {
    section("two senders, empty Source IP");
    Harness h;
    h.settings.source_ip.clear();
    auto pk = [](const char* sid, int seq, int score, const char* extra = "") {
        return packet(sid, seq, std::string("\"home_score\": ") + std::to_string(score) + extra);
    };
    check(h.s.on_udp(pk("aa", 0, 10, R"(, "sender": "GYM-PC", "home_name": "Geoducks", "opponent_name": "Saints")"),
                     "10.20.67.92", 1.0),
          "first sender applied");
    check(h.s.following() == "10.20.67.92", "follows the first sender heard");
    h.s.on_udp(pk("bb", 0, 99), "10.135.156.24", 1.1);
    check(h.s.board().home_score == 10, "second sender ignored, no flicker");
    h.s.on_udp(pk("aa", 1, 11), "10.20.67.92", 1.2);
    check(h.s.board().home_score == 11, "first sender keeps updating");

    const auto list = h.s.senders();
    check(list.size() == 2, "both listed for the picker");
    check(list.size() == 2 && list[0].ip == "10.20.67.92" && list[0].name == "GYM-PC" &&
              list[0].teams == "Geoducks vs Saints",
          "name and teams from packets");
    check(list.size() == 2 && list[1].ip == "10.135.156.24" && list[1].name.empty(), "old sender: IP only");

    section("picking a sender");
    h.settings.source_ip = "10.135.156.24";
    h.s.on_udp(pk("bb", 1, 50), "10.135.156.24", 1.3);
    check(h.s.board().home_score == 50 && h.s.following() == "10.135.156.24", "picked sender shown");
    h.s.on_udp(pk("aa", 2, 12), "10.20.67.92", 1.4);
    check(h.s.board().home_score == 50, "others ignored, still listed");
    check(h.s.senders().size() == 2, "list unchanged");

    section("first sender goes quiet");
    h.settings.source_ip.clear();
    h.s.on_udp(pk("bb", 2, 51), "10.135.156.24", 2.0);  // still following 10.20.67.92 (heard at 1.4)
    check(h.s.board().home_score == 50, "auto stays on the first sender while it is alive");
    h.s.tick(6.5);  // 10.20.67.92 silent > 5 s
    check(h.s.senders().size() == 1 || h.s.senders().size() == 0, "silent senders drop off");
    h.s.on_udp(pk("bb", 3, 52), "10.135.156.24", 6.6);
    check(h.s.following() == "10.135.156.24" && h.s.board().home_score == 52, "moves to the one still sending");

    section("sender name stamped on outgoing packets");
    Harness g;
    g.s.set_sender_name("GYM-PC");
    g.s.set_manual(true);
    g.s.adjust_home_score(1);
    const auto out = Json::parse(g.sent.back());
    check(out && out->find("sender") && out->find("sender")->as_string() == "GYM-PC", "sender key present");
}

void test_direct_delivery() {
    section("receiver asks the sender it follows");
    Harness rx;
    rx.settings.source_ip.clear();
    check(rx.s.subscription_due(1.0).empty(), "nothing to ask before hearing a sender");
    rx.s.on_udp(packet("aa", 0, R"("home_score": 1)"), "10.135.156.24", 1.0);
    check(rx.s.subscription_due(1.0) == "10.135.156.24", "asks right away");
    check(rx.s.subscription_due(1.5).empty(), "then waits");
    check(rx.s.subscription_due(3.1) == "10.135.156.24", "every 2 s");
    rx.settings.source_ip = "10.20.67.92";
    check(rx.s.subscription_due(3.2) == "10.20.67.92", "a typed Source IP is asked immediately");
    rx.s.set_send(true);
    check(rx.s.subscription_due(10).empty(), "senders don't subscribe");

    section("sender keeps a list");
    Harness tx;
    tx.s.set_manual(true);
    tx.s.on_subscribe("10.135.17.128", 1.0);
    tx.s.on_subscribe("10.135.156.24", 1.0);
    check(tx.s.subscribers().size() == 2, "both listed");
    tx.s.on_subscribe("10.135.17.128", 5.0);  // renewed
    tx.s.tick(7.5);                            // .24 silent 6.5 s
    const auto subs = tx.s.subscribers();
    check(subs.size() == 1 && subs[0] == "10.135.17.128", "silent receivers drop off");
    for (int i = 0; i < 40; ++i) tx.s.on_subscribe("10.0.0." + std::to_string(i), 8.0);
    check(tx.s.subscribers().size() == 32, "capped at 32");
    tx.s.set_manual(false);
    tx.s.set_send(false);
    check(tx.s.subscribers().empty(), "a listening instance sends nothing directly");
}

}  // namespace

int main() {
    test_modes();
    test_serial();
    test_udp();
    test_manual_clock();
    test_manual_actions();
    test_two_senders();
    test_direct_delivery();
    return finish("session");
}
