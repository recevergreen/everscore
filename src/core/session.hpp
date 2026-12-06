#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "core/daktronics.hpp"
#include "core/game_packet.hpp"
#include "core/scoreboard.hpp"
#include "core/settings.hpp"

namespace es::core {

// The running app's rules, without any UI: which input drives the score bug
// in which mode, when packets go out, the manual clock, and the "connected"
// indicator. The frontend owns one, feeds it events, and redraws when a call
// reports a change.
//
// Modes, as the control panel's two switches set them:
//   automatic + send    the scoreboard console drives the bug; each console
//                       update is also broadcast
//   automatic + listen  UDP packets from another everscore drive the bug
//   manual (+ send)     the control panel drives the bug; every change is
//                       broadcast. Manual always sends.
class Session {
public:
    using Sender = std::function<void(const std::string& payload)>;

    Session(AppSettings* settings, Sender send);

    const Scoreboard& board() const { return board_; }
    Scoreboard& board() { return board_; }
    bool manual() const { return manual_; }
    bool sending() const { return send_; }
    bool connected() const { return connected_; }

    // Everscore senders heard while listening, newest last: for the source
    // picker shown when more than one is on the network. A sender drops off
    // after 5 s of silence.
    struct RemoteSender {
        std::string ip;
        std::string name;   // the sender's computer name, when it sends one
        std::string teams;  // "HOME vs GUEST", when its packets carry names
        double first_seen = 0;
        double last_seen = 0;
    };
    std::vector<RemoteSender> senders() const;
    // The sender being shown: the Source IP when one is set, otherwise the
    // first sender heard, kept until it goes quiet (so two senders on one
    // network don't fight over the score bug). Empty when none.
    const std::string& following() const;

    // ---- Direct delivery (see subscribe_payload) ----------------------------
    // Sender side: a receiver asked for direct copies.
    void on_subscribe(const std::string& ip, double now);
    // Receivers to send each update to directly (sending modes only).
    std::vector<std::string> subscribers() const;
    // Receiver side: where to send the subscription request now, or empty
    // (not listening, or no sender yet). Rate-limited to every 2 s.
    std::string subscription_due(double now);
    bool listening() const { return !manual_ && !send_; }

    // Added to every packet this instance sends, so receivers can tell
    // senders apart. Old receivers ignore the extra key.
    void set_sender_name(std::string name) { sender_name_ = std::move(name); }
    bool count_down() const { return count_down_; }

    // Mode switches. Turning manual on forces send on; turning it off stops
    // the clock. Send cannot be switched off while manual.
    void set_manual(bool on);
    void set_send(bool on);
    void set_count_down(bool on) { count_down_ = on; }

    // Inputs. Each returns true when the board or settings changed.
    bool on_serial(const BasketballState& console);
    bool on_udp(const std::string& payload, const std::string& from_ip, double now);

    // Time. Advances the manual clock (one tenth per 100 ms, as QML's Timer
    // did) and expires the connection after 3 s without packets. Returns
    // true when something visible changed. `now` is seconds, monotonic.
    bool tick(double now);
    // When tick() next needs calling, or a large value when nothing is
    // pending (the frontend can sleep until an event).
    double next_tick(double now) const;

    // Control panel actions (manual mode). Each sends.
    void adjust_home_score(int delta);
    void adjust_visitor_score(int delta);
    void reset_home_score();
    void reset_visitor_score();
    void adjust_home_fouls(int delta);
    void adjust_visitor_fouls(int delta);
    void reset_home_fouls();
    void reset_visitor_fouls();
    void adjust_period(int delta);
    void reset_period();
    // Sets the clock from the MM / SS fields.
    void set_clock(int minutes, int seconds);
    void start_clock(int minutes, int seconds);
    void stop_clock();

    // Settings edits that the receiving side shows (names, weight class).
    void set_home_name(const std::string& v);
    void set_opponent_name(const std::string& v);
    void set_weight_class(const std::string& v);

    // Broadcasts the board, if manual (+ send).
    void send_manual_update();

    // Settings that changed since the last call (for debounced saving).
    bool take_settings_dirty();

private:
    void set_clock_tenths(int t);
    bool note_sender(const std::string& ip, const Json& packet, double now);
    Json stamp_source(Json state) const;

    AppSettings* settings_;
    Sender send_out_;
    PacketStamper stamper_;
    SequenceFilter sequence_;
    Scoreboard board_;
    bool manual_ = false;
    bool send_ = false;
    bool count_down_ = true;
    bool connected_ = false;
    double last_packet_ = -1e9;
    std::map<std::string, RemoteSender> senders_;
    std::map<std::string, double> subscribers_;  // receiver IP -> last request
    double next_subscribe_ = 0;
    std::string subscribed_to_;
    std::string auto_source_;
    std::string sender_name_;
    double next_clock_tick_ = 0;
    bool settings_dirty_ = false;
};

}  // namespace es::core
