#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace es::core {

// A small JSON value: enough for the UDP game-state packets and the settings
// file, both of which are flat objects. Objects keep insertion order so the
// output reads in the same order as the Python app's json.dumps.
class Json {
public:
    enum class Type { Null, Bool, Int, Double, String, Array, Object };

    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool b) : type_(Type::Bool), bool_(b) {}
    Json(int i) : type_(Type::Int), int_(i) {}
    Json(std::int64_t i) : type_(Type::Int), int_(i) {}
    Json(double d) : type_(Type::Double), double_(d) {}
    Json(const char* s) : type_(Type::String), string_(s) {}
    Json(std::string s) : type_(Type::String), string_(std::move(s)) {}

    static Json array() { Json j; j.type_ = Type::Array; return j; }
    static Json object() { Json j; j.type_ = Type::Object; return j; }

    Type type() const { return type_; }
    bool is_null() const { return type_ == Type::Null; }
    bool is_bool() const { return type_ == Type::Bool; }
    bool is_number() const { return type_ == Type::Int || type_ == Type::Double; }
    bool is_int() const { return type_ == Type::Int; }
    bool is_string() const { return type_ == Type::String; }
    bool is_array() const { return type_ == Type::Array; }
    bool is_object() const { return type_ == Type::Object; }

    bool as_bool() const { return bool_; }
    std::int64_t as_int() const { return int_; }
    double as_double() const { return type_ == Type::Int ? static_cast<double>(int_) : double_; }
    const std::string& as_string() const { return string_; }

    // Arrays.
    const std::vector<Json>& items() const { return items_; }
    void push_back(Json v) { items_.push_back(std::move(v)); }

    // Objects. set() replaces an existing key in place.
    const std::vector<std::pair<std::string, Json>>& members() const { return members_; }
    const Json* find(std::string_view key) const;
    void set(std::string key, Json v);

    // Compact, ASCII-only output with ", " / ": " separators, as Python's
    // json.dumps writes it by default.
    std::string dump() const;

    // Strict JSON (RFC 8259). nullopt on any error, including trailing data.
    static std::optional<Json> parse(std::string_view text);

private:
    Type type_ = Type::Null;
    bool bool_ = false;
    std::int64_t int_ = 0;
    double double_ = 0.0;
    std::string string_;
    std::vector<Json> items_;
    std::vector<std::pair<std::string, Json>> members_;
};

}  // namespace es::core
