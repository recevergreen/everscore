#pragma once

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

#include <list>
#include <string>
#include <unordered_map>
#include <vector>

#include "app/fonts.hpp"
#include "core/color.hpp"

namespace es::app::ui {

using core::Rgba;

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    float right() const { return x + w; }
    float bottom() const { return y + h; }
};

struct TextStyle {
    std::string family;  // empty = body font
    int weight = 400;    // 400 regular, 700 bold, 900 black
    float pixel_size = 14;
    Rgba color{0x3A, 0x3F, 0x3D, 255};
};

// Draws in logical (window) coordinates onto an SDL_Renderer whose output is
// `scale` times larger -- 2x on Retina. Shapes are antialiased like Qt Quick's
// Rectangle: a one-device-pixel feathered edge.
class Painter {
public:
    Painter(SDL_Renderer* r, FontLibrary* fonts);
    ~Painter();

    void begin(float scale);
    float scale() const { return scale_; }
    SDL_Renderer* renderer() const { return r_; }
    FontLibrary* fonts() const { return fonts_; }

    // Qt Rectangle: fill, plus a border of `border_width` drawn inside the
    // rect. Radius 0 draws crisp, pixel-snapped edges.
    void rect(const Rect& r, Rgba fill, float radius = 0, Rgba border = {0, 0, 0, 0}, float border_width = 0);

    // Text whose top-left (the top of the ascent) is at x, y.
    void text(float x, float y, const std::string& s, const TextStyle& style);
    // Advance width, Qt's measure (excludes italic overhang).
    float text_width(const std::string& s, const TextStyle& style);
    // Qt Text's implicit height: ceil(ascent + descent).
    float line_height(const TextStyle& style);
    float ascent(const TextStyle& style);

    void image(SDL_Texture* tex, const Rect& r, float opacity = 1.0f);

    void push_clip(const Rect& r);
    void pop_clip();

    // Drops cached text textures not used for a few frames.
    void end();

private:
    TTF_Font* font(const TextStyle& style);
    void fill_polygon(const std::vector<SDL_FPoint>& pts, Rgba c);

    struct CachedText {
        SDL_Texture* tex = nullptr;
        int w = 0, h = 0;
        int baseline = 0;  // device px from the texture's top
        int age = 0;
    };
    struct Run {
        TTF_Font* font;
        std::string text;
    };
    // Splits text into runs by which font has each glyph: the main font, or
    // the first symbol fallback that does.
    std::vector<Run> runs(TTF_Font* main, int pixel_size, const std::string& s);

    SDL_Renderer* r_;
    FontLibrary* fonts_;
    float scale_ = 1.0f;
    std::unordered_map<std::string, CachedText> text_cache_;
    std::vector<SDL_Rect> clips_;
    std::vector<SDL_Vertex> verts_;
    std::vector<int> indices_;
};

}  // namespace es::app::ui
