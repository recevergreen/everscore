#include "app/ui/widgets.hpp"

#include <algorithm>
#include <cmath>

namespace es::app::ui {

namespace {

float ease_in_out_quad(float t) { return t < 0.5f ? 2 * t * t : 1 - std::pow(-2 * t + 2, 2.0f) / 2; }

std::size_t prev_char(const std::string& s, std::size_t i) {
    if (i == 0) return 0;
    --i;
    while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) --i;
    return i;
}

std::size_t next_char(const std::string& s, std::size_t i) {
    if (i >= s.size()) return s.size();
    ++i;
    while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) ++i;
    return i;
}

#ifdef __APPLE__
constexpr SDL_Keymod kShortcutMod = SDL_KMOD_GUI;
#else
constexpr SDL_Keymod kShortcutMod = SDL_KMOD_CTRL;
#endif

// Qt Quick Controls Basic palette bits used by the stock parts the QML kept.
constexpr Rgba kSelection{0x30, 0x8C, 0xC6, 255};
constexpr Rgba kComboArrow{0xC8, 0xC9, 0xCB, 255};
constexpr Rgba kHighlight{0xE4, 0xE4, 0xE4, 255};
constexpr Rgba kToolTipBase{0xFF, 0xFF, 0xDC, 255};
constexpr Rgba kToolTipBorder{0x9F, 0x9F, 0x9F, 255};

}  // namespace

Ui::Ui(Painter* painter) : p_(painter) {}

void Ui::on_event(const SDL_Event& e, float sx, float sy) {
    switch (e.type) {
        case SDL_EVENT_MOUSE_MOTION:
            mx_ = e.motion.x * sx;
            my_ = e.motion.y * sy;
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (e.button.button != SDL_BUTTON_LEFT) break;
            mx_ = e.button.x * sx;
            my_ = e.button.y * sy;
            down_ = pressed_ = true;
            double_click_ = e.button.clicks >= 2;
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (e.button.button != SDL_BUTTON_LEFT) break;
            mx_ = e.button.x * sx;
            my_ = e.button.y * sy;
            down_ = false;
            released_ = true;
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            wheel_ += e.wheel.y;
            break;
        case SDL_EVENT_WINDOW_MOUSE_LEAVE:
            mx_ = my_ = -1;
            break;
        case SDL_EVENT_KEY_DOWN:
            keys_.push_back(e);
            break;
        case SDL_EVENT_TEXT_INPUT:
            typed_ += e.text.text;
            break;
        default: break;
    }
}

void Ui::begin_frame(double now) {
    last_now_ = now_ == 0 ? now : now_;
    now_ = now;
    animating_ = false;
    claimed_press_ = false;
    tips_.clear();
    if (!pending_focus_.empty()) {
        focus_ = pending_focus_;
        pending_focus_.clear();
    }
}

void Ui::end_frame() {
    // A press that no widget took lands on the panel background, which takes
    // focus away from text fields (the QML's forceActiveFocus on the panel).
    background_click_ = pressed_ && !claimed_press_;
    if (background_click_) clear_focus();
    if (pressed_ && !claimed_press_ && !open_combo_.id.empty()) open_combo_ = {};
    if (released_) active_.clear();
    pressed_ = released_ = false;
    wheel_ = 0;
    double_click_ = false;
    keys_.clear();
    typed_.clear();
    next_blink_ = focus_.empty() ? 1e18 : now_ + 0.5 - std::fmod(now_ - caret_epoch_, 0.5);
}

void Ui::clear_focus() {
    focus_.clear();
    pending_focus_.clear();
}

bool Ui::hovered(const Rect& r) const {
    // Popups are modal for hover/click outside themselves.
    if (!open_combo_.id.empty() && open_combo_.rect().contains(mx_, my_)) return false;
    return r.contains(mx_, my_);
}

float Ui::anim(const std::string& key, float target, float duration) {
    auto it = anims_.find(key);
    if (it == anims_.end()) {
        anims_[key] = {target, target};
        return target;
    }
    auto& [value, tgt] = it->second;
    // Animations are stored as linear progress toward the target, eased on read.
    if (tgt != target) tgt = target;
    const float step = static_cast<float>(now_ - last_now_) / duration;
    if (value < tgt) value = std::min(tgt, value + step);
    else if (value > tgt) value = std::max(tgt, value - step);
    if (value != tgt) animating_ = true;
    return value;
}

float Ui::text_width(const std::string& text, float size, int weight) {
    TextStyle s;
    s.pixel_size = size;
    s.weight = weight;
    return p_->text_width(text, s);
}

float Ui::line_height(float size, int weight) {
    TextStyle s;
    s.pixel_size = size;
    s.weight = weight;
    return p_->line_height(s);
}

void Ui::label(float x, float y, const std::string& text, float size, int weight, Rgba color) {
    TextStyle s;
    s.pixel_size = size;
    s.weight = weight;
    s.color = color;
    p_->text(x, y, text, s);
}

void Ui::group_box(const Rect& r, const std::string& title) {
    p_->rect({r.x, r.y + 24, r.w, r.h - 24}, brand::kPanelBg, 6, brand::kStone, 1);
    label(r.x, r.y, title, 14, 900);
}

bool Ui::button(const std::string& id, const Rect& r, const std::string& text, const ButtonOpts& o) {
    const bool hover = o.enabled && hovered(r);
    if (o.enabled && pressed_ && hover && active_.empty()) {
        active_ = id;
        claimed_press_ = true;
    }
    const bool down = active_ == id && down_ && hover;
    const bool clicked = o.enabled && released_ && active_ == id && hover;

    p_->rect(r, (down || o.checked) ? brand::kForest : brand::kPanelBg, 4, hover ? brand::kForest : brand::kStone, 1);
    TextStyle s;
    s.pixel_size = o.font_size;
    s.weight = 700;
    s.color = (down || o.checked) ? brand::kCloud : o.enabled ? brand::kInk : brand::kStone;
    // contentItem: inset by Basic's padding (8 horizontal, 6 vertical),
    // centered both ways.
    const Rect c{r.x + 8, r.y + 6, r.w - 16, r.h - 12};
    const float tw = p_->text_width(text, s);
    const float th = p_->ascent(s) + (p_->line_height(s) - p_->ascent(s));
    const float lh = th;
    p_->push_clip(r);
    p_->text(c.x + (c.w - tw) / 2, c.y + (c.h - lh) / 2, text, s);
    p_->pop_clip();
    return clicked;
}

bool Ui::image_button(const std::string& id, const Rect& r, SDL_Texture* image, const Rect& ir, bool checked) {
    const bool hover = hovered(r);
    if (pressed_ && hover && active_.empty()) {
        active_ = id;
        claimed_press_ = true;
    }
    const bool down = active_ == id && down_ && hover;
    const bool clicked = released_ && active_ == id && hover;
    p_->rect(r, (down || checked) ? brand::kForest : brand::kPanelBg, 4, hover ? brand::kForest : brand::kStone, 1);
    p_->image(image, ir);
    return clicked;
}

bool Ui::switch_(const std::string& id, const Rect& r, bool checked, bool enabled) {
    const bool hover = hovered(r);
    if (pressed_ && hover && active_.empty()) {
        active_ = id;
        claimed_press_ = true;
    }
    const bool down = active_ == id && down_;
    const bool toggled = enabled && released_ && active_ == id && hover;
    const bool shown = toggled ? !checked : checked;

    const Rect track{r.x + 6, r.y + (r.h - 24) / 2, 46, 24};
    p_->rect(track, shown ? brand::kForest : brand::kPanelBg, 12, hover ? brand::kForest : brand::kStone, 1);
    const float t = ease_in_out_quad(anim(id + "/knob", shown ? 1.0f : 0.0f, 0.15f));
    const Rect knob{track.x + 2 + t * (46 - 20 - 4), track.y + 2, 20, 20};
    p_->rect(knob, down && enabled ? brand::kMossLight : brand::kCloud, 10, brand::kStone, 1);
    return toggled;
}

void Ui::edit_key(const std::string& id, EditState& st, std::string& text, const FieldOpts& o,
                  const SDL_KeyboardEvent& k, bool* changed, bool* finished) {
    (void)id;
    const bool shift = k.mod & SDL_KMOD_SHIFT;
    const bool shortcut = k.mod & kShortcutMod;
    const std::size_t lo = std::min(st.caret, st.anchor), hi = std::max(st.caret, st.anchor);
    auto erase_selection = [&] {
        if (lo == hi) return false;
        text.erase(lo, hi - lo);
        st.caret = st.anchor = lo;
        *changed = true;
        return true;
    };
    auto move = [&](std::size_t to) {
        st.caret = to;
        if (!shift) st.anchor = to;
    };
    switch (k.key) {
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            *finished = true;
            break;
        case SDLK_BACKSPACE:
            if (!erase_selection() && st.caret > 0) {
                const std::size_t p = prev_char(text, st.caret);
                text.erase(p, st.caret - p);
                st.caret = st.anchor = p;
                *changed = true;
            }
            break;
        case SDLK_DELETE:
            if (!erase_selection() && st.caret < text.size()) {
                text.erase(st.caret, next_char(text, st.caret) - st.caret);
                *changed = true;
            }
            break;
        case SDLK_LEFT:
            if (!shift && lo != hi) move(lo);
            else move(shortcut ? 0 : prev_char(text, st.caret));
            break;
        case SDLK_RIGHT:
            if (!shift && lo != hi) move(hi);
            else move(shortcut ? text.size() : next_char(text, st.caret));
            break;
        case SDLK_HOME:
        case SDLK_UP: move(0); break;
        case SDLK_END:
        case SDLK_DOWN: move(text.size()); break;
        case SDLK_A:
            if (shortcut) {
                st.anchor = 0;
                st.caret = text.size();
            }
            break;
        case SDLK_C:
        case SDLK_X:
            if (shortcut && lo != hi) {
                SDL_SetClipboardText(text.substr(lo, hi - lo).c_str());
                if (k.key == SDLK_X) erase_selection();
            }
            break;
        case SDLK_V:
            if (shortcut) {
                char* clip = SDL_GetClipboardText();
                std::string paste = clip ? clip : "";
                SDL_free(clip);
                paste.erase(std::remove_if(paste.begin(), paste.end(), [](char c) { return c == '\n' || c == '\r'; }),
                            paste.end());
                typed_ += paste;
            }
            break;
        default: break;
    }
    (void)o;
}

Ui::FieldEvent Ui::text_field(const std::string& id, const Rect& r, std::string& text, const FieldOpts& o) {
    EditState& st = edits_[id];
    st.caret = std::min(st.caret, text.size());
    st.anchor = std::min(st.anchor, text.size());
    const bool hover = hovered(r);
    bool changed = false, finished = false;

    TextStyle s;
    s.pixel_size = o.font_size;
    s.color = brand::kInk;
    const Rect inner{r.x + 10, r.y + 6, r.w - 20, r.h - 12};
    auto offset_at = [&](float x) {
        // Byte offset nearest to x within the field.
        const float local = x - inner.x + st.scroll;
        std::size_t best = 0;
        float best_d = 1e9f;
        for (std::size_t i = 0;; i = next_char(text, i)) {
            const float w = p_->text_width(text.substr(0, i), s);
            const float d = std::fabs(w - local);
            if (d < best_d) {
                best_d = d;
                best = i;
            }
            if (i >= text.size()) break;
        }
        return best;
    };

    if (pressed_ && hover && active_.empty()) {
        active_ = id;
        claimed_press_ = true;
        if (focus_ != id) {
            focus_ = id;
            st.before_edit = text;
        }
        caret_epoch_ = now_;
        if (double_click_) {
            st.anchor = 0;
            st.caret = text.size();
        } else {
            st.caret = st.anchor = offset_at(mx_);
        }
    } else if (active_ == id && down_) {
        st.caret = offset_at(mx_);
    } else if (pressed_ && !hover && focus_ == id) {
        focus_.clear();
        finished = true;
    }

    if (focus_ == id) {
        for (const SDL_Event& e : keys_) {
            edit_key(id, st, text, o, e.key, &changed, &finished);
            caret_epoch_ = now_;
        }
        if (!typed_.empty()) {
            std::string ins = typed_;
            if (o.max_digits > 0)
                ins.erase(std::remove_if(ins.begin(), ins.end(), [](char c) { return c < '0' || c > '9'; }),
                          ins.end());
            const std::size_t lo = std::min(st.caret, st.anchor), hi = std::max(st.caret, st.anchor);
            std::string next = text;
            next.replace(lo, hi - lo, ins);
            if (!ins.empty() && (o.max_digits == 0 || static_cast<int>(next.size()) <= o.max_digits)) {
                text = next;
                st.caret = st.anchor = lo + ins.size();
                changed = true;
            }
            caret_epoch_ = now_;
        }
        if (finished) focus_.clear();  // onAccepted: focus = false
    }

    // Keep the caret in view.
    const float caret_x = p_->text_width(text.substr(0, st.caret), s);
    if (caret_x - st.scroll > inner.w) st.scroll = caret_x - inner.w;
    if (caret_x - st.scroll < 0) st.scroll = caret_x;
    if (p_->text_width(text, s) <= inner.w) st.scroll = 0;

    const bool focused = focus_ == id;
    p_->rect(r, brand::kInputBg, 4, focused ? brand::kForest : brand::kStone, 1);
    const float lh = p_->line_height(s);
    const float ty = inner.y + (inner.h - lh) / 2;
    p_->push_clip(inner);
    if (text.empty()) {
        if (!o.placeholder.empty()) {
            TextStyle ph = s;
            ph.color = brand::kStone;
            p_->text(inner.x, ty, o.placeholder, ph);
        }
    } else {
        const std::size_t lo = std::min(st.caret, st.anchor), hi = std::max(st.caret, st.anchor);
        if (focused && lo != hi) {
            const float x0 = p_->text_width(text.substr(0, lo), s), x1 = p_->text_width(text.substr(0, hi), s);
            p_->rect({inner.x - st.scroll + x0, ty, x1 - x0, lh}, kSelection);
        }
        p_->text(inner.x - st.scroll, ty, text, s);
    }
    if (focused && std::fmod(now_ - caret_epoch_, 1.0) < 0.5) {
        const float x = std::round((inner.x - st.scroll + caret_x) * p_->scale()) / p_->scale();
        p_->rect({x, ty, 1.0f, lh}, brand::kInk);
    }
    p_->pop_clip();

    if (finished) return FieldEvent::Finished;
    return changed ? FieldEvent::Changed : FieldEvent::None;
}

int Ui::combo(const std::string& id, const Rect& r, const std::vector<std::string>& items, int current,
              float font_size, const std::string& placeholder, float item_h) {
    const bool open = open_combo_.id == id;
    const bool hover = !open && hovered(r);
    if (pressed_ && r.contains(mx_, my_) && active_.empty()) {
        active_ = id;
        claimed_press_ = true;
        if (open || items.empty()) {
            // An empty list has nothing to pick; don't open.
            open_combo_ = {};
        } else {
            open_combo_ = {id, r, items, current, font_size, item_h};
            // Start with the current row in view.
            if (current >= open_combo_.visible_rows()) open_combo_.scroll = current - open_combo_.visible_rows() + 1;
        }
    }
    p_->rect(r, brand::kInputBg, 4, hover ? brand::kForest : brand::kStone, 1);
    TextStyle s;
    s.pixel_size = font_size;
    s.color = brand::kInk;
    const bool has_current = current >= 0 && current < static_cast<int>(items.size());
    const std::string shown = has_current ? items[static_cast<std::size_t>(current)] : placeholder;
    if (!has_current) s.color = brand::kStone;
    p_->push_clip({r.x, r.y, r.w - 40, r.h});
    p_->text(r.x + 8, r.y + (r.h - p_->line_height(s)) / 2, shown, s);
    p_->pop_clip();

    // Basic style's double-arrow indicator: two chevrons in a 40x28 box.
    const float cx = r.right() - 20, cy = r.y + 2 + 14;
    chevron(cx, cy - 2.5f, true, kComboArrow);
    chevron(cx, cy + 2.5f, false, kComboArrow);

    if (combo_choice_id_ == id && combo_choice_ >= 0) {
        const int c = combo_choice_;
        combo_choice_ = -1;
        combo_choice_id_.clear();
        return c;
    }
    return -1;
}

void Ui::chevron(float cx, float y, bool up, Rgba color, float hw) {
    const float hh = hw * 0.72f, t = 1.4f;
    const float dy = up ? -hh : hh;
    const SDL_FPoint a{cx - hw, y}, b{cx, y + dy}, c{cx + hw, y};
    auto seg = [&](SDL_FPoint p0, SDL_FPoint p1) {
        const float steps = 12;
        for (int i = 0; i <= steps; ++i) {
            const float k = i / steps;
            p_->rect({p0.x + (p1.x - p0.x) * k - t / 2, p0.y + (p1.y - p0.y) * k - t / 2, t, t}, color, t / 2);
        }
    };
    seg(a, b);
    seg(b, c);
}

int Ui::dropdown_button(const std::string& id, const Rect& r, const Rect& anchor,
                        const std::vector<std::string>& items, int current, float font_size) {
    const bool open = open_combo_.id == id;
    const bool hover = !open && hovered(r);
    if (pressed_ && r.contains(mx_, my_) && active_.empty()) {
        active_ = id;
        claimed_press_ = true;
        if (open || items.empty()) open_combo_ = {};
        else open_combo_ = {id, anchor, items, current, font_size, 32};
    }
    p_->rect(r, open ? brand::kForest : brand::kPanelBg, 4, hover || open ? brand::kForest : brand::kStone, 1);
    chevron(r.x + r.w / 2, r.y + r.h / 2 - 2, false, open ? brand::kCloud : brand::kInk, 5.0f);
    if (combo_choice_id_ == id && combo_choice_ >= 0) {
        const int c = combo_choice_;
        combo_choice_ = -1;
        combo_choice_id_.clear();
        return c;
    }
    return -1;
}

void Ui::tooltip(const std::string& id, const Rect& r, const std::string& text) {
    if (r.contains(mx_, my_)) {
        if (!hover_since_.count(id)) hover_since_[id] = now_;
        tips_.push_back({r, text});
    } else {
        hover_since_.erase(id);
    }
}

void Ui::overlays() {
    for (const Tip& t : tips_) {
        const float tw = text_width(t.text, 13);
        const float w = tw + 12, h = line_height(13) + 12;
        float x = t.r.x + t.r.w / 2 - w / 2;
        const float y = t.r.y - h - 3;
        p_->rect({x, y, w, h}, kToolTipBase, 0, kToolTipBorder, 1);
        label(x + 6, y + 6, t.text, 13);
    }

    if (open_combo_.id.empty()) return;
    const float item_h = open_combo_.item_h;
    const Rect pop = open_combo_.rect();
    const int rows = open_combo_.visible_rows();
    const int max_scroll = std::max(0, static_cast<int>(open_combo_.items.size()) - rows);
    if (wheel_ != 0 && pop.contains(mx_, my_))
        open_combo_.scroll = std::clamp(open_combo_.scroll - static_cast<int>(std::round(wheel_)), 0, max_scroll);
    p_->rect(pop, brand::kPanelBg, 4, brand::kStone, 1);
    if (max_scroll > 0) {
        // A thin indicator of where the visible rows sit in the list.
        const float track = pop.h - 8;
        const float thumb = std::max(16.0f, track * static_cast<float>(rows) / static_cast<float>(open_combo_.items.size()));
        const float ty = pop.y + 4 + (track - thumb) * static_cast<float>(open_combo_.scroll) / static_cast<float>(max_scroll);
        p_->rect({pop.right() - 6, ty, 3, thumb}, brand::kStone, 1.5f);
    }
    for (int vi = 0; vi < rows; ++vi) {
        const std::size_t i = static_cast<std::size_t>(vi + open_combo_.scroll);
        if (i >= open_combo_.items.size()) break;
        const Rect row{pop.x + 1, pop.y + 1 + static_cast<float>(vi) * item_h, pop.w - 2, item_h};
        const bool hover = row.contains(mx_, my_);
        if (hover || static_cast<int>(i) == open_combo_.current) p_->rect(row, kHighlight);
        TextStyle s;
        s.pixel_size = open_combo_.font_size;
        s.color = brand::kInk;
        p_->text(row.x + 12, row.y + (item_h - p_->line_height(s)) / 2, open_combo_.items[i], s);
        if (released_ && hover) {
            combo_choice_ = static_cast<int>(i);
            combo_choice_id_ = open_combo_.id;
            open_combo_ = {};
            claimed_press_ = true;
            return;
        }
        if (pressed_ && hover) claimed_press_ = true;
    }
}

}  // namespace es::app::ui
