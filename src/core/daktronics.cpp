#include "core/daktronics.hpp"

#include <cctype>

namespace es::core {

namespace {

constexpr std::uint8_t kSyn = 0x16;
constexpr std::uint8_t kEtb = 0x17;
constexpr char kStx = 0x02;
constexpr char kEot = 0x04;

// A runaway frame (lost ETB) would otherwise grow without bound. Real messages
// are a few hundred bytes.
constexpr std::size_t kMaxFrame = 4096;

bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' ||
           c == '\f';
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && is_space(s.front())) s.remove_prefix(1);
    while (!s.empty() && is_space(s.back())) s.remove_suffix(1);
    return s;
}

}  // namespace

bool FrameAssembler::feed(std::uint8_t byte) {
    if (!in_frame_) {
        if (byte == kSyn) {
            in_frame_ = true;
            building_.clear();
        }
        return false;
    }
    if (byte == kEtb) {
        in_frame_ = false;
        complete_.swap(building_);
        building_.clear();
        return true;
    }
    if (building_.size() >= kMaxFrame) {
        in_frame_ = false;
        building_.clear();
        return false;
    }
    building_.push_back(static_cast<char>(byte));
    return false;
}

std::string_view RtdMessage::field(int item, int length) const {
    const int end = start + static_cast<int>(text.size()) - 1;
    if (item < start || item > end || length <= 0) return {};
    const std::size_t from = static_cast<std::size_t>(item - start);
    return std::string_view(text).substr(from, static_cast<std::size_t>(length));
}

std::optional<RtdMessage> parse_rtd(std::string_view message) {
    const std::size_t stx = message.find(kStx);
    if (stx == std::string_view::npos ||
        message.find(kStx, stx + 1) != std::string_view::npos)
        return std::nullopt;
    const std::string_view header = message.substr(0, stx);
    const std::string_view rest = message.substr(stx + 1);

    const std::size_t eot = rest.find(kEot);
    if (eot == std::string_view::npos ||
        rest.find(kEot, eot + 1) != std::string_view::npos)
        return std::nullopt;

    if (header.size() < 4) return std::nullopt;
    const auto offset = parse_field_int(header.substr(header.size() - 4));
    if (!offset) return std::nullopt;

    RtdMessage out;
    out.start = *offset + 1;
    out.text = std::string(rest.substr(0, eot));
    return out;
}

std::optional<int> parse_field_int(std::string_view field) {
    std::string_view s = trim(field);
    bool negative = false;
    if (!s.empty() && (s.front() == '+' || s.front() == '-')) {
        negative = s.front() == '-';
        s.remove_prefix(1);
    }
    if (s.empty()) return std::nullopt;
    long value = 0;
    for (char c : s) {
        if (!std::isdigit(static_cast<unsigned char>(c))) return std::nullopt;
        value = value * 10 + (c - '0');
        if (value > 1'000'000'000L) return std::nullopt;
    }
    return static_cast<int>(negative ? -value : value);
}

const char* ordinal_suffix(int n) {
    const int m100 = ((n % 100) + 100) % 100;
    if (m100 >= 10 && m100 <= 20) return "th";
    switch (((n % 10) + 10) % 10) {
        case 1: return "st";
        case 2: return "nd";
        case 3: return "rd";
        default: return "th";
    }
}

namespace {

void set_int(const RtdMessage& m, int item, int len, int& out) {
    if (auto v = parse_field_int(m.field(item, len))) out = *v;
}

void set_flag(const RtdMessage& m, int item, char lit, bool& out) {
    const std::string_view f = m.field(item, 1);
    if (!f.empty()) out = f.front() == lit;
}

}  // namespace

void apply_basketball(const RtdMessage& m, BasketballState& s) {
    set_int(m, 108, 4, s.home_score);
    set_int(m, 112, 4, s.visitor_score);
    set_int(m, 122, 2, s.home_timeouts);
    set_int(m, 130, 2, s.visitor_timeouts);

    if (const auto f = m.field(1, 5); !f.empty()) s.clock = std::string(trim(f));

    if (const auto f = m.field(201, 8); !f.empty()) {
        // lstrip, drop every "0:", rstrip whitespace, then rstrip 'z'.
        // Single left-to-right pass like str.replace, so "00::" -> "0:".
        const std::string_view in = trim(f);
        std::string t;
        for (std::size_t i = 0; i < in.size();) {
            if (in.compare(i, 2, "0:") == 0) {
                i += 2;
            } else {
                t.push_back(in[i++]);
            }
        }
        while (!t.empty() && is_space(t.back())) t.pop_back();
        while (!t.empty() && t.back() == 'z') t.pop_back();
        s.shot = std::move(t);
        s.shot_reported = true;
    }

    if (const auto f = m.field(142, 2); !f.empty()) {
        if (const auto n = parse_field_int(f)) {
            s.period = std::string(f) + ordinal_suffix(*n);
            s.period_reported = true;
        }
    }

    set_flag(m, 210, '<', s.home_possession);
    set_flag(m, 216, '>', s.visitor_possession);
    set_flag(m, 222, '<', s.home_bonus);
    set_flag(m, 223, '<', s.home_double_bonus);
    set_flag(m, 229, '>', s.visitor_bonus);
    set_flag(m, 230, '>', s.visitor_double_bonus);
    set_int(m, 236, 2, s.home_fouls);
    set_int(m, 238, 2, s.visitor_fouls);
}

}  // namespace es::core
