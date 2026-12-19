#pragma once

#include <SDL3/SDL.h>

#include <memory>
#include <string>

namespace es::app {

// Plays the intro clip (media/splash.mp4) with the OS's own decoder and
// hands back each frame as a texture ready to draw.
//
//   macOS: AVFoundation decodes on the media engine into IOSurface-backed NV12
//          frames that the Metal renderer uses as they are -- no copies; the
//          GPU converts YUV to RGB and scales when drawing.
//   Windows: Media Foundation decodes and scales on the GPU (a D3D11 device of
//          our own: SDL's isn't created with video support), and the 1080p
//          result is copied into SDL's texture.
// Either falls back to decoding on the CPU when the GPU path isn't available,
// and open() returns nullptr when the clip can't be decoded at all (the app
// then skips the intro). Sequential only; the splash plays once.
class SplashVideo {
public:
    static std::unique_ptr<SplashVideo> open(const std::string& path, SDL_Renderer* renderer, int max_width,
                                             int max_height);
    virtual ~SplashVideo() = default;

    // Decodes the next frame. False at the end of the clip (or on error).
    virtual bool next() = 0;
    // The current frame, valid until the next call to next().
    virtual SDL_Texture* texture() const = 0;
    virtual double pts() const = 0;
    virtual int width() const = 0;
    virtual int height() const = 0;
    // "gpu (zero-copy)", "gpu decode", "cpu": for the log.
    virtual const char* method() const = 0;
};

}  // namespace es::app
