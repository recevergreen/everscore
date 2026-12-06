#pragma once

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace es::app {

// Streams frames as an NDI source named "Everscore".
//
// The NDI runtime is loaded at run time, not linked: from the app bundle /
// next to the .exe when packaged with it, otherwise from an installed NDI
// runtime or SDK. Without one, NDI is simply unavailable and the button stays
// disabled, as when the Python app lacked cyndilib.
//
// Frames are BGRX, 1920x1080, 30 fps. send() copies the pixels and returns;
// a worker thread hands them to NDI so its SpeedHQ compression never blocks
// the UI. If the worker is still busy, the newest frame replaces the waiting
// one.
class NdiSender {
public:
    static constexpr int kWidth = 1920;
    static constexpr int kHeight = 1080;
    static constexpr int kFps = 30;

    NdiSender();
    ~NdiSender();

    bool available() const { return lib_ != nullptr; }
    bool streaming() const { return instance_ != nullptr; }
    const std::string& library_path() const { return lib_path_; }

    bool start();
    void stop();
    // `pixels` is kHeight rows of `pitch` bytes, B,G,R,X per pixel.
    void send(const std::uint8_t* pixels, int pitch);

private:
    void worker();

    void* lib_ = nullptr;
    std::string lib_path_;
    void* instance_ = nullptr;

    // Entry points.
    bool (*initialize_)() = nullptr;
    void (*destroy_)() = nullptr;
    void* (*send_create_)(const void*) = nullptr;
    void (*send_destroy_)(void*) = nullptr;
    void (*send_video_)(void*, const void*) = nullptr;

    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<std::uint8_t> pending_;
    bool has_pending_ = false;
    bool stop_ = false;
    bool error_logged_ = false;
};

}  // namespace es::app
