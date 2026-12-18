#include "core/log.hpp"
#include "app/ndi.hpp"

#include <SDL3/SDL.h>

#include <cstdio>
#include <cstring>

namespace es::app {

namespace {

// The few NDI SDK types used, laid out as in Processing.NDI.Send.h and
// Processing.NDI.structs.h (NDI SDK 6). Enums there are int-sized.
struct NdiSendCreate {
    const char* p_ndi_name;
    const char* p_groups;
    bool clock_video;
    bool clock_audio;
};

struct NdiVideoFrameV2 {
    int xres, yres;
    std::uint32_t fourcc;
    int frame_rate_n, frame_rate_d;
    float picture_aspect_ratio;
    int frame_format_type;
    std::int64_t timecode;
    std::uint8_t* p_data;
    int line_stride_in_bytes;
    const char* p_metadata;
    std::int64_t timestamp;
};

constexpr std::uint32_t fourcc(char a, char b, char c, char d) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(a)) |
           static_cast<std::uint32_t>(static_cast<unsigned char>(b)) << 8 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(c)) << 16 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(d)) << 24;
}
constexpr std::uint32_t kFourccBgrx = fourcc('B', 'G', 'R', 'X');
constexpr int kProgressive = 1;
constexpr std::int64_t kTimecodeSynthesize = INT64_MAX;

std::vector<std::string> candidates() {
    std::vector<std::string> out;
    const char* base = SDL_GetBasePath();
    const std::string b = base ? base : "";
#if defined(__APPLE__)
    const char* lib = "libndi.dylib";
    out.push_back(b + "../Frameworks/" + lib);
    out.push_back(b + lib);
#elif defined(_WIN32)
    const char* lib = "Processing.NDI.Lib.x64.dll";
    out.push_back(b + lib);
#else
    const char* lib = "libndi.so.6";
    out.push_back(b + lib);
#endif
    // The NDI runtime installer sets these.
    for (const char* var : {"NDI_RUNTIME_DIR_V6", "NDI_RUNTIME_DIR_V5"}) {
        if (const char* dir = SDL_getenv(var)) {
#ifdef _WIN32
            out.push_back(std::string(dir) + "\\" + lib);
#else
            out.push_back(std::string(dir) + "/" + lib);
#endif
        }
    }
#if defined(__APPLE__)
    out.push_back("/Library/NDI SDK for Apple/lib/macOS/libndi.dylib");
    out.push_back("/usr/local/lib/libndi.dylib");
#elif !defined(_WIN32)
    out.push_back(lib);
#endif
    return out;
}

}  // namespace

NdiSender::NdiSender() {
    for (const std::string& path : candidates()) {
        SDL_SharedObject* so = SDL_LoadObject(path.c_str());
        if (!so) continue;
        initialize_ = reinterpret_cast<bool (*)()>(SDL_LoadFunction(so, "NDIlib_initialize"));
        destroy_ = reinterpret_cast<void (*)()>(SDL_LoadFunction(so, "NDIlib_destroy"));
        send_create_ = reinterpret_cast<void* (*)(const void*)>(SDL_LoadFunction(so, "NDIlib_send_create"));
        send_destroy_ = reinterpret_cast<void (*)(void*)>(SDL_LoadFunction(so, "NDIlib_send_destroy"));
        send_video_ =
            reinterpret_cast<void (*)(void*, const void*)>(SDL_LoadFunction(so, "NDIlib_send_send_video_v2"));
        if (initialize_ && destroy_ && send_create_ && send_destroy_ && send_video_ && initialize_()) {
            lib_ = so;
            lib_path_ = path;
            return;
        }
        SDL_UnloadObject(so);
    }
}

NdiSender::~NdiSender() {
    stop();
    if (lib_) {
        destroy_();
        SDL_UnloadObject(static_cast<SDL_SharedObject*>(lib_));
    }
}

bool NdiSender::start() {
    if (!lib_ || instance_) return instance_ != nullptr;
    NdiSendCreate create{"Everscore", nullptr, false, false};
    instance_ = send_create_(&create);
    if (!instance_) {
        core::log_line("NDI: failed to start sender\n");
        return false;
    }
    stop_ = false;
    has_pending_ = false;
    error_logged_ = false;
    thread_ = std::thread([this] { worker(); });
    core::log_line("NDI: streaming as 'Everscore'\n");
    return true;
}

void NdiSender::stop() {
    if (!instance_) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
    send_destroy_(instance_);
    instance_ = nullptr;
    core::log_line("NDI: streaming stopped\n");
}

void NdiSender::send(const std::uint8_t* pixels, int pitch) {
    if (!instance_) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const std::size_t row = static_cast<std::size_t>(kWidth) * 4;
        pending_.resize(row * kHeight);
        for (int y = 0; y < kHeight; ++y)
            std::memcpy(pending_.data() + row * static_cast<std::size_t>(y),
                        pixels + static_cast<std::size_t>(pitch) * static_cast<std::size_t>(y), row);
        has_pending_ = true;
    }
    cv_.notify_one();
}

void NdiSender::worker() {
    std::vector<std::uint8_t> frame;
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this] { return stop_ || has_pending_; });
            if (stop_) return;
            frame.swap(pending_);
            has_pending_ = false;
        }
        NdiVideoFrameV2 f{};
        f.xres = kWidth;
        f.yres = kHeight;
        f.fourcc = kFourccBgrx;
        f.frame_rate_n = kFps;
        f.frame_rate_d = 1;
        f.picture_aspect_ratio = 16.0f / 9.0f;
        f.frame_format_type = kProgressive;
        f.timecode = kTimecodeSynthesize;
        f.p_data = frame.data();
        f.line_stride_in_bytes = kWidth * 4;
        // Synchronous send: NDI has finished with the buffer on return.
        send_video_(instance_, &f);
    }
}

}  // namespace es::app
