#pragma once

#include <SDL3/SDL.h>

#include <map>
#include <string>
#include <vector>

#include "app/fonts.hpp"
#include "core/scoreboard.hpp"
#include "core/settings.hpp"

namespace es::app {

// The score bug: a 1920x1080 design canvas of prerendered artwork -- digit
// filmstrips, covers and team plates -- with the team colors and names laid
// over it. Drawn into any rectangle; the projection window and the NDI feed
// draw the same thing at their own sizes.
class Scorebug {
public:
    static constexpr float kDesignWidth = 1920.0f;
    static constexpr float kDesignHeight = 1080.0f;

    Scorebug(SDL_Renderer* renderer, std::string asset_root, FontLibrary* fonts);
    ~Scorebug();
    Scorebug(const Scorebug&) = delete;
    Scorebug& operator=(const Scorebug&) = delete;

    // Draws into `dst` (output pixels) on the current render target.
    void draw(const SDL_FRect& dst, const core::Scoreboard& board, const core::AppSettings& settings);

private:
    struct NameBlock {
        std::string key;  // what was rendered, to know when to redo it
        std::vector<SDL_Texture*> lines;
        std::vector<float> line_widths;  // output pixels
        float line_step = 0;             // output pixels between baselines
        float block_height = 0;
        float qt_fit_shift = 0;          // output pixels, see name()
    };

    SDL_Texture* texture(const std::string& path);
    void image(const std::string& path, float x, float y, float w, float h, float opacity = 1.0f);
    void strip(const std::string& name, float x, float y, float w, float h, int frame, float opacity = 1.0f);
    // Draws an image file aspect-fit and centered in the box; false if it
    // couldn't be loaded.
    bool logo(const std::string& url, float x, float y, float w, float h, float opacity = 0.5f);
    void rect(float x, float y, float w, float h, const std::string& color, float opacity);
    void name(std::vector<NameBlock>& cache, const std::string& text, const std::string& family, float x, float y, float w,
              float h);
    SDL_FRect map(float x, float y, float w, float h) const;

    SDL_Renderer* renderer_;
    std::string root_;
    FontLibrary* fonts_;
    std::map<std::string, SDL_Texture*> textures_;
    std::vector<NameBlock> home_names_;
    std::vector<NameBlock> opponent_names_;
    SDL_FRect dst_{};
    float scale_ = 1.0f;
};

}  // namespace es::app
