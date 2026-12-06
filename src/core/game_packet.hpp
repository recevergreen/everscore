#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include "core/daktronics.hpp"
#include "core/json.hpp"

namespace es::core {

// The UDP game-state packet everscore instances exchange: one JSON object per
// datagram on port 54545, broadcast by the sender. Every packet carries
// "session_id" (8 hex chars, new per launch), "seq" (counts up from 0) and
// "timestamp" (Unix seconds, float), which receivers use to drop duplicates
// and out-of-order datagrams.
//
// The format is the Python app's, unchanged, so old and new instances can be
// mixed on one network in either direction. That is why keys keep their
// original spelling ("home_possesion") and why some values are text.

// Stamps outgoing packets. One per process.
class PacketStamper {
public:
    PacketStamper();  // random session id
    explicit PacketStamper(std::string session_id) : session_id_(std::move(session_id)) {}

    const std::string& session_id() const { return session_id_; }

    // Adds session_id / seq / timestamp to `state` (an object) and serializes.
    // `now_unix` defaults to the system clock.
    std::string finish(Json state, std::optional<double> now_unix = std::nullopt);

private:
    std::string session_id_;
    std::int64_t next_seq_ = 0;
};

// What a sender in automatic mode forwards: the console state, keyed and
// typed exactly as the original library reported it.
Json serial_state_json(const BasketballState& s);

// What a sender in manual mode sends: the values on the control panel.
struct ManualState {
    int home_score = 0;
    int visitor_score = 0;
    int shot = 0;
    int home_fouls = 0;
    int visitor_fouls = 0;
    int period = 0;
    int clock_tenths = 0;
    std::string home_name;
    std::string opponent_name;
    std::string weight_class;
};
Json manual_state_json(const ManualState& s);

// The scorebug clock as text: "m:ss" from one minute up, "s.t" below it --
// the same switch the display makes between the colon and the decimal point.
std::string format_clock(int tenths);

// A received packet reduced to what the scorebug shows. Conversions follow
// the Python receiver so a malformed field degrades the same way: numbers
// that do not parse become 0, the period is the first digit in its text, and
// a missing clock means 0:00.
struct ScoreUpdate {
    int home_score = 0;
    int visitor_score = 0;
    int shot = 0;
    int home_fouls = 0;
    int visitor_fouls = 0;
    int period = 0;
    // nullopt when "clock" is present but not text (the Python receiver
    // raised there); the display keeps its current clock.
    std::optional<int> clock_tenths;
    std::optional<std::string> home_name;
    std::optional<std::string> opponent_name;
    std::optional<std::string> weight_class;
};
ScoreUpdate decode_update(const Json& packet);

// Clock text ("12:34", "45.6", "0:00") to tenths, never negative.
int parse_clock_tenths(std::string_view clock);

// Python's int(x) for a JSON value, with `fallback` where Python would raise.
int json_to_int(const Json* v, int fallback = 0);

// Direct delivery. A listening everscore sends this to the sender it follows
// every couple of seconds; the sender then also sends each update straight to
// it. Wi-Fi holds broadcast and multicast frames until the next beacon
// (~102 ms) and never resends them, which made the clock tick unevenly;
// unicast goes out immediately and is retried. It's a JSON list, which
// receivers expecting a game-state object (including the Python app) ignore.
std::string subscribe_payload();
bool is_subscribe(std::string_view payload);

// Per-sender ordering. A packet is dropped when it comes from the same
// session as the last accepted packet from that address and its seq is not
// newer. A new session id from an address (the sender restarted) resets it.
class SequenceFilter {
public:
    enum class Verdict { Accept, AcceptNewSession, Stale };
    Verdict check(const std::string& sender_ip, const Json& packet);
    void clear() { last_.clear(); }

private:
    struct Last {
        std::string session;
        std::int64_t seq = -1;
    };
    std::map<std::string, Last> last_;
};

}  // namespace es::core
