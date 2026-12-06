#pragma once

#include <string>
#include <string_view>

#include "core/game_packet.hpp"

namespace es::core {

// The live game state the control panel edits and the scorebug shows -- what
// the QML kept as controlPanel properties.
struct Scoreboard {
    int home_score = 0;      // 0..999
    int visitor_score = 0;   // 0..999
    int home_fouls = 0;      // 0..99 (sets in volleyball, team score in wrestling)
    int visitor_fouls = 0;   // 0..99
    int period = 1;          // 0..9
    int shot = 0;            // 0..99
    int clock_tenths = 0;    // 0..59999
    bool clock_running = false;

    bool operator==(const Scoreboard&) const = default;

    void set_home_score(int v);
    void set_visitor_score(int v);
    void set_home_fouls(int v);
    void set_visitor_fouls(int v);
    void set_period(int v);
    void set_shot(int v);

    // Under a minute the clock shows seconds and tenths instead of m:ss.
    bool fast_clock() const { return clock_tenths < 600; }

    // What everscore sends from manual mode.
    ManualState manual_state(const std::string& home_name, const std::string& opponent_name,
                             const std::string& weight_class) const;
};

// Applies a received or console update the way the Python app did. In
// automatic mode the local clock stops, and a clock at 0.1 or below snaps to
// zero so the display reaches 00.0.
void apply_update(Scoreboard& board, const ScoreUpdate& u, bool automatic);

// JavaScript parseInt(text, 10): leading whitespace, optional sign, then the
// longest digit prefix. nullopt for NaN.
std::optional<int> js_parse_int(std::string_view text);

// The wrestling weight class shows "heavy" for anything over 199 or text
// starting with "h" (HWT, Heavyweight).
bool is_heavyweight(std::string_view weight_class);

// The number drawn for a weight class: its parseInt, clamped to 0..999.
int weight_class_number(std::string_view weight_class);

}  // namespace es::core
