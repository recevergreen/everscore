#include "core/json.hpp"
#include "test_support.hpp"

using es::core::Json;

namespace {

void test_parse() {
    section("parse");
    auto j = Json::parse(R"( {"a": 1, "b": -2.5e1, "c": "x\ny\u00e9\ud83c\udfc0", "d": [true, false, null], "e": {}} )");
    check(j.has_value(), "parses");
    if (!j) return;
    check(j->find("a")->is_int() && j->find("a")->as_int() == 1, "int");
    check(j->find("b")->as_double() == -25.0 && !j->find("b")->is_int(), "float with exponent");
    check(j->find("c")->as_string() == "x\ny\xc3\xa9\xf0\x9f\x8f\x80", "escapes and surrogate pair to UTF-8");
    check(j->find("d")->items().size() == 3 && j->find("d")->items()[2].is_null(), "array");
    check(j->find("e")->is_object() && j->find("e")->members().empty(), "empty object");
    check(!j->find("zz"), "missing key");

    auto dup = Json::parse(R"({"k": 1, "k": 2})");
    check(dup && dup->find("k")->as_int() == 2 && dup->members().size() == 1, "duplicate key: last wins");

    for (const char* bad : {"", "{", "[1,]", "{\"a\" 1}", "01", "1.", "-", "\"\x01\"", "tru", "{} x", "NaN",
                            "\"\\x\""})
        check(!Json::parse(bad), std::string("rejects ") + bad);

    std::string deep(200, '[');
    deep += std::string(200, ']');
    check(!Json::parse(deep), "nesting limit");
}

void test_dump() {
    section("dump matches Python json.dumps");
    Json o = Json::object();
    o.set("s", "caf\xc3\xa9 \"q\"\\");
    o.set("i", 42);
    o.set("f", 1.0);
    o.set("t", 1733400000.123456);
    o.set("b", true);
    o.set("n", nullptr);
    o.set("ball", "\xf0\x9f\x8f\x80");
    check(o.dump() ==
              R"({"s": "caf\u00e9 \"q\"\\", "i": 42, "f": 1.0, "t": 1733400000.123456, "b": true, "n": null, "ball": "\ud83c\udfc0"})",
          "object output: " + o.dump());

    o.set("i", 7);
    check(o.members()[1].second.as_int() == 7 && o.members().size() == 7, "set replaces in place");

    auto round = Json::parse(o.dump());
    check(round && round->dump() == o.dump(), "round trip");
}

}  // namespace

int main() {
    test_parse();
    test_dump();
    return finish("json");
}
