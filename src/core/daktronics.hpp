#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace es::core {

// Daktronics All Sport 5000 "Real Time Data" over RS-232, 19200 8N1.
//
// The console streams framed messages continuously:
//
//   SYN(0x16)  <header> STX(0x02) <text> EOT(0x04) <checksum>  ETB(0x17)
//
// The last four characters of <header> are a zero-based offset into the
// console's virtual display buffer; <text> is the slice of that buffer starting
// one past the offset. A field is a fixed (position, length) in the buffer, so
// any one message only carries the fields its slice happens to overlap.
//
// Ported from the MIT-licensed scorebox-consoles 1.2.0 (see
// THIRD_PARTY_NOTICES.md). Differences:
//
//  * Fields are independent. The original converted fields in a fixed order
//    and a blank numeric field raised, silently dropping every field after
//    it in that message. Here a field that does not parse is skipped alone.
//  * No busy-waiting. The original read the port one byte at a time with a
//    zero timeout in its own process, spinning a CPU core while idle; the
//    reader here blocks in poll() and runs on a thread.

// Accumulates bytes from the serial port into complete messages. Bytes before
// a SYN are discarded (the console idles with SYN-only "sync idle" traffic).
class FrameAssembler {
public:
    // Feeds one byte. Returns true when `byte` completes a message, which is
    // then available from message() until the next feed().
    bool feed(std::uint8_t byte);
    const std::string& message() const { return complete_; }

private:
    bool in_frame_ = false;
    std::string building_;
    std::string complete_;
};

// A message split into its addressable text. `start` is the buffer position of
// text[0], so text covers [start, start + text.size()).
struct RtdMessage {
    int start = 0;
    std::string text;

    // The field at buffer position `item`, up to `length` characters. Empty
    // when `item` is outside this message (or when the slice is truncated to
    // nothing). A field that straddles the end of the slice comes back short,
    // matching the original.
    std::string_view field(int item, int length) const;
};

// Splits a message (the bytes between SYN and ETB). nullopt when it is not
// exactly one STX, then exactly one EOT, after a header ending in four digits.
std::optional<RtdMessage> parse_rtd(std::string_view message);

// Python int() semantics for a fixed-width field: surrounding whitespace
// allowed, optional sign, at least one digit, nothing else.
std::optional<int> parse_field_int(std::string_view field);

// "st"/"nd"/"rd"/"th".
const char* ordinal_suffix(int n);

// Basketball, as the All Sport 5000 reports it in basketball mode -- which is
// the mode everscore drives every sport from.
//
// `clock`, `shot` and `period` are text exactly as the original library
// produced them ("12:34" / "45.6", "24", " 2nd"), because that is what goes
// out over UDP and what older receivers expect. The numeric fields are 0 and
// the text fields their initial values until the console first reports them.
struct BasketballState {
    int home_score = 0;
    int visitor_score = 0;
    int home_timeouts = 0;
    int visitor_timeouts = 0;
    std::string clock = "0:00";
    // Before the first report these are the integer 0 rather than text; the
    // flags record that so the wire format can match.
    std::string shot;
    bool shot_reported = false;
    std::string period;
    bool period_reported = false;
    bool home_possession = false;
    bool visitor_possession = false;
    int home_fouls = 0;
    bool home_bonus = false;
    bool home_double_bonus = false;
    int visitor_fouls = 0;
    bool visitor_bonus = false;
    bool visitor_double_bonus = false;

    bool operator==(const BasketballState&) const = default;
};

// Applies every basketball field `msg` carries.
void apply_basketball(const RtdMessage& msg, BasketballState& state);

}  // namespace es::core
