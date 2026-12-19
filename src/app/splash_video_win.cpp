// Media Foundation playback of the intro clip.
//
// GPU path: a Direct3D 11 device of our own (created with video support,
// which SDL's renderer device lacks) is handed to the source reader, so the
// H.264 decoder and the video processor that converts to RGB and scales 4K to
// the window run on the GPU. The finished frame is then copied into SDL's
// texture. If the GPU path can't be set up, the same reader runs without the
// device: decoding and scaling on the CPU. Any failure there returns nullptr
// and the app skips the intro.

#include "app/splash_video.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d10.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <algorithm>
#include <cstring>
#include <vector>

namespace es::app {

namespace {

template <typename T>
void release(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

class WinSplash final : public SplashVideo {
public:
    WinSplash(SDL_Renderer* r, IMFSourceReader* reader, ID3D11Device* device, IMFDXGIDeviceManager* manager,
              int w, int h)
        : renderer_(r), reader_(reader), device_(device), manager_(manager), width_(w), height_(h) {}

    ~WinSplash() override {
        if (texture_) SDL_DestroyTexture(texture_);
        release(reader_);
        release(manager_);
        release(device_);
        MFShutdown();
    }

    // Decodes the first frame now; next() then returns it. Used to prove the
    // GPU path works before committing to it.
    bool prime() {
        primed_ = next();
        return primed_;
    }

    bool next() override {
        if (primed_) {
            primed_ = false;
            return true;
        }
        for (;;) {
            DWORD flags = 0;
            LONGLONG ts = 0;
            IMFSample* sample = nullptr;
            if (FAILED(reader_->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &ts, &sample)))
                return false;
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                release(sample);
                return false;
            }
            if (!sample) continue;  // a stream tick or format change without data
            const bool ok = present(sample);
            release(sample);
            pts_ = static_cast<double>(ts) / 1e7;
            return ok;
        }
    }

    SDL_Texture* texture() const override { return texture_; }
    double pts() const override { return pts_; }
    int width() const override { return width_; }
    int height() const override { return height_; }
    const char* method() const override { return device_ ? "gpu decode" : "cpu"; }

private:
    bool present(IMFSample* sample) {
        if (!texture_) {
            // X channel is undefined in RGB32, so a format that ignores it.
            texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, width_,
                                         height_);
            if (!texture_) return false;
            SDL_SetTextureScaleMode(texture_, SDL_SCALEMODE_LINEAR);
        }
        IMFMediaBuffer* buffer = nullptr;
        if (FAILED(sample->GetBufferByIndex(0, &buffer))) return false;
        bool ok = false;
        // IMF2DBuffer gives the real stride (negative for bottom-up RGB) and,
        // for a GPU frame, maps it for reading.
        IMF2DBuffer* b2d = nullptr;
        BYTE* scan0 = nullptr;
        LONG stride = 0;
        if (SUCCEEDED(buffer->QueryInterface(IID_PPV_ARGS(&b2d))) && SUCCEEDED(b2d->Lock2D(&scan0, &stride))) {
            if (stride > 0) {
                ok = SDL_UpdateTexture(texture_, nullptr, scan0, static_cast<int>(stride));
            } else {
                const std::size_t row = static_cast<std::size_t>(width_) * 4;
                flipped_.resize(row * static_cast<std::size_t>(height_));
                for (int y = 0; y < height_; ++y)
                    std::memcpy(flipped_.data() + row * static_cast<std::size_t>(y),
                                scan0 + static_cast<std::ptrdiff_t>(stride) * y, row);
                ok = SDL_UpdateTexture(texture_, nullptr, flipped_.data(), static_cast<int>(row));
            }
            b2d->Unlock2D();
        } else {
            BYTE* data = nullptr;
            DWORD len = 0;
            if (SUCCEEDED(buffer->Lock(&data, nullptr, &len))) {
                if (len >= static_cast<DWORD>(width_ * height_ * 4))
                    ok = SDL_UpdateTexture(texture_, nullptr, data, width_ * 4);
                buffer->Unlock();
            }
        }
        release(b2d);
        release(buffer);
        return ok;
    }

    SDL_Renderer* renderer_;
    IMFSourceReader* reader_;
    ID3D11Device* device_;
    IMFDXGIDeviceManager* manager_;
    int width_, height_;
    SDL_Texture* texture_ = nullptr;
    std::vector<std::uint8_t> flipped_;
    double pts_ = 0;
    bool primed_ = false;
};

// A hardware D3D11 device that Media Foundation can decode on, shared with
// the source reader through a DXGI device manager. False (and nothing held)
// when the GPU or driver can't.
bool make_gpu_device(ID3D11Device** device, IMFDXGIDeviceManager** manager) {
    *device = nullptr;
    *manager = nullptr;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                        D3D_FEATURE_LEVEL_10_0};
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                 D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                 ARRAYSIZE(levels), D3D11_SDK_VERSION, &dev, nullptr, &ctx)))
        return false;
    // Media Foundation uses the device from its own threads.
    ID3D10Multithread* mt = nullptr;
    if (SUCCEEDED(ctx->QueryInterface(IID_PPV_ARGS(&mt)))) {
        mt->SetMultithreadProtected(TRUE);
        release(mt);
    }
    release(ctx);
    UINT token = 0;
    IMFDXGIDeviceManager* mgr = nullptr;
    if (FAILED(MFCreateDXGIDeviceManager(&token, &mgr)) || FAILED(mgr->ResetDevice(dev, token))) {
        release(mgr);
        release(dev);
        return false;
    }
    *device = dev;
    *manager = mgr;
    return true;
}

// A source reader on the clip delivering RGB32 at (at most) the given size.
// With a device manager the decode and conversion run on that GPU.
IMFSourceReader* make_reader(const std::wstring& path, IMFDXGIDeviceManager* manager, int max_w, int max_h,
                             int* out_w, int* out_h) {
    IMFAttributes* attrs = nullptr;
    IMFSourceReader* reader = nullptr;
    IMFMediaType* native = nullptr;
    IMFMediaType* out = nullptr;
    auto fail = [&]() -> IMFSourceReader* {
        release(attrs);
        release(reader);
        release(native);
        release(out);
        return nullptr;
    };
    if (FAILED(MFCreateAttributes(&attrs, 3))) return fail();
    // Color conversion and resizing by Media Foundation's video processor.
    attrs->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
    if (manager) {
        attrs->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, manager);
        attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    }
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), attrs, &reader))) return fail();

    UINT32 nw = 0, nh = 0;
    if (FAILED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &native)) ||
        FAILED(MFGetAttributeSize(native, MF_MT_FRAME_SIZE, &nw, &nh)) || nw == 0 || nh == 0)
        return fail();
    double scale = 1.0;
    if (static_cast<int>(nw) > max_w || static_cast<int>(nh) > max_h)
        scale = std::min(static_cast<double>(max_w) / nw, static_cast<double>(max_h) / nh);
    UINT32 w = static_cast<UINT32>(nw * scale) & ~1u, h = static_cast<UINT32>(nh * scale) & ~1u;

    if (FAILED(MFCreateMediaType(&out))) return fail();
    out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    MFSetAttributeSize(out, MF_MT_FRAME_SIZE, w, h);
    if (FAILED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, out))) {
        // No resizing available: the native size, scaled when drawn.
        MFSetAttributeSize(out, MF_MT_FRAME_SIZE, nw, nh);
        if (FAILED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, out))) return fail();
        w = nw;
        h = nh;
    }
    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);
    release(attrs);
    release(native);
    release(out);
    *out_w = static_cast<int>(w);
    *out_h = static_cast<int>(h);
    return reader;
}

}  // namespace

std::unique_ptr<SplashVideo> SplashVideo::open(const std::string& path, SDL_Renderer* renderer, int max_width,
                                               int max_height) {
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) return nullptr;
    std::wstring wpath(static_cast<std::size_t>(MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wpath.data(), static_cast<int>(wpath.size()));
    wpath.resize(wcslen(wpath.c_str()));

    int w = 0, h = 0;
    ID3D11Device* device = nullptr;
    IMFDXGIDeviceManager* manager = nullptr;
    if (make_gpu_device(&device, &manager)) {
        if (IMFSourceReader* reader = make_reader(wpath, manager, max_width, max_height, &w, &h)) {
            // MFStartup is reference counted: the GPU attempt's teardown
            // (MFShutdown in the destructor) must not end the CPU fallback's.
            MFStartup(MF_VERSION, MFSTARTUP_LITE);
            auto gpu = std::make_unique<WinSplash>(renderer, reader, device, manager, w, h);
            if (gpu->prime()) {
                MFShutdown();
                return gpu;
            }
            gpu.reset();  // releases the reader, manager and device
        } else {
            release(manager);
            release(device);
        }
    }
    if (IMFSourceReader* reader = make_reader(wpath, nullptr, max_width, max_height, &w, &h))
        return std::make_unique<WinSplash>(renderer, reader, nullptr, nullptr, w, h);
    MFShutdown();
    return nullptr;
}

}  // namespace es::app
