#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace es::core {

struct Rgba {
    std::uint8_t r = 0, g = 0, b = 0, a = 255;
    bool operator==(const Rgba&) const = default;
};

// A color as QML accepts it in a string: "#rgb", "#rrggbb", "#aarrggbb"
// (alpha first, Qt's order) or an SVG color name, case-insensitive. The team
// colors are stored this way ("red", "#10c600").
std::optional<Rgba> parse_color(std::string_view text);

// "#rrggbb", or "#aarrggbb" when not opaque -- QColor::name()'s formats.
std::string format_color(Rgba c);

}  // namespace es::core
