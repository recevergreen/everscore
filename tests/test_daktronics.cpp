// Headless tests for the All Sport 5000 parser: framing, addressing, and the
// basketball field map. No serial port involved.

#include <cstdio>
#include <string>

#include "core/daktronics.hpp"
#include "test_support.hpp"

using namespace es::core;

namespace {

// A message whose text starts at buffer position `start` (so the header
// offset is start - 1), wrapped in SYN ... ETB like the wire.
std::string frame(int start, const std::string& text) {
    char header[16];
    std::snprintf(header, sizeof header, "0042%04d", start - 1);
    std::string m;
    m += '\x16';
    m += header;
    m += '\x02';
    m += text;
    m += '\x04';
    m += "7F";
    m += '\x17';
    return m;
}

// Text placed so that buffer position `pos` holds value[0].
std::string at(int start, int pos, const std::string& value, std::string text = {}) {
    const std::size_t i = static_cast<std::size_t>(pos - start);
    if (text.size() < i + value.size()) text.resize(i + value.size(), ' ');
    text.replace(i, value.size(), value);
    return text;
}

std::optional<RtdMessage> assemble_one(const std::string& bytes) {
    FrameAssembler fa;
    for (unsigned char b : bytes)
        if (fa.feed(b)) return parse_rtd(fa.message());
    return std::nullopt;
}

void test_framing() {
    section("framing");
    FrameAssembler fa;
    int complete = 0;
    const std::string idle(5, '\x16');
    const std::string wire = "garbage" + idle + frame(1, "12:34") + "\x16\x16" +
                             frame(1, " 9.8 ");
    std::string last;
    for (unsigned char b : wire) {
        if (fa.feed(b)) {
            ++complete;
            last = fa.message();
        }
    }
    check(complete == 2, "two messages through sync-idle noise");
    auto m = parse_rtd(last);
    check(m.has_value(), "last message parses");
    check(m && m->text == " 9.8 ", "text excludes STX/EOT/checksum");

    std::string runaway = "\x16";
    runaway += std::string(10000, 'x');
    FrameAssembler fb;
    bool any = false;
    for (unsigned char b : runaway) any |= fb.feed(b);
    any |= fb.feed(0x17);
    check(!any, "runaway frame without ETB is dropped");
}

void test_parse_rejects() {
    section("parse_rtd rejects malformed");
    check(!parse_rtd("abc"), "no STX");
    check(!parse_rtd("0000\x02" "a\x02" "b\x04" "c"), "two STX");
    check(!parse_rtd("0000\x02" "a\x04" "b\x04"), "two EOT");
    check(!parse_rtd("00x0\x02" "a\x04"), "non-digit offset");
    check(!parse_rtd("00\x02" "a\x04"), "header too short");
    auto ok = parse_rtd("XX0107\x02" "abc\x04" "zz");
    check(ok && ok->start == 108 && ok->text == "abc", "offset+1 is start");
}

void test_field_addressing() {
    section("field addressing");
    RtdMessage m{108, "  45  37"};
    check(m.field(108, 4) == "  45", "field at start");
    check(m.field(112, 4) == "  37", "adjacent field");
    check(m.field(107, 4).empty(), "before range");
    check(m.field(116, 1).empty(), "after range");
    check(m.field(114, 4) == "37", "truncated at end");
}

void test_ints() {
    section("parse_field_int");
    check(parse_field_int("  45") == 45, "leading spaces");
    check(parse_field_int("07") == 7, "leading zero");
    check(parse_field_int(" -3 ") == -3, "sign");
    check(!parse_field_int("    "), "blank");
    check(!parse_field_int(" 4 5"), "inner space");
    check(!parse_field_int("1:0"), "colon");
    check(std::string(ordinal_suffix(1)) == "st" && std::string(ordinal_suffix(2)) == "nd" &&
              std::string(ordinal_suffix(3)) == "rd" && std::string(ordinal_suffix(4)) == "th" &&
              std::string(ordinal_suffix(11)) == "th" && std::string(ordinal_suffix(22)) == "nd",
          "ordinals");
}

void test_basketball() {
    section("basketball fields");
    BasketballState s;

    // Clock lives at 1..5.
    auto m = assemble_one(frame(1, "12:34"));
    check(m.has_value(), "clock message parses");
    apply_basketball(*m, s);
    check(s.clock == "12:34", "clock mm:ss");
    apply_basketball(*assemble_one(frame(1, " 45.6")), s);
    check(s.clock == "45.6", "clock ss.t trimmed");

    // One big slice covering 108..239.
    std::string t;
    t = at(108, 108, "  45", t);
    t = at(108, 112, " 101", t);
    t = at(108, 122, " 3", t);
    t = at(108, 130, " 2", t);
    t = at(108, 142, " 2", t);
    t = at(108, 201, " 0:24  z", t);
    t = at(108, 210, "<", t);
    t = at(108, 216, " ", t);
    t = at(108, 222, "<<", t);
    t = at(108, 229, "> ", t);
    t = at(108, 236, " 4 7", t);
    apply_basketball(*assemble_one(frame(108, t)), s);
    check(s.home_score == 45 && s.visitor_score == 101, "scores");
    check(s.home_timeouts == 3 && s.visitor_timeouts == 2, "timeouts");
    check(s.period == " 2nd" && s.period_reported, "period with ordinal, original spacing");
    check(s.shot == "24  " && s.shot_reported, "shot clock matches original (rstrip before z strip)");
    check(s.home_possession && !s.visitor_possession, "possession arrows");
    check(s.home_bonus && s.home_double_bonus, "home bonus");
    check(s.visitor_bonus && !s.visitor_double_bonus, "visitor bonus");
    check(s.home_fouls == 4 && s.visitor_fouls == 7, "fouls");
    check(s.clock == "45.6", "clock untouched by a message that doesn't cover it");

    section("blank field does not drop later fields");
    BasketballState b;
    std::string u;
    u = at(108, 108, "    ", u);  // blank home score
    u = at(108, 236, " 9 8", u);
    apply_basketball(*assemble_one(frame(108, u)), b);
    check(b.home_score == 0, "blank score keeps previous");
    check(b.home_fouls == 9 && b.visitor_fouls == 8, "fouls still applied");

    section("shot clock edge cases");
    BasketballState c;
    apply_basketball(RtdMessage{201, "  00::  "}, c);
    check(c.shot == "0:", "single-pass replace like str.replace");
    apply_basketball(RtdMessage{201, "        "}, c);
    check(c.shot.empty(), "blank shot clock is empty text");
}

}  // namespace

int main() {
    test_framing();
    test_parse_rejects();
    test_field_addressing();
    test_ints();
    test_basketball();
    return finish("daktronics");
}
