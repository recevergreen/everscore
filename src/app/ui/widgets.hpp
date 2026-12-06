#pragma once

#include <SDL3/SDL.h>

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "app/ui/painter.hpp"

namespace es::app::ui {

// The brand palette from the QML.
namespace brand {
inline constexpr Rgba kForest{0x26, 0x67, 0x26, 255};
inline constexpr Rgba kForestDark{0x00, 0x49, 0x2C, 255};
inline constexpr Rgba kMoss{0x67, 0x96, 0x3A, 255};
inline constexpr Rgba kMossLight{0xCF, 0xE5, 0xB5, 255};
inline constexpr Rgba kStone{0x9A, 0xA5, 0xA0, 255};
inline constexpr Rgba kCloud{0xFF, 0xFF, 0xFF, 255};
inline constexpr Rgba kInk{0x3A, 0x3F, 0x3D, 255};
inline constexpr Rgba kDarkBg{0xED, 0xF0, 0xEE, 255};
inline constexpr Rgba kPanelBg{0xFF, 0xFF, 0xFF, 255};
inline constexpr Rgba kInputBg{0xF4, 0xF6, 0xF5, 255};
inline constexpr Rgba kClear{0, 0, 0, 0};
}  // namespace brand

// One text field's editing state.
struct EditState {
    std::size_t caret = 0;   // byte offset
    std::size_t anchor = 0;  // selection anchor; == caret when nothing selected
    float scroll = 0;        // horizontal scroll, logical px
    std::string before_edit;
};

// Immediate-mode widgets drawn to look like the QML's Brand components.
// Each frame: begin_frame(), the panel calls widgets in paint order, then
// end_frame(). Widgets that respond to input return what happened.
class Ui {
public:
    explicit Ui(Painter* painter);

    // Input, fed from SDL events between frames (logical coordinates).
    void on_event(const SDL_Event& e, float window_scale_x, float window_scale_y);

    void begin_frame(double now);
    void end_frame();
    // True while something animates or a caret blinks; the app keeps drawing.
    bool wants_frames() const { return animating_ || !focus_.empty(); }
    // The next time a redraw is needed just for the caret blink.
    double next_blink() const { return next_blink_; }
    bool has_text_focus() const { return !focus_.empty(); }
    void clear_focus();

    Painter& p() { return *p_; }

    // ---- Brand components ----------------------------------------------
    // GroupBox: title (14 px, black weight) above a white card from y+24.
    void group_box(const Rect& r, const std::string& title);

    struct ButtonOpts {
        float font_size = 14;
        bool checked = false;
        bool enabled = true;
    };
    // Returns true on click (press and release inside).
    bool button(const std::string& id, const Rect& r, const std::string& text, const ButtonOpts& o);
    bool button(const std::string& id, const Rect& r, const std::string& text) {
        return button(id, r, text, ButtonOpts{});
    }
    // A button showing an image instead of text (the settings gear).
    bool image_button(const std::string& id, const Rect& r, SDL_Texture* image, const Rect& image_rect,
                      bool checked);

    // Switch: 46x24 indicator drawn 6 px in from r.x (Qt's leftPadding),
    // knob sliding over 150 ms. Returns true when toggled by the user.
    bool switch_(const std::string& id, const Rect& r, bool checked, bool enabled = true);

    struct FieldOpts {
        float font_size = 13;  // the platform default font, as -1 resolves on macOS
        std::string placeholder;
        int max_digits = 0;    // > 0: digits only, at most this many
    };
    enum class FieldEvent { None, Changed, Finished };
    // Text field editing `text` in place. Changed fires on each edit;
    // Finished on Enter or losing focus (QML editingFinished).
    FieldEvent text_field(const std::string& id, const Rect& r, std::string& text, const FieldOpts& o);

    // Combo box; returns the newly chosen index or -1. With `current` < 0
    // the placeholder shows, in the field-placeholder color.
    int combo(const std::string& id, const Rect& r, const std::vector<std::string>& items, int current,
              float font_size, const std::string& placeholder = {}, float item_h = 40);
    // A square button with a down chevron that opens a list below `anchor`
    // (popup x, width and the y it hangs from). Returns the chosen index or -1.
    int dropdown_button(const std::string& id, const Rect& button, const Rect& anchor,
                        const std::vector<std::string>& items, int current, float font_size);
    // Draws open combo popups last, above everything; call before end_frame.
    void overlays();

    void label(float x, float y, const std::string& text, float size = 14, int weight = 400,
               Rgba color = brand::kInk);
    float text_width(const std::string& text, float size, int weight = 400);
    float line_height(float size, int weight = 400);

    // Hover tooltip for a rect.
    void tooltip(const std::string& id, const Rect& r, const std::string& text);

    // A click landed on nothing interactive (the panel background).
    bool background_clicked() const { return background_click_; }

private:
    bool hovered(const Rect& r) const;
    float anim(const std::string& key, float target, float duration);
    void edit_key(const std::string& id, EditState& st, std::string& text, const FieldOpts& o,
                  const SDL_KeyboardEvent& k, bool* changed, bool* finished);

    Painter* p_;
    double now_ = 0, last_now_ = 0;
    float mx_ = -1, my_ = -1;
    bool down_ = false, pressed_ = false, released_ = false;
    float wheel_ = 0;
    bool double_click_ = false;
    std::string active_;      // widget holding the mouse
    std::string focus_;       // text field with keyboard focus
    std::string pending_focus_;
    bool claimed_press_ = false;
    bool background_click_ = false;
    std::vector<SDL_Event> keys_;
    std::string typed_;
    std::map<std::string, EditState> edits_;
    std::map<std::string, std::pair<float, float>> anims_;  // value, target
    bool animating_ = false;
    double caret_epoch_ = 0;
    double next_blink_ = 1e18;
    std::map<std::string, double> hover_since_;

    struct ComboPopup {
        std::string id;
        Rect anchor;  // popup spans anchor.x..+w, hanging from anchor.bottom()
        std::vector<std::string> items;
        int current = -1;
        float font_size = 14;
        float item_h = 40;
        int scroll = 0;  // first visible row, when the list is taller than the window
        // Rows that fit between the anchor and the bottom of the window.
        int visible_rows() const {
            const int fit = std::max(1, static_cast<int>((kWindowBottom - anchor.bottom() - 2) / item_h));
            return std::min(static_cast<int>(items.size()), fit);
        }
        Rect rect() const {
            return {anchor.x, anchor.bottom(), anchor.w, static_cast<float>(visible_rows()) * item_h + 2};
        }
        static constexpr float kWindowBottom = 536;
    };
    void chevron(float cx, float cy, bool up, Rgba color, float half_width = 5.5f);
    ComboPopup open_combo_;
    int combo_choice_ = -1;
    std::string combo_choice_id_;
    struct Tip {
        Rect r;
        std::string text;
    };
    std::vector<Tip> tips_;
};

}  // namespace es::app::ui
