#include "app/scorebug.hpp"

#include <SDL3_image/SDL_image.h>

#include <algorithm>
#include <cctype>
#include <cmath>

#include "core/color.hpp"

namespace es::app {

namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// QML stored chosen files as URLs ("file:///Users/x/My%20Logo.png").
std::string url_to_path(const std::string& url) {
    std::string s = url;
    if (s.rfind("file://", 0) == 0) s = s.substr(7);
#ifdef _WIN32
    // file:///C:/x -> C:/x
    if (s.size() > 2 && s[0] == '/' && s[2] == ':') s = s.substr(1);
#endif
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            out += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

std::vector<std::string> split_words(const std::string& text) {
    std::vector<std::string> words;
    std::string cur;
    for (char c : text) {
        if (c == ' ' || c == '\t') {
            if (!cur.empty()) words.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) words.push_back(cur);
    return words;
}

// Width as Qt wraps and centers by: the shaped advance width. SDL_ttf's own
// measurement also counts ink overhanging the last glyph's advance, which for
// an italic like Serpentine is 20 px at 400 px and shifts the centering.
int text_width(TTF_Font* font, const std::string& s) {
    int w = 0, h = 0;
    TTF_GetStringSize(font, s.c_str(), 0, &w, &h);
    // Last code point.
    std::size_t i = s.size();
    while (i > 0 && (static_cast<unsigned char>(s[i - 1]) & 0xC0) == 0x80) --i;
    if (i == 0) return w;
    const char* p = s.c_str() + i - 1;
    std::size_t left = s.size() - (i - 1);
    const Uint32 last = SDL_StepUTF8(&p, &left);
    int maxx = 0, advance = 0;
    if (TTF_GetGlyphMetrics(font, last, nullptr, &maxx, nullptr, nullptr, &advance) && maxx > advance)
        w -= maxx - advance;
    return w;
}

// Greedy word wrap at `max_width`. Returns false when a single word is wider
// than the line, which with word wrapping means the size does not fit.
bool wrap(TTF_Font* font, const std::string& text, float max_width, std::vector<std::string>* lines) {
    lines->clear();
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t nl = text.find('\n', start);
        const std::string para = text.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        std::string line;
        for (const std::string& word : split_words(para)) {
            if (text_width(font, word) > max_width) return false;
            const std::string candidate = line.empty() ? word : line + " " + word;
            if (!line.empty() && text_width(font, candidate) > max_width) {
                lines->push_back(line);
                line = word;
            } else {
                line = candidate;
            }
        }
        lines->push_back(line);
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    return true;
}

// QML Text's lineHeight: 0.8, proportional.
constexpr float kLineHeight = 0.8f;

}  // namespace

Scorebug::Scorebug(SDL_Renderer* renderer, std::string asset_root, FontLibrary* fonts)
    : renderer_(renderer), root_(std::move(asset_root)), fonts_(fonts) {}

Scorebug::~Scorebug() {
    for (auto& [path, tex] : textures_)
        if (tex) SDL_DestroyTexture(tex);
    for (auto* cache : {&home_names_, &opponent_names_})
        for (NameBlock& b : *cache)
            for (SDL_Texture* t : b.lines) SDL_DestroyTexture(t);
}

SDL_Texture* Scorebug::texture(const std::string& path) {
    if (auto it = textures_.find(path); it != textures_.end()) return it->second;
    SDL_Texture* tex = IMG_LoadTexture(renderer_, path.c_str());
    if (!tex) {
        SDL_Log("image %s: %s", path.c_str(), SDL_GetError());
    } else {
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    }
    textures_[path] = tex;  // cache failures too, so a missing file is logged once
    return tex;
}

SDL_FRect Scorebug::map(float x, float y, float w, float h) const {
    return {dst_.x + x * scale_, dst_.y + y * scale_, w * scale_, h * scale_};
}

void Scorebug::image(const std::string& path, float x, float y, float w, float h, float opacity) {
    if (opacity <= 0.0f) return;
    SDL_Texture* tex = texture(root_ + path);
    if (!tex) return;
    const SDL_FRect d = map(x, y, w, h);
    SDL_SetTextureAlphaModFloat(tex, opacity);
    SDL_RenderTexture(renderer_, tex, nullptr, &d);
}

// A filmstrip: frames stacked vertically, each exactly w x h source pixels.
void Scorebug::strip(const std::string& name, float x, float y, float w, float h, int frame, float opacity) {
    if (opacity <= 0.0f) return;
    SDL_Texture* tex = texture(root_ + "media/" + name + ".png");
    if (!tex) return;
    const SDL_FRect src{0.0f, h * static_cast<float>(frame), w, h};
    const SDL_FRect d = map(x, y, w, h);
    SDL_SetTextureAlphaModFloat(tex, opacity);
    SDL_RenderTexture(renderer_, tex, &src, &d);
}

bool Scorebug::logo(const std::string& url, float x, float y, float w, float h, float opacity) {
    if (url.empty()) return false;
    SDL_Texture* tex = texture(url_to_path(url));
    if (!tex) return false;
    float tw = 0, th = 0;
    SDL_GetTextureSize(tex, &tw, &th);
    if (tw <= 0 || th <= 0) return false;
    // PreserveAspectFit, centered.
    const float s = std::min(w / tw, h / th);
    const float fw = tw * s, fh = th * s;
    const SDL_FRect d = map(x + (w - fw) / 2, y + (h - fh) / 2, fw, fh);
    SDL_SetTextureAlphaModFloat(tex, opacity);
    SDL_RenderTexture(renderer_, tex, nullptr, &d);
    return true;
}

void Scorebug::rect(float x, float y, float w, float h, const std::string& color, float opacity) {
    const core::Rgba c = core::parse_color(color).value_or(core::Rgba{0, 0, 0, 255});
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b,
                           static_cast<Uint8>(std::lround(c.a * opacity)));
    const SDL_FRect d = map(x, y, w, h);
    SDL_RenderFillRect(renderer_, &d);
}

// The team name: bold, white, centered, word-wrapped, and as large as fits
// (QML Text.Fit between 10 and 200 px) inside the plate minus 50 px margins.
void Scorebug::name(std::vector<NameBlock>& cache, const std::string& text, const std::string& family, float x, float y,
                    float w, float h) {
    constexpr float kMargin = 50.0f;
    const FontFace face = fonts_->face(family, true);
    const float box_w = (w - 2 * kMargin) * scale_;
    const float box_h = h * scale_;
    const std::string key = text + '\x1f' + face.path + '#' + std::to_string(face.face) + (face.synthetic_bold ? "b" : "") + '@' +
                            std::to_string(box_w) + 'x' + std::to_string(box_h);

    // A few layouts per plate: the window, the NDI feed and a screenshot can
    // each draw at their own size without re-rendering every frame.
    NameBlock* found = nullptr;
    for (NameBlock& nb : cache)
        if (nb.key == key) found = &nb;
    if (!found) {
        if (cache.size() >= 3) {
            for (SDL_Texture* t : cache.front().lines) SDL_DestroyTexture(t);
            cache.erase(cache.begin());
        }
        cache.emplace_back();
        found = &cache.back();
    }
    NameBlock& b = *found;

    if (b.key != key) {
        for (SDL_Texture* t : b.lines) SDL_DestroyTexture(t);
        b = NameBlock{};
        b.key = key;

        auto layout = [&](int design_px, std::vector<std::string>* lines, TTF_Font** out) {
            const int px = std::max(1, static_cast<int>(std::lround(design_px * scale_)));
            TTF_Font* font = fonts_->open(face, px);
            if (!font) return false;
            *out = font;
            if (!wrap(font, text, box_w, lines)) return false;
            // Qt's proportional lineHeight shrinks the step between lines;
            // the last line still takes its full height.
            const float h = static_cast<float>(TTF_GetFontHeight(font));
            return (static_cast<float>(lines->size()) - 1.0f) * kLineHeight * h + h <= box_h;
        };

        std::vector<std::string> lines;
        TTF_Font* font = nullptr;
        int lo = 10, hi = 200, best = 10;
        while (lo <= hi) {
            const int mid = (lo + hi) / 2;
            if (layout(mid, &lines, &font)) {
                best = mid;
                lo = mid + 1;
            } else {
                hi = mid - 1;
            }
        }
        layout(best, &lines, &font);
        if (!font) return;

        if (SDL_getenv("ES_DEBUG_TEXT"))
            SDL_Log("name '%s': %zu lines, px %d, height %d", text.c_str(), lines.size(),
                    static_cast<int>(std::lround(best * scale_)), TTF_GetFontHeight(font));
        b.line_step = kLineHeight * static_cast<float>(TTF_GetFontHeight(font));
        // Qt quirk, reproduced: with Text.Fit, the lineHeight offset that
        // centers the shortened lines is computed from the declared 200 px
        // font rather than the size Fit chose, so shrunk names sit higher by
        // (1 - lineHeight) / 2 of the height difference.
        if (TTF_Font* declared = fonts_->open(face, std::max(1, static_cast<int>(std::lround(200 * scale_)))))
            b.qt_fit_shift = (1.0f - kLineHeight) / 2.0f *
                             static_cast<float>(TTF_GetFontHeight(declared) - TTF_GetFontHeight(font));
        b.block_height = b.line_step * static_cast<float>(lines.size() - 1) +
                         static_cast<float>(TTF_GetFontHeight(font));
        for (const std::string& line : lines) {
            SDL_Texture* t = nullptr;
            float lw = 0;
            if (!line.empty()) {
                if (SDL_Surface* s = TTF_RenderText_Blended(font, line.c_str(), 0, SDL_Color{255, 255, 255, 255})) {
                    t = SDL_CreateTextureFromSurface(renderer_, s);
                    lw = static_cast<float>(text_width(font, line));
                    SDL_DestroySurface(s);
                }
            }
            b.lines.push_back(t);
            b.line_widths.push_back(lw);
        }
    }

    const SDL_FRect area = map(x + kMargin, y, w - 2 * kMargin, h);
    float top = area.y + (area.h - b.block_height) / 2.0f - b.qt_fit_shift;
    for (std::size_t i = 0; i < b.lines.size(); ++i) {
        SDL_Texture* t = b.lines[i];
        if (t) {
            float tw = 0, th = 0;
            SDL_GetTextureSize(t, &tw, &th);
            // Center the advance width; the surface's pen origin is its left edge.
            const SDL_FRect d{std::round(area.x + (area.w - b.line_widths[i]) / 2.0f), std::round(top), tw, th};
            SDL_RenderTexture(renderer_, t, nullptr, &d);
        }
        top += b.line_step;
    }
}

void Scorebug::draw(const SDL_FRect& dst, const core::Scoreboard& g, const core::AppSettings& s) {
    dst_ = dst;
    scale_ = dst.w / kDesignWidth;

    // viewportToStream's own fill, visible only where artwork is transparent.
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(renderer_, 0x22, 0x8b, 0x22, 255);  // forestgreen
    SDL_RenderFillRect(renderer_, &dst);

    static const char* kBackgrounds[] = {"media/volleyballbg.png", "media/basketballbg.png", "media/wrestlingbg.png"};
    image(kBackgrounds[s.background_art()], 0, 0, kDesignWidth, kDesignHeight);

    logo(s.home_logo, 38, 29, 1051, 319);
    logo(s.opponent_logo, 38, 363, 1048, 324);
    rect(38, 30, 1048, 315, s.home_color, 0.5f);
    rect(38, 363, 1048, 324, s.opponent_color, 0.5f);

    const bool fast = g.fast_clock();
    const int t = g.clock_tenths;
    const int secs_total = t / 10;
    const int minutes = secs_total / 60, seconds = secs_total % 60, tenths = t % 10;
    if (fast || t > 0)
        image(fast ? "media/decimalpoint.png" : "media/colon.png", fast ? 1523.0f : 1409.0f, 833, 65, 163);

    auto on = [](bool b) { return b ? 1.0f : 0.0f; };
    const int vs = g.visitor_score, hs = g.home_score;
    image("media/awayHundreds.png", 1089, 361, 161, 325, on(vs >= 100));
    strip("awayTens", 1263, 361, 200, 325, (vs / 10) % 10, on(vs >= 10));
    strip("awayOnes", 1470, 362, 225, 324, vs % 10);
    strip("awaySmallTens", 1695, 361, 114, 195, (g.visitor_fouls / 10) % 10, on(g.visitor_fouls >= 10));
    strip("awaySmallOnes", 1810, 361, 110, 196, g.visitor_fouls % 10);

    if (fast) {
        strip("fastTens", 1077, 716, 208, 339, (seconds / 10) % 10);
        strip("fastOnes", 1291, 717, 218, 338, seconds % 10);
        strip("fastTenths", 1603, 715, 224, 340, tenths);
    }

    image("media/homeHundreds.png", 1089, 20, 177, 324, on(hs >= 100));
    strip("homeTens", 1260, 20, 201, 323, (hs / 10) % 10, on(hs >= 10));
    strip("homeOnes", 1465, 21, 230, 322, hs % 10);
    strip("homeSmallTens", 1697, 21, 115, 194, (g.home_fouls / 10) % 10, on(g.home_fouls >= 10));
    strip("homeSmallOnes", 1810, 21, 110, 196, g.home_fouls % 10);

    if (!fast) {
        strip("minuteTens", 1016, 756, 184, 252, (minutes / 10) % 10);
        strip("minuteOnes", 1206, 759, 185, 245, minutes % 10);
    }
    strip("period", 165, 818, 181, 220, std::clamp(g.period, 0, 9));
    if (!fast) {
        strip("secondTens", 1487, 762, 189, 248, (seconds / 10) % 10);
        strip("secondOnes", 1674, 761, 193, 235, seconds % 10);
    }
    if (s.shows_shot_clock()) {
        strip("shotTens", 524, 763, 185, 240, (g.shot / 10) % 10);
        strip("shotOnes", 712, 767, 176, 236, g.shot % 10);
    }

    if (!s.shows_fouls()) image("media/coverfouls.png", 1695, 0, 225, 687);
    if (!s.shows_shot_clock()) {
        // The Geoduck, unless a custom logo is on and its image loads.
        const bool custom = s.custom_logo && logo(s.custom_logo_file, 491, 720, 423, 322, 1.0f);
        if (!custom) image("media/speedykick.png", 491, 720, 423, 322);
    }

    const bool wrestling = s.wrestling();
    const bool heavy = core::is_heavyweight(s.weight_class);
    if (wrestling) {
        image("media/wrestlingclockcover.png", 1010, 720, 858, 320);
        if (!heavy) {
            const int w = core::weight_class_number(s.weight_class);
            strip("wgHundreds", 1183, 805, 177, 235, (w / 100) % 10, on(w >= 100));
            strip("wgTens", 1361, 805, 172, 235, (w / 10) % 10, on(w >= 10));
            strip("wgOnes", 1533, 805, 179, 235, w % 10);
        } else {
            image("media/heavy.png", 1010, 812, 858, 228);
        }
    }

    const bool serpentine = lower(s.font_family).find("serpentine") != std::string::npos;
    name(home_names_, serpentine ? lower(s.home_name) : s.home_name, s.font_family, 38, 29, 1051, 319);
    name(opponent_names_, serpentine ? lower(s.opponent_name) : s.opponent_name, s.font_family, 38, 363, 1048, 324);
}

}  // namespace es::app
