#include "app/control_panel.hpp"

#include <SDL3_image/SDL_image.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace es::app {

using ui::Rect;
namespace brand = ui::brand;

namespace {

// The settings gear: 510x508 artwork fit into 39x39 at the button's center.
constexpr float kGearArtW = 510, kGearArtH = 508;

std::string two_digits(int v) {
    char buf[8];
    std::snprintf(buf, sizeof buf, "%02d", v);
    return buf;
}

int to_int(const std::string& s) {
    int v = 0;
    for (char c : s)
        if (c >= '0' && c <= '9') v = v * 10 + (c - '0');
    return v;
}

}  // namespace

ControlPanel::ControlPanel(SDL_Renderer* renderer, const std::string& asset_root) {
    // Rasterize the SVG at 4x the button art size so it stays sharp on any
    // display scale.
    if (SDL_IOStream* io = SDL_IOFromFile((asset_root + "media/settings.svg").c_str(), "rb")) {
        if (SDL_Surface* s = IMG_LoadSizedSVG_IO(io, 156, 156)) {
            gear_ = SDL_CreateTextureFromSurface(renderer, s);
            SDL_SetTextureScaleMode(gear_, SDL_SCALEMODE_LINEAR);
            SDL_DestroySurface(s);
        }
        SDL_CloseIO(io);
    }
}

ControlPanel::~ControlPanel() {
    if (gear_) SDL_DestroyTexture(gear_);
}

std::vector<ControlPanel::Action> ControlPanel::frame(ui::Ui& ui, float x0, core::Session& s,
                                                      core::AppSettings& st, const Status& status) {
    std::vector<Action> out;
    if (!source_ip_loaded_) {
        source_ip_ = st.source_ip;
        source_ip_loaded_ = true;
    }
    if (!s.board().clock_running) {
        // Fields follow the clock only while it runs (as the QML did); keep
        // them as typed otherwise.
    } else {
        const int total = s.board().clock_tenths / 10;
        minutes_ = two_digits(total / 60);
        seconds_ = two_digits(total % 60);
    }

    ui::Painter& p = ui.p();
    p.rect({x0, 0, kWidth, 540}, brand::kDarkBg);

    // ---- Top row: Control Mode | Operating Mode | settings ----------------
    // RowLayout, 381 wide: the two boxes share what the 65 px button and
    // 2x16 spacing leave, each getting its natural width plus half the rest.
    const std::string mode_text = s.manual() ? "Manual" : "Automatic";
    const std::string send_text = s.sending() ? "Send" : "Listen";
    // Qt's layout engine works from size hints rounded up to whole pixels.
    const float p1 = std::ceil(
        std::max(46 + 8 + ui.text_width(mode_text, 16) + 18, ui.text_width("Control Mode", 14, 900) + 18));
    const float p2 = std::ceil(
        std::max(46 + 8 + ui.text_width(send_text, 16) + 20, ui.text_width("Operating Mode", 14, 900) + 20));
    const float avail = 381 - 65 - 32;
    const float w1 = std::round(p1 + (avail - p1 - p2) / 2);
    const float w2 = avail - w1;
    if (SDL_getenv("ES_DEBUG_LAYOUT"))
        SDL_Log("top row: mode %.2f send %.2f p1 %.2f p2 %.2f w1 %.0f", ui.text_width(mode_text, 16),
                ui.text_width(send_text, 16), p1, p2, w1);
    const float bx1 = x0 + 12, bx2 = bx1 + w1 + 16;

    ui.group_box({bx1, 12, w1, 65}, "Control Mode");
    if (ui.switch_("manual", {bx1 + 10, 46, 46, 24}, s.manual())) {
        s.set_manual(!s.manual());
        out.push_back(Action::SettingsChanged);
    }
    ui.label(bx1 + 10 + 54, 47, mode_text, 16);

    ui.group_box({bx2, 12, w2, 65}, "Operating Mode");
    // Listen is only available in automatic mode.
    if (ui.switch_("send", {bx2 + 10, 46, 46, 24}, s.sending(), !s.manual()) && !s.manual()) {
        s.set_send(!s.sending());
        out.push_back(Action::SettingsChanged);
    }
    ui.label(bx2 + 10 + 54, 47, send_text, 16);

    const Rect gear_btn{x0 + 328, 12, 65, 65};
    const float gw = 39, gh = 39 * kGearArtH / kGearArtW;
    if (ui.image_button("settings", gear_btn, gear_, {x0 + 341, 25 + (39 - gh) / 2, gw, gh}, settings_open_))
        settings_open_ = !settings_open_;

    // ---- Scrolling area -----------------------------------------------------
    const float top = 77 + (settings_open_ ? 16 : 6);
    p.push_clip({x0 + 16, top, 373, 524 - top});
    if (settings_open_) settings_page(ui, x0, top, s, st, out);
    else main_page(ui, x0, top, s, st, status, out);
    p.pop_clip();

    ui.overlays();
    return out;
}

void ControlPanel::stepper(ui::Ui& ui, const std::string& id, const Rect& box, const std::string& title, int which,
                           core::Session& s) {
    ui.group_box(box, title);
    // A 144 px row of three 40x26 buttons, centered in the content area.
    const float cx = box.x + 10 + std::round((box.w - 20 - 144) / 2);
    const float cy = box.y + 31;
    auto act = [&](int kind) {
        switch (which) {
            case 0: kind == 0 ? s.adjust_home_score(1) : kind == 1 ? s.adjust_home_score(-1) : s.reset_home_score(); break;
            case 1: kind == 0 ? s.adjust_visitor_score(1) : kind == 1 ? s.adjust_visitor_score(-1) : s.reset_visitor_score(); break;
            case 2: kind == 0 ? s.adjust_home_fouls(1) : kind == 1 ? s.adjust_home_fouls(-1) : s.reset_home_fouls(); break;
            case 3: kind == 0 ? s.adjust_visitor_fouls(1) : kind == 1 ? s.adjust_visitor_fouls(-1) : s.reset_visitor_fouls(); break;
            case 4: kind == 0 ? s.adjust_period(1) : kind == 1 ? s.adjust_period(-1) : s.reset_period(); break;
            default: break;
        }
    };
    if (ui.button(id + "/up", {cx, cy, 40, 26}, "\xe2\x96\xb2")) act(0);         // ▲
    if (ui.button(id + "/down", {cx + 52, cy, 40, 26}, "\xe2\x96\xbc")) act(1);  // ▼
    if (ui.button(id + "/reset", {cx + 104, cy, 40, 26}, "\xe2\x9f\xb2")) act(2);  // ⟲
}

void ControlPanel::main_page(ui::Ui& ui, float x0, float y, core::Session& s, core::AppSettings& st,
                             const Status& status, std::vector<Action>& out) {
    const bool wrestling = st.background == 2;
    const float lx = x0 + 16, rx = x0 + 211;

    // ---- Network | Project --------------------------------------------------
    ui.group_box({lx, y, 179, 95}, "Network");
    if (s.sending()) {
        ui.label(lx + 10, y + 33, "Broadcasting from:");
        ui.label(lx + 10, y + 57, status.local_ip, 14, 700);
    } else {
        ui.label(lx + 10, y + 33, "Source IP Address");
        if (!st.send_mode && !s.manual()) {
            const Rect dot{lx + 10 + ui.text_width("Source IP Address", 14) + 8, y + 38, 10, 10};
            ui.p().rect(dot, s.connected() ? core::Rgba{0x00, 0xE6, 0x76, 255} : core::Rgba{0xFF, 0x17, 0x44, 255}, 5);
            ui.tooltip("udp-dot", dot, s.connected() ? "UDP Connected" : "UDP Disconnected (No data received)");
        }
        ui::Ui::FieldOpts o;
        o.placeholder = "Empty = Auto";
        if (ui.text_field("source-ip", {lx + 10, y + 57, 159, 30}, source_ip_, o) == ui::Ui::FieldEvent::Finished) {
            st.source_ip = source_ip_;
            out.push_back(Action::SettingsChanged);
        }
    }

    ui.group_box({rx, y, 178, 95}, "Project");
    ui::Ui::ButtonOpts proj;
    proj.checked = status.projecting;
    if (ui.button("project", {rx + 10, y + 44, 75, 32}, status.projecting ? "Stop" : "Project", proj))
        out.push_back(Action::ToggleProjection);
    ui::Ui::ButtonOpts ndi;
    ndi.checked = status.ndi_streaming;
    ndi.enabled = status.ndi_available;
    if (ui.button("ndi", {rx + 93, y + 44, 75, 32}, status.ndi_streaming ? "Stop" : "NDI", ndi))
        out.push_back(Action::ToggleNdi);
    y += 95 + 4;

    if (!s.manual()) return;

    // ---- Team names (wrestling) ---------------------------------------------
    if (wrestling) {
        ui.group_box({lx, y, 373, 112}, "Team Names");
        ui::Ui::FieldOpts o;
        o.placeholder = "Home Name";
        std::string home = st.home_name;
        if (ui.text_field("wr-home", {lx + 10, y + 34, 353, 30}, home, o) == ui::Ui::FieldEvent::Changed) {
            s.set_home_name(home);
            out.push_back(Action::SettingsChanged);
        }
        o.placeholder = "Away Name";
        std::string away = st.opponent_name;
        if (ui.text_field("wr-away", {lx + 10, y + 72, 353, 30}, away, o) == ui::Ui::FieldEvent::Changed) {
            s.set_opponent_name(away);
            out.push_back(Action::SettingsChanged);
        }
        y += 112 + 4;
    }

    // ---- Clock (not wrestling) ----------------------------------------------
    if (!wrestling) {
        ui.group_box({lx, y, 373, 108}, "Clock");
        const float ry = y + 34;
        float cx = lx + 10;
        const bool running = s.board().clock_running;
        ui::Ui::FieldOpts mm;
        mm.placeholder = "MM";
        mm.max_digits = 2;
        auto commit = [&] {
            s.set_clock(std::min(to_int(minutes_), 99), std::min(to_int(seconds_), 59));
        };
        // Disabled while running: draw, but swallow edits.
        std::string mm_text = minutes_;
        if (ui.text_field("clock-mm", {cx, ry, 60, 30}, mm_text, mm) == ui::Ui::FieldEvent::Finished && !running) {
            minutes_ = mm_text;
            commit();
        } else if (!running) {
            minutes_ = mm_text;
        }
        cx += 60 + 8;
        ui.label(cx, ry + 6, ":");
        cx += ui.text_width(":", 14) + 8;
        ui::Ui::FieldOpts ss = mm;
        ss.placeholder = "SS";
        std::string ss_text = seconds_;
        if (ui.text_field("clock-ss", {cx, ry, 60, 30}, ss_text, ss) == ui::Ui::FieldEvent::Finished && !running) {
            seconds_ = ss_text;
            commit();
        } else if (!running) {
            seconds_ = ss_text;
        }
        cx += 60 + 8;
        const std::string ss_label = running ? "Stop" : "Start";
        if (ui.button("start-stop", {cx, ry, ui.text_width(ss_label, 14, 700) + 16, 32}, ss_label)) {
            if (running) s.stop_clock();
            else s.start_clock(std::min(to_int(minutes_), 99), std::min(to_int(seconds_), 59));
        }
        const float r2 = ry + 40;
        if (ui.switch_("count-down", {lx + 10, r2, 46, 24}, s.count_down(), !running) && !running)
            s.set_count_down(!s.count_down());
        ui.label(lx + 10 + 54, r2 + 2, s.count_down() ? "Counting Down" : "Counting Up");
        y += 108 + 4;
    }

    // ---- Steppers grid --------------------------------------------------------
    struct Cell {
        std::string title;
        int which;  // stepper kind, or -1 for the weight class box
    };
    std::vector<Cell> cells;
    cells.push_back({wrestling ? "Home Match Score" : "Home Score", 0});
    cells.push_back({wrestling ? "Away Match Score" : "Away Score", 1});
    if (st.show_fouls) {
        const char* hf = st.background == 0 ? "Home Sets" : wrestling ? "Home Team Score" : "Home Fouls";
        const char* af = st.background == 0 ? "Away Sets" : wrestling ? "Away Team Score" : "Away Fouls";
        cells.push_back({hf, 2});
        cells.push_back({af, 3});
    }
    cells.push_back({"Period", 4});
    if (wrestling) cells.push_back({"Weight Class", -1});

    for (std::size_t i = 0; i < cells.size(); ++i) {
        const bool left = i % 2 == 0;
        const Rect box{left ? lx : rx, y + static_cast<float>(i / 2) * 68, left ? 179.0f : 178.0f, 64};
        if (cells[i].which >= 0) {
            stepper(ui, "step" + std::to_string(cells[i].which), box, cells[i].title, cells[i].which, s);
        } else {
            ui.group_box(box, "Weight Class");
            ui::Ui::FieldOpts o;
            o.placeholder = "Enter weight class";
            std::string w = st.weight_class;
            if (ui.text_field("weight", {box.x + 10, box.y + 31, box.w - 20, 26}, w, o) ==
                ui::Ui::FieldEvent::Changed) {
                s.set_weight_class(w);
                out.push_back(Action::SettingsChanged);
            }
        }
    }
}

void ControlPanel::settings_page(ui::Ui& ui, float x0, float y, core::Session& s, core::AppSettings& st,
                                 std::vector<Action>& out) {
    const float lx = x0 + 16;
    auto select_row = [&](float x, float ry, const std::string& id, const std::string& text, Action act) {
        ui.label(x, ry + 3, text, 18);
        x += ui.text_width(text, 18) + 8;
        const float bw = ui.text_width("Select", 14, 700) + 16;
        if (ui.button(id, {x, ry, bw, 32}, "Select")) out.push_back(act);
        return x + bw;
    };

    // Colors and logos (two rows of two).
    float end = select_row(lx, y, "home-color", "Home Color", Action::PickHomeColor);
    select_row(end + 16, y, "home-logo", "Home Logo", Action::PickHomeLogo);
    y += 32 + 12;
    end = select_row(lx, y, "away-color", "Away Color", Action::PickAwayColor);
    select_row(end + 16, y, "away-logo", "Away Logo", Action::PickAwayLogo);
    y += 32 + 12;

    // Names. Fields grow with their text, like a TextField's implicit width.
    auto name_field = [&](const std::string& id, float x, float ry, std::string& value, const char* placeholder) {
        // TextField implicit width: text or placeholder, plus Basic's 10 px
        // left and 6 px right padding.
        const float w = std::max(ui.text_width(value, 16), ui.text_width(placeholder, 16)) + 16;
        ui::Ui::FieldOpts o;
        o.font_size = 16;
        o.placeholder = placeholder;
        std::string v = value;
        const bool changed = ui.text_field(id, {x, ry, w, 34}, v, o) == ui::Ui::FieldEvent::Changed;
        if (changed) value = v;
        return std::make_pair(changed, x + w);
    };
    ui.label(lx, y + 4, "Home Name", 18);
    std::string home = st.home_name;
    auto [home_changed, home_end] = name_field("home-name", lx + ui.text_width("Home Name", 18) + 8, y, home,
                                               "Enter Home Name");
    if (home_changed) {
        s.set_home_name(home);
        out.push_back(Action::SettingsChanged);
    }
    if (ui.switch_("local-names", {home_end + 8, y + 5, 46, 24}, st.local_names)) {
        st.local_names = !st.local_names;
        out.push_back(Action::SettingsChanged);
    }
    ui.label(home_end + 8 + 46 + 8, y + 4, "Local", 18);
    y += 34 + 12;

    ui.label(lx, y + 4, "Away Name", 18);
    std::string away = st.opponent_name;
    if (name_field("away-name", lx + ui.text_width("Away Name", 18) + 8, y, away, "Enter Opponent Name").first) {
        s.set_opponent_name(away);
        out.push_back(Action::SettingsChanged);
    }
    y += 34 + 12;

    select_row(lx, y, "font", "Team Name Font", Action::PickFont);
    y += 32 + 12;

    // Toggles.
    auto toggle = [&](const std::string& id, bool& value, const std::string& text) {
        if (ui.switch_(id, {lx, y, 46, 24}, value)) {
            value = !value;
            out.push_back(Action::SettingsChanged);
        }
        ui.label(lx + 54, y, text, 18);
        y += 25 + 12;
    };
    toggle("shot-clock", st.shot_clock, "Shot Clock");
    toggle("show-fouls", st.show_fouls, "Show Fouls/Sets/Team Score");
    toggle("logo", st.logo, st.logo ? "UEN Logo" : "Mascot Logo");

    // Sport.
    static const std::vector<std::string> kSports = {"Volleyball", "Basketball", "Wrestling"};
    ui.label(lx, y + 3, "Sport Mode", 18);
    const float cx = lx + ui.text_width("Sport Mode", 18) + 8;
    const int cur = std::clamp(st.background, 0, 2);
    // Basic ComboBox's implicit width: the shown text plus a fixed 87.9 px of
    // paddings, spacing and the 40 px indicator (measured from Qt).
    const float cw = ui.text_width(kSports[static_cast<std::size_t>(cur)], 18) + 87.9f;
    const int chosen = ui.combo("sport", {cx, y, cw, 32}, kSports, cur, 18);
    if (chosen >= 0 && chosen != st.background) {
        st.background = chosen;
        out.push_back(Action::SettingsChanged);
    }
    y += 32 + 12;

    ui::Ui::ButtonOpts big;
    big.font_size = 18;
    if (ui.button("clear", {lx, y, ui.text_width("Clear Graphics", 18, 700) + 16, 37}, "Clear Graphics", big))
        out.push_back(Action::ClearGraphics);
}

}  // namespace es::app
