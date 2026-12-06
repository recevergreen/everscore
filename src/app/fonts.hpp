#pragma once

#include <SDL3_ttf/SDL_ttf.h>

#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace es::app {

// A font file and the face inside it (collections like Avenir.ttc hold many).
struct FontFace {
    std::string path;
    int face = 0;
    // Bold was asked of a face that has none (kept for the cache key; Qt on
    // macOS draws such faces unchanged).
    bool synthetic_bold = false;
};

// Resolves the families the QML used. The body font is Avenir when the
// athletics typography folder is present and Noto Sans (bundled) otherwise --
// the same fallback the QML's FontLoaders made. "Serpentine" comes from that
// folder too.
class FontLibrary {
public:
    explicit FontLibrary(std::string asset_root);
    ~FontLibrary();

    const std::string& body_family() const { return body_family_; }

    // `family` empty means the body font; unknown families fall back to it.
    // `weight` is CSS-style: 400, 700 (bold), 900 (black).
    FontFace face(const std::string& family, int weight) const;
    FontFace face(const std::string& family, bool bold) const { return face(family, bold ? 700 : 400); }

    // Cached TTF_Font at a whole pixel size.
    TTF_Font* open(const FontFace& face, int pixel_size);

    // Fonts for glyphs the main font lacks (the control panel's ▲ ▼ ⟲ are
    // not in Avenir or Noto), in priority order, at a pixel size. The painter
    // places them itself: SDL_ttf's own fallback puts them on the fallback
    // font's baseline, not the line's.
    std::vector<TTF_Font*> fallbacks(int pixel_size);

private:
    TTF_Font* open_raw(const FontFace& face, int pixel_size);

    std::string asset_root_;
    std::string typography_dir_;
    bool have_avenir_ = false;
    bool have_serpentine_ = false;
    std::string body_family_;
    std::vector<FontFace> fallbacks_;
    // Picked system families, resolved once ({lowercase family, bold}).
    mutable std::map<std::pair<std::string, bool>, FontFace> system_faces_;
    std::map<std::tuple<std::string, int, int, bool>, TTF_Font*> cache_;
    std::map<std::tuple<std::string, int, int>, TTF_Font*> raw_cache_;
};

}  // namespace es::app
