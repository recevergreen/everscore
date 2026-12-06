#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace es::app {

// Decodes the intro clip (media/splash.mp4) with the OS's own decoder --
// AVFoundation on macOS, Media Foundation on Windows -- to BGRA frames scaled
// to fit `max_width` x `max_height`. Sequential only; the splash plays once.
class SplashVideo {
public:
    // nullptr when the platform can't decode the file; the app then skips
    // the intro.
    static std::unique_ptr<SplashVideo> open(const std::string& path, int max_width, int max_height);
    virtual ~SplashVideo() = default;

    // Decodes the next frame. False at the end of the clip (or on error).
    // On success the frame is B,G,R,A rows of pitch() bytes until the next
    // call; pts() is its presentation time in seconds.
    virtual bool next() = 0;
    virtual const std::uint8_t* pixels() const = 0;
    virtual int pitch() const = 0;
    virtual int width() const = 0;
    virtual int height() const = 0;
    virtual double pts() const = 0;
};

}  // namespace es::app
