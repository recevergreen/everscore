#include "app/fonts.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>

#include "app/platform.hpp"

namespace es::app {

namespace {

bool file_exists(const std::string& path) {
    SDL_PathInfo info;
    return SDL_GetPathInfo(path.c_str(), &info) && info.type == SDL_PATHTYPE_FILE;
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// Faces in Avenir.ttc, picked the way Qt's CoreText font database picks them
// (it ranks by CoreText's weight trait, not the OS/2 numbers, which this
// collection has swapped): regular -> "Book", bold -> "Heavy", black ->
// "Black". (Measured: Qt's label widths match Book to 0.1 px.)
constexpr int kAvenirBook = 0;
constexpr int kAvenirHeavy = 4;
constexpr int kAvenirBlack = 2;

// Finds the face in a collection with this family and style name.
int face_index(const std::string& path, const char* family, const char* style) {
    TTF_Font* probe = TTF_OpenFont(path.c_str(), 12);
    if (!probe) return -1;
    const int n = static_cast<int>(TTF_GetNumFontFaces(probe));
    TTF_CloseFont(probe);
    for (int i = 0; i < n; ++i) {
        SDL_PropertiesID p = SDL_CreateProperties();
        SDL_SetStringProperty(p, TTF_PROP_FONT_CREATE_FILENAME_STRING, path.c_str());
        SDL_SetNumberProperty(p, TTF_PROP_FONT_CREATE_FACE_NUMBER, i);
        SDL_SetFloatProperty(p, TTF_PROP_FONT_CREATE_SIZE_FLOAT, 12);
        TTF_Font* f = TTF_OpenFontWithProperties(p);
        SDL_DestroyProperties(p);
        if (!f) continue;
        const bool match = SDL_strcmp(TTF_GetFontFamilyName(f), family) == 0 &&
                           SDL_strcmp(TTF_GetFontStyleName(f), style) == 0;
        TTF_CloseFont(f);
        if (match) return i;
    }
    return -1;
}

TTF_Font* open_face(const FontFace& face, int pixel_size) {
    SDL_PropertiesID p = SDL_CreateProperties();
    SDL_SetStringProperty(p, TTF_PROP_FONT_CREATE_FILENAME_STRING, face.path.c_str());
    SDL_SetNumberProperty(p, TTF_PROP_FONT_CREATE_FACE_NUMBER, face.face);
    // TTF sizes are points at 72 dpi, i.e. pixels -- what QML's pixelSize is.
    SDL_SetFloatProperty(p, TTF_PROP_FONT_CREATE_SIZE_FLOAT, static_cast<float>(pixel_size));
    TTF_Font* font = TTF_OpenFontWithProperties(p);
    SDL_DestroyProperties(p);
    if (!font) {
        SDL_Log("font %s#%d: %s", face.path.c_str(), face.face, SDL_GetError());
        return nullptr;
    }
    // Fractional advances and light hinting: how Qt lays text out on macOS
    // (CoreText). Whole-pixel advances drift a pixel or more over a label.
    TTF_SetFontHinting(font, TTF_HINTING_NONE);
    return font;
}

}  // namespace

FontLibrary::FontLibrary(std::string asset_root) : asset_root_(std::move(asset_root)) {
    const char* home = SDL_getenv("HOME");
    if (!home) home = SDL_getenv("USERPROFILE");
    if (home) typography_dir_ = std::string(home) + "/Projects/Athletics Graphics and Typography/Typography/";
    have_avenir_ = !typography_dir_.empty() && file_exists(typography_dir_ + "Avenir.ttc");
    have_serpentine_ = !typography_dir_.empty() && file_exists(typography_dir_ + "Serpentine BoldOblique.ttf");
    body_family_ = have_avenir_ ? "Avenir" : "Noto Sans";

    // Symbol fallbacks, in the order that reproduces Qt's per-glyph choices
    // on macOS: ▼ from Lucida Grande Bold, ▲ from PingFang SC Semibold (Lucida
    // has no ▲), ⟲ from Apple Symbols. Windows uses Segoe UI Symbol.
    struct Want {
        const char* postscript;
        const char* family;
        const char* style;
    };
#ifdef __APPLE__
    const Want wants[] = {{"LucidaGrande-Bold", "Lucida Grande", "Bold"},
                          {"PingFangSC-Semibold", "PingFang SC", "Semibold"},
                          {"AppleSymbols", "Apple Symbols", "Regular"}};
#else
    const Want wants[] = {{"SegoeUISymbol", "Segoe UI Symbol", "Regular"}};
#endif
    for (const Want& w : wants) {
        const std::string path = system_font_path(w.postscript);
        if (path.empty()) continue;
        const int idx = face_index(path, w.family, w.style);
        if (idx >= 0) fallbacks_.push_back({path, idx, false});
    }
}

FontLibrary::~FontLibrary() {
    for (auto& [key, font] : cache_) TTF_CloseFont(font);
    for (auto& [key, font] : raw_cache_)
        if (font) TTF_CloseFont(font);
}

FontFace FontLibrary::face(const std::string& family, int weight) const {
    const std::string f = lower(family);
    // Serpentine ships one face; Qt on macOS draws it as is when bold is asked.
    if (f == "serpentine" && have_serpentine_) return {typography_dir_ + "Serpentine BoldOblique.ttf", 0, false};
    // Any other installed family, from the font picker.
    if (!f.empty() && f != "avenir" && f != "noto sans") {
        if (auto it = system_faces_.find({f, weight >= 600}); it != system_faces_.end()) {
            if (!it->second.path.empty()) return it->second;
        } else {
            SystemFace sf;
            FontFace found;
            if (system_font_for_family(family, weight >= 600, &sf)) {
                const int idx = sf.style.empty() ? 0 : face_index(sf.path, sf.family.c_str(), sf.style.c_str());
                found = {sf.path, idx < 0 ? 0 : idx, false};
            }
            system_faces_[{f, weight >= 600}] = found;
            if (!found.path.empty()) return found;
        }
    }
    const bool avenir = have_avenir_ && f != "noto sans";
    if (avenir) {
        const int idx = weight >= 900 ? kAvenirBlack : weight >= 600 ? kAvenirHeavy : kAvenirBook;
        return {typography_dir_ + "Avenir.ttc", idx, false};
    }
    const char* file = weight >= 900   ? "NotoSans-Black.ttf"
                       : weight >= 600 ? "NotoSans-Bold.ttf"
                                       : "NotoSans-Regular.ttf";
    return {asset_root_ + "media/fonts/" + file, 0, false};
}

TTF_Font* FontLibrary::open_raw(const FontFace& face, int pixel_size) {
    const auto key = std::make_tuple(face.path, face.face, pixel_size);
    if (auto it = raw_cache_.find(key); it != raw_cache_.end()) return it->second;
    TTF_Font* font = open_face(face, pixel_size);
    raw_cache_[key] = font;
    return font;
}

TTF_Font* FontLibrary::open(const FontFace& face, int pixel_size) {
    const auto key = std::make_tuple(face.path, face.face, pixel_size, face.synthetic_bold);
    if (auto it = cache_.find(key); it != cache_.end()) return it->second;
    TTF_Font* font = open_face(face, pixel_size);
    if (font) cache_[key] = font;
    return font;
}

std::vector<TTF_Font*> FontLibrary::fallbacks(int pixel_size) {
    std::vector<TTF_Font*> out;
    for (const FontFace& fb : fallbacks_)
        if (TTF_Font* f = open_raw(fb, pixel_size)) out.push_back(f);
    return out;
}

}  // namespace es::app
