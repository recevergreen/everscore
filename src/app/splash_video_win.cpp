// Media Foundation decoding of the intro clip. Asks the source reader for
// RGB32 at the target size; Windows' video processor does the conversion and
// scaling. Any failure returns nullptr and the app skips the intro.

#include "app/splash_video.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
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
    WinSplash(IMFSourceReader* reader, int w, int h) : reader_(reader), width_(w), height_(h) {}
    ~WinSplash() override {
        release(reader_);
        MFShutdown();
    }

    bool next() override {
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
            if (!sample) continue;  // stream tick / format change without data
            IMFMediaBuffer* buffer = nullptr;
            bool ok = false;
            if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer))) {
                const std::size_t row = static_cast<std::size_t>(width_) * 4;
                frame_.assign(row * static_cast<std::size_t>(height_), 0);
                // IMF2DBuffer reports the real stride, negative for
                // bottom-up RGB, so rows always come out top-down.
                IMF2DBuffer* b2d = nullptr;
                BYTE* scan0 = nullptr;
                LONG stride = 0;
                if (SUCCEEDED(buffer->QueryInterface(IID_PPV_ARGS(&b2d))) && SUCCEEDED(b2d->Lock2D(&scan0, &stride))) {
                    for (int y = 0; y < height_; ++y)
                        std::memcpy(frame_.data() + row * static_cast<std::size_t>(y), scan0 + static_cast<std::ptrdiff_t>(stride) * y, row);
                    b2d->Unlock2D();
                    ok = true;
                } else {
                    BYTE* data = nullptr;
                    DWORD len = 0;
                    if (SUCCEEDED(buffer->Lock(&data, nullptr, &len))) {
                        std::memcpy(frame_.data(), data, std::min<std::size_t>(len, frame_.size()));
                        buffer->Unlock();
                        ok = true;
                    }
                }
                release(b2d);
                // The X channel is undefined; make it opaque.
                for (std::size_t i = 3; i < frame_.size(); i += 4) frame_[i] = 255;
                release(buffer);
            }
            release(sample);
            pts_ = static_cast<double>(ts) / 1e7;
            return ok;
        }
    }

    const std::uint8_t* pixels() const override { return frame_.data(); }
    int pitch() const override { return width_ * 4; }
    int width() const override { return width_; }
    int height() const override { return height_; }
    double pts() const override { return pts_; }

private:
    IMFSourceReader* reader_;
    int width_, height_;
    std::vector<std::uint8_t> frame_;
    double pts_ = 0;
};

}  // namespace

std::unique_ptr<SplashVideo> SplashVideo::open(const std::string& path, int max_width, int max_height) {
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) return nullptr;
    IMFAttributes* attrs = nullptr;
    IMFSourceReader* reader = nullptr;
    IMFMediaType* native = nullptr;
    IMFMediaType* out = nullptr;
    auto fail = [&] {
        release(attrs);
        release(reader);
        release(native);
        release(out);
        MFShutdown();
        return std::unique_ptr<SplashVideo>();
    };

    std::wstring wpath(static_cast<std::size_t>(MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wpath.data(), static_cast<int>(wpath.size()));

    if (FAILED(MFCreateAttributes(&attrs, 1))) return fail();
    attrs->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
    if (FAILED(MFCreateSourceReaderFromURL(wpath.c_str(), attrs, &reader))) return fail();

    UINT32 nw = 0, nh = 0;
    if (FAILED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &native)) ||
        FAILED(MFGetAttributeSize(native, MF_MT_FRAME_SIZE, &nw, &nh)) || nw == 0 || nh == 0)
        return fail();
    double scale = 1.0;
    if (static_cast<int>(nw) > max_width || static_cast<int>(nh) > max_height)
        scale = std::min(static_cast<double>(max_width) / nw, static_cast<double>(max_height) / nh);
    const UINT32 w = static_cast<UINT32>(nw * scale) & ~1u, h = static_cast<UINT32>(nh * scale) & ~1u;

    if (FAILED(MFCreateMediaType(&out))) return fail();
    out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    MFSetAttributeSize(out, MF_MT_FRAME_SIZE, w, h);
    UINT32 ow = w, oh = h;
    if (FAILED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, out))) {
        // No resizing available: decode at the native size instead.
        MFSetAttributeSize(out, MF_MT_FRAME_SIZE, nw, nh);
        if (FAILED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, out))) return fail();
        ow = nw;
        oh = nh;
    }
    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);

    release(attrs);
    release(native);
    release(out);
    return std::make_unique<WinSplash>(reader, static_cast<int>(ow), static_cast<int>(oh));
}

}  // namespace es::app
