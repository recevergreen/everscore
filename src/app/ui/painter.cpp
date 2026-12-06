#include "app/ui/painter.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>

namespace es::app::ui {

namespace {

SDL_FColor fcolor(Rgba c, float alpha_scale = 1.0f) {
    return SDL_FColor{c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f * alpha_scale};
}

// Outline of a rounded rectangle in device pixels, clockwise.
std::vector<SDL_FPoint> rounded_outline(float x, float y, float w, float h, float r) {
    std::vector<SDL_FPoint> pts;
    r = std::max(0.0f, std::min(r, std::min(w, h) / 2.0f));
    if (r < 0.01f) {
        pts = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
        return pts;
    }
    const int segs = std::max(3, static_cast<int>(std::ceil(r * 0.75f)));
    const float cx[4] = {x + w - r, x + w - r, x + r, x + r};
    const float cy[4] = {y + r, y + h - r, y + h - r, y + r};
    const float start[4] = {-SDL_PI_F / 2, 0, SDL_PI_F / 2, SDL_PI_F};
    for (int c = 0; c < 4; ++c) {
        for (int i = 0; i <= segs; ++i) {
            const float a = start[c] + (SDL_PI_F / 2) * static_cast<float>(i) / static_cast<float>(segs);
            pts.push_back({cx[c] + r * std::cos(a), cy[c] + r * std::sin(a)});
        }
    }
    return pts;
}

// Precise ascent/descent per face, as fractions of the pixel size, measured
// once at a large size: SDL_ttf rounds metrics to whole pixels.
struct FaceMetrics {
    float ascent = 0.75f, descent = 0.25f;
};

}  // namespace

Painter::Painter(SDL_Renderer* r, FontLibrary* fonts) : r_(r), fonts_(fonts) {}

Painter::~Painter() {
    for (auto& [k, t] : text_cache_)
        if (t.tex) SDL_DestroyTexture(t.tex);
}

void Painter::begin(float scale) {
    scale_ = scale;
    SDL_SetRenderDrawBlendMode(r_, SDL_BLENDMODE_BLEND);
}

void Painter::end() {
    for (auto it = text_cache_.begin(); it != text_cache_.end();) {
        if (++it->second.age > 120) {
            if (it->second.tex) SDL_DestroyTexture(it->second.tex);
            it = text_cache_.erase(it);
        } else {
            ++it;
        }
    }
}

// Convex polygon with a one-device-pixel antialiased edge: the polygon inset
// by half a pixel is solid; a strip out to half a pixel outside fades to clear.
void Painter::fill_polygon(const std::vector<SDL_FPoint>& pts, Rgba c) {
    const int n = static_cast<int>(pts.size());
    if (n < 3 || c.a == 0) return;
    verts_.clear();
    indices_.clear();
    const SDL_FColor solid = fcolor(c);
    const SDL_FColor clear = fcolor(c, 0.0f);
    for (int i = 0; i < n; ++i) {
        const SDL_FPoint p = pts[static_cast<std::size_t>(i)];
        const SDL_FPoint a = pts[static_cast<std::size_t>((i + n - 1) % n)];
        const SDL_FPoint b = pts[static_cast<std::size_t>((i + 1) % n)];
        // Outward normals of the two edges (clockwise winding in y-down).
        auto normal = [](SDL_FPoint from, SDL_FPoint to) {
            float dx = to.x - from.x, dy = to.y - from.y;
            const float len = std::sqrt(dx * dx + dy * dy);
            if (len < 1e-5f) return SDL_FPoint{0, 0};
            return SDL_FPoint{dy / len, -dx / len};
        };
        const SDL_FPoint n1 = normal(a, p), n2 = normal(p, b);
        SDL_FPoint nm{n1.x + n2.x, n1.y + n2.y};
        const float len = std::sqrt(nm.x * nm.x + nm.y * nm.y);
        if (len > 1e-5f) {
            // Scale so the offset is 0.5 px along each edge normal.
            const float dot = (nm.x * n1.x + nm.y * n1.y) / len;
            const float k = 0.5f / std::max(dot, 0.25f) / len;
            nm = {nm.x * k, nm.y * k};
        }
        verts_.push_back({{p.x - nm.x, p.y - nm.y}, solid, {0, 0}});
        verts_.push_back({{p.x + nm.x, p.y + nm.y}, clear, {0, 0}});
    }
    for (int i = 1; i + 1 < n; ++i) {
        indices_.push_back(0);
        indices_.push_back(2 * i);
        indices_.push_back(2 * (i + 1));
    }
    for (int i = 0; i < n; ++i) {
        const int j = (i + 1) % n;
        const int in_i = 2 * i, out_i = 2 * i + 1, in_j = 2 * j, out_j = 2 * j + 1;
        indices_.insert(indices_.end(), {in_i, out_i, out_j, in_i, out_j, in_j});
    }
    SDL_RenderGeometry(r_, nullptr, verts_.data(), static_cast<int>(verts_.size()), indices_.data(),
                       static_cast<int>(indices_.size()));
}

void Painter::rect(const Rect& r, Rgba fill, float radius, Rgba border, float border_width) {
    const float s = scale_;
    const bool has_border = border_width > 0 && border.a > 0;
    if (radius <= 0) {
        // Crisp, pixel-snapped like an unrotated, unrounded Qt Rectangle.
        const float x0 = std::round(r.x * s), y0 = std::round(r.y * s);
        const float x1 = std::round(r.right() * s), y1 = std::round(r.bottom() * s);
        if (has_border) {
            const float b = std::max(1.0f, std::round(border_width * s));
            SDL_SetRenderDrawColor(r_, border.r, border.g, border.b, border.a);
            const SDL_FRect edges[4] = {{x0, y0, x1 - x0, b}, {x0, y1 - b, x1 - x0, b},
                                        {x0, y0 + b, b, y1 - y0 - 2 * b}, {x1 - b, y0 + b, b, y1 - y0 - 2 * b}};
            SDL_RenderFillRects(r_, edges, 4);
            if (fill.a) {
                SDL_SetRenderDrawColor(r_, fill.r, fill.g, fill.b, fill.a);
                const SDL_FRect in{x0 + b, y0 + b, x1 - x0 - 2 * b, y1 - y0 - 2 * b};
                SDL_RenderFillRect(r_, &in);
            }
        } else if (fill.a) {
            SDL_SetRenderDrawColor(r_, fill.r, fill.g, fill.b, fill.a);
            const SDL_FRect d{x0, y0, x1 - x0, y1 - y0};
            SDL_RenderFillRect(r_, &d);
        }
        return;
    }
    const float x = r.x * s, y = r.y * s, w = r.w * s, h = r.h * s, rad = radius * s;
    if (has_border) {
        const float b = border_width * s;
        fill_polygon(rounded_outline(x, y, w, h, rad), border);
        // Opaque fills cover the inside of the border shape. (Every bordered
        // rect in the control panel has an opaque or fully clear fill.)
        if (fill.a == 255) {
            fill_polygon(rounded_outline(x + b, y + b, w - 2 * b, h - 2 * b, std::max(0.0f, rad - b)), fill);
        } else {
            // Clear fill: punch nothing; approximate with the panel background
            // is not possible here, so draw the ring as four rounded strips.
            // Not needed by any current widget.
        }
    } else {
        fill_polygon(rounded_outline(x, y, w, h, rad), fill);
    }
}

TTF_Font* Painter::font(const TextStyle& style) {
    const FontFace face = fonts_->face(style.family, style.weight);
    return fonts_->open(face, std::max(1, static_cast<int>(std::lround(style.pixel_size * scale_))));
}

namespace {

FaceMetrics face_metrics(FontLibrary* fonts, const FontFace& face) {
    static std::map<std::tuple<std::string, int>, FaceMetrics> cache;
    const auto key = std::make_tuple(face.path, face.face);
    if (auto it = cache.find(key); it != cache.end()) return it->second;
    FaceMetrics m;
    if (TTF_Font* big = fonts->open(face, 1000)) {
        m.ascent = static_cast<float>(TTF_GetFontAscent(big)) / 1000.0f;
        m.descent = static_cast<float>(-TTF_GetFontDescent(big)) / 1000.0f;
    }
    cache[key] = m;
    return m;
}

}  // namespace

float Painter::ascent(const TextStyle& style) {
    return face_metrics(fonts_, fonts_->face(style.family, style.weight)).ascent * style.pixel_size;
}

float Painter::line_height(const TextStyle& style) {
    const FaceMetrics m = face_metrics(fonts_, fonts_->face(style.family, style.weight));
    return std::ceil((m.ascent + m.descent) * style.pixel_size - 0.01f);
}

std::vector<Painter::Run> Painter::runs(TTF_Font* main, int px, const std::string& s) {
    std::vector<Run> out;
    std::vector<TTF_Font*> fallbacks;
    bool fallbacks_loaded = false;
    const char* p = s.c_str();
    std::size_t left = s.size();
    while (left > 0) {
        const char* start = p;
        const Uint32 cp = SDL_StepUTF8(&p, &left);
        if (cp == 0) break;
        TTF_Font* f = main;
        if (!TTF_FontHasGlyph(main, cp)) {
            if (!fallbacks_loaded) {
                fallbacks = fonts_->fallbacks(px);
                fallbacks_loaded = true;
            }
            for (TTF_Font* fb : fallbacks) {
                if (TTF_FontHasGlyph(fb, cp)) {
                    f = fb;
                    break;
                }
            }
        }
        if (out.empty() || out.back().font != f) out.push_back({f, std::string()});
        out.back().text.append(start, static_cast<std::size_t>(p - start));
    }
    return out;
}

namespace {

// Advance width of a single-font run: the shaped width minus ink overhanging
// the last glyph's advance (italics). Qt measures advances.
int run_width(TTF_Font* f, const std::string& s) {
    int w = 0, h = 0;
    TTF_GetStringSize(f, s.c_str(), 0, &w, &h);
    std::size_t i = s.size();
    while (i > 0 && (static_cast<unsigned char>(s[i - 1]) & 0xC0) == 0x80) --i;
    if (i > 0) {
        const char* p = s.c_str() + i - 1;
        std::size_t left = s.size() - (i - 1);
        const Uint32 last = SDL_StepUTF8(&p, &left);
        int maxx = 0, advance = 0;
        if (TTF_GetGlyphMetrics(f, last, nullptr, &maxx, nullptr, nullptr, &advance) && maxx > advance)
            w -= maxx - advance;
    }
    return w;
}

}  // namespace

float Painter::text_width(const std::string& s, const TextStyle& style) {
    if (s.empty()) return 0;
    // Measured at 16x: SDL_ttf reports whole pixels, and layout needs the
    // fractional widths Qt works with (a half-pixel error moves a box).
    constexpr int kOversample = 16;
    const int px = std::max(1, static_cast<int>(std::lround(style.pixel_size * kOversample)));
    TTF_Font* f = fonts_->open(fonts_->face(style.family, style.weight), px);
    if (!f) return 0;
    int w = 0;
    for (const Run& r : runs(f, px, s)) w += run_width(r.font, r.text);
    return static_cast<float>(w) / kOversample;
}

void Painter::text(float x, float y, const std::string& s, const TextStyle& style) {
    if (s.empty() || style.color.a == 0) return;
    const int px = std::max(1, static_cast<int>(std::lround(style.pixel_size * scale_)));
    const FontFace face = fonts_->face(style.family, style.weight);
    const std::string key = s + '\x1f' + face.path + '#' + std::to_string(face.face) + '@' + std::to_string(px) +
                            '/' + std::to_string((style.color.r << 24) | (style.color.g << 16) |
                                                 (style.color.b << 8) | style.color.a);
    CachedText* ct = nullptr;
    if (auto it = text_cache_.find(key); it != text_cache_.end()) {
        ct = &it->second;
    } else {
        TTF_Font* f = fonts_->open(face, px);
        if (!f) return;
        CachedText t;
        const SDL_Color c{style.color.r, style.color.g, style.color.b, style.color.a};
        const std::vector<Run> rs = runs(f, px, s);
        if (rs.size() == 1 && rs[0].font == f) {
            if (SDL_Surface* surf = TTF_RenderText_Blended(f, s.c_str(), 0, c)) {
                t.tex = SDL_CreateTextureFromSurface(r_, surf);
                t.w = surf->w;
                t.h = surf->h;
                t.baseline = TTF_GetFontAscent(f);
                SDL_DestroySurface(surf);
            }
        } else {
            // Compose runs on one baseline.
            int asc = 0, desc = 0, width = 0;
            std::vector<SDL_Surface*> parts;
            for (const Run& r : rs) {
                asc = std::max(asc, TTF_GetFontAscent(r.font));
                desc = std::max(desc, -TTF_GetFontDescent(r.font));
                parts.push_back(TTF_RenderText_Blended(r.font, r.text.c_str(), 0, c));
            }
            for (std::size_t i = 0; i < rs.size(); ++i) {
                const int adv = run_width(rs[i].font, rs[i].text);
                const int sw = parts[i] ? parts[i]->w : 0;
                width += i + 1 < rs.size() ? adv : std::max(adv, sw);
            }
            const int height = std::max(asc + desc, 1);
            SDL_Surface* all = SDL_CreateSurface(std::max(width, 1), height, SDL_PIXELFORMAT_ARGB8888);
            SDL_FillSurfaceRect(all, nullptr, 0);
            int pen = 0;
            for (std::size_t i = 0; i < rs.size(); ++i) {
                if (parts[i]) {
                    SDL_SetSurfaceBlendMode(parts[i], SDL_BLENDMODE_BLEND);
                    SDL_Rect d{pen, asc - TTF_GetFontAscent(rs[i].font), parts[i]->w, parts[i]->h};
                    SDL_BlitSurface(parts[i], nullptr, all, &d);
                    SDL_DestroySurface(parts[i]);
                }
                pen += run_width(rs[i].font, rs[i].text);
            }
            t.tex = SDL_CreateTextureFromSurface(r_, all);
            t.w = all->w;
            t.h = all->h;
            t.baseline = asc;
            SDL_DestroySurface(all);
        }
        ct = &text_cache_.emplace(key, t).first->second;
    }
    ct->age = 0;
    if (!ct->tex) return;
    // Place the baseline where Qt does: the logical top plus the main font's
    // precise ascent, snapped to a device pixel.
    const float baseline = std::round((y + ascent(style)) * scale_);
    const SDL_FRect d{std::round(x * scale_), baseline - static_cast<float>(ct->baseline), static_cast<float>(ct->w),
                      static_cast<float>(ct->h)};
    SDL_RenderTexture(r_, ct->tex, nullptr, &d);
}

void Painter::image(SDL_Texture* tex, const Rect& r, float opacity) {
    if (!tex) return;
    SDL_SetTextureAlphaModFloat(tex, opacity);
    const SDL_FRect d{r.x * scale_, r.y * scale_, r.w * scale_, r.h * scale_};
    SDL_RenderTexture(r_, tex, nullptr, &d);
}

void Painter::push_clip(const Rect& r) {
    SDL_Rect c{static_cast<int>(std::floor(r.x * scale_)), static_cast<int>(std::floor(r.y * scale_)),
               static_cast<int>(std::ceil(r.w * scale_)), static_cast<int>(std::ceil(r.h * scale_))};
    if (!clips_.empty()) {
        SDL_Rect out;
        if (!SDL_GetRectIntersection(&c, &clips_.back(), &out)) out = {0, 0, 0, 0};
        c = out;
    }
    clips_.push_back(c);
    SDL_SetRenderClipRect(r_, &c);
}

void Painter::pop_clip() {
    if (!clips_.empty()) clips_.pop_back();
    SDL_SetRenderClipRect(r_, clips_.empty() ? nullptr : &clips_.back());
}

}  // namespace es::app::ui
