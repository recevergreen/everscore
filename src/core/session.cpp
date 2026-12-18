#include "core/session.hpp"

#include "core/log.hpp"

#include <algorithm>
#include <cstdio>

namespace es::core {

namespace {
constexpr double kClockInterval = 0.1;
constexpr double kConnectionTimeout = 3.0;
constexpr double kSenderTimeout = 5.0;
constexpr double kSubscribeEvery = 2.0;
constexpr double kSubscriberTimeout = 6.0;  // three missed requests
constexpr std::size_t kMaxSubscribers = 32;
constexpr int kClockMax = 59999;  // 99:59.9
}  // namespace

Session::Session(AppSettings* settings, Sender send) : settings_(settings), send_out_(std::move(send)) {}

void Session::set_manual(bool on) {
    manual_ = on;
    settings_->manual_mode = on;
    settings_dirty_ = true;
    if (on) {
        send_ = true;
        settings_->send_mode = true;
    } else {
        board_.clock_running = false;
    }
}

void Session::set_send(bool on) {
    if (manual_) return;
    send_ = on;
    settings_->send_mode = on;
    settings_dirty_ = true;
}

bool Session::on_serial(const BasketballState& console) {
    if (manual_ || !send_) return false;
    const Json state = serial_state_json(console);
    const Scoreboard before = board_;
    apply_update(board_, decode_update(state), /*automatic=*/true);
    if (send_out_) send_out_(stamper_.finish(stamp_source(state)));
    return !(board_ == before);
}

bool Session::on_udp(const std::string& payload, const std::string& from_ip, double now) {
    if (manual_ || send_) return false;
    const auto packet = Json::parse(payload);
    if (!packet || !packet->is_object()) {
        log_line("received invalid JSON packet, ignoring\n");
        return false;
    }
    // Every everscore heard goes in the picker, followed or not.
    bool list_changed = note_sender(from_ip, *packet, now);

    // Which sender to show.
    if (!settings_->source_ip.empty()) {
        if (from_ip != settings_->source_ip) return list_changed;
    } else {
        const auto cur = senders_.find(auto_source_);
        if (auto_source_.empty() || cur == senders_.end() || now - cur->second.last_seen > kSenderTimeout) {
            if (auto_source_ != from_ip) {
                auto_source_ = from_ip;
                log_line("following sender at %s\n", from_ip.c_str());
                list_changed = true;
            }
        }
        if (from_ip != auto_source_) return list_changed;
    }

    switch (sequence_.check(from_ip, *packet)) {
        case SequenceFilter::Verdict::Stale: return list_changed;
        case SequenceFilter::Verdict::AcceptNewSession:
            log_line("established session with sender at %s\n", from_ip.c_str());
            break;
        case SequenceFilter::Verdict::Accept: break;
    }

    bool changed = list_changed || !connected_;
    connected_ = true;
    last_packet_ = now;

    const ScoreUpdate u = decode_update(*packet);
    const Scoreboard before = board_;
    apply_update(board_, u, /*automatic=*/true);
    changed |= !(board_ == before);

    auto take = [&](const std::optional<std::string>& v, std::string& field) {
        if (v && *v != field) {
            field = *v;
            settings_dirty_ = true;
            changed = true;
        }
    };
    if (!settings_->local_names) {
        take(u.home_name, settings_->home_name);
        take(u.opponent_name, settings_->opponent_name);
    }
    take(u.weight_class, settings_->weight_class);
    return changed;
}

bool Session::tick(double now) {
    bool changed = false;
    for (auto it = subscribers_.begin(); it != subscribers_.end();) {
        if (now - it->second > kSubscriberTimeout) {
            log_line("receiver %s stopped asking for direct updates\n", it->first.c_str());
            it = subscribers_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = senders_.begin(); it != senders_.end();) {
        if (now - it->second.last_seen > kSenderTimeout) {
            if (it->first == auto_source_) auto_source_.clear();
            it = senders_.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    if (connected_ && now - last_packet_ > kConnectionTimeout) {
        connected_ = false;
        changed = true;
    }
    // The clock only runs locally in manual mode.
    if (board_.clock_running && manual_) {
        if (next_clock_tick_ <= 0) next_clock_tick_ = now + kClockInterval;
        while (now >= next_clock_tick_ && board_.clock_running) {
            next_clock_tick_ += kClockInterval;
            if (count_down_) {
                if (board_.clock_tenths > 0) set_clock_tenths(board_.clock_tenths - 1);
                else board_.clock_running = false;
            } else {
                if (board_.clock_tenths < kClockMax) set_clock_tenths(board_.clock_tenths + 1);
                else board_.clock_running = false;
            }
            changed = true;
        }
    } else {
        next_clock_tick_ = 0;
    }
    return changed;
}

double Session::next_tick(double now) const {
    double next = 1e18;
    for (const auto& [ip, last] : subscribers_) next = std::min(next, last + kSubscriberTimeout + 0.01);
    if (listening() && !following().empty()) next = std::min(next, std::max(now, next_subscribe_));
    if (board_.clock_running && manual_)
        next = next_clock_tick_ > 0 ? next_clock_tick_ : now + kClockInterval;
    if (connected_) next = std::min(next, last_packet_ + kConnectionTimeout + 0.01);
    for (const auto& [ip, snd] : senders_) next = std::min(next, snd.last_seen + kSenderTimeout + 0.01);
    return next;
}

void Session::set_clock_tenths(int t) {
    board_.clock_tenths = std::clamp(t, 0, kClockMax);
    // The display used to resend on every clock change.
    send_manual_update();
}

void Session::adjust_home_score(int d) { board_.set_home_score(board_.home_score + d); send_manual_update(); }
void Session::adjust_visitor_score(int d) { board_.set_visitor_score(board_.visitor_score + d); send_manual_update(); }
void Session::reset_home_score() { board_.set_home_score(0); send_manual_update(); }
void Session::reset_visitor_score() { board_.set_visitor_score(0); send_manual_update(); }
void Session::adjust_home_fouls(int d) { board_.set_home_fouls(board_.home_fouls + d); send_manual_update(); }
void Session::adjust_visitor_fouls(int d) { board_.set_visitor_fouls(board_.visitor_fouls + d); send_manual_update(); }
void Session::reset_home_fouls() { board_.set_home_fouls(0); send_manual_update(); }
void Session::reset_visitor_fouls() { board_.set_visitor_fouls(0); send_manual_update(); }
void Session::adjust_period(int d) { board_.set_period(board_.period + d); send_manual_update(); }
void Session::reset_period() { board_.set_period(1); send_manual_update(); }

void Session::set_clock(int minutes, int seconds) { set_clock_tenths((minutes * 60 + seconds) * 10); }

void Session::start_clock(int minutes, int seconds) {
    set_clock(minutes, seconds);
    board_.clock_running = true;
    next_clock_tick_ = 0;
}

void Session::stop_clock() { board_.clock_running = false; }

void Session::set_home_name(const std::string& v) {
    if (settings_->home_name == v) return;
    settings_->home_name = v;
    settings_dirty_ = true;
    send_manual_update();
}

void Session::set_opponent_name(const std::string& v) {
    if (settings_->opponent_name == v) return;
    settings_->opponent_name = v;
    settings_dirty_ = true;
    send_manual_update();
}

void Session::set_weight_class(const std::string& v) {
    if (settings_->weight_class == v) return;
    settings_->weight_class = v;
    settings_dirty_ = true;
    send_manual_update();
}

void Session::send_manual_update() {
    if (!manual_ || !send_ || !send_out_) return;
    const ManualState m =
        board_.manual_state(settings_->home_name, settings_->opponent_name, settings_->weight_class);
    send_out_(stamper_.finish(stamp_source(manual_state_json(m))));
}

void Session::on_subscribe(const std::string& ip, double now) {
    auto it = subscribers_.find(ip);
    if (it == subscribers_.end()) {
        if (subscribers_.size() >= kMaxSubscribers) return;
        log_line("receiver %s asked for direct updates\n", ip.c_str());
        subscribers_[ip] = now;
    } else {
        it->second = now;
    }
}

std::vector<std::string> Session::subscribers() const {
    std::vector<std::string> out;
    if (listening()) return out;
    for (const auto& [ip, last] : subscribers_) out.push_back(ip);
    return out;
}

std::string Session::subscription_due(double now) {
    const std::string& target = following();
    if (!listening() || target.empty()) return {};
    // Ask right away when the followed sender changes, then every 2 s.
    if (target != subscribed_to_) {
        subscribed_to_ = target;
        next_subscribe_ = now;
    }
    if (now < next_subscribe_) return {};
    next_subscribe_ = now + kSubscribeEvery;
    return target;
}

Json Session::stamp_source(Json state) const {
    if (!sender_name_.empty()) state.set("sender", sender_name_);
    return state;
}

bool Session::note_sender(const std::string& ip, const Json& packet, double now) {
    // Only everscore packets: they always carry a score.
    if (!packet.find("home_score") && !packet.find("seq")) return false;
    auto [it, added] = senders_.try_emplace(ip);
    RemoteSender& snd = it->second;
    if (added) {
        snd.ip = ip;
        snd.first_seen = now;
    }
    snd.last_seen = now;
    bool changed = added;
    if (const Json* n = packet.find("sender"); n && n->is_string() && n->as_string() != snd.name) {
        snd.name = n->as_string();
        changed = true;
    }
    const Json* h = packet.find("home_name");
    const Json* a = packet.find("opponent_name");
    if (h && a && h->is_string() && a->is_string()) {
        std::string teams = h->as_string() + " vs " + a->as_string();
        if (teams != snd.teams) {
            snd.teams = std::move(teams);
            changed = true;
        }
    }
    return changed;
}

std::vector<Session::RemoteSender> Session::senders() const {
    std::vector<RemoteSender> out;
    for (const auto& [ip, snd] : senders_) out.push_back(snd);
    std::sort(out.begin(), out.end(), [](const RemoteSender& a, const RemoteSender& b) { return a.first_seen < b.first_seen; });
    return out;
}

const std::string& Session::following() const {
    return settings_->source_ip.empty() ? auto_source_ : settings_->source_ip;
}

bool Session::take_settings_dirty() {
    const bool d = settings_dirty_;
    settings_dirty_ = false;
    return d;
}

}  // namespace es::core
