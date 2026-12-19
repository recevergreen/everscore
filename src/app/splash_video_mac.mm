#import <AVFoundation/AVFoundation.h>
#import <CoreVideo/CoreVideo.h>

#include <cstring>
#include <vector>

#include "app/splash_video.hpp"

namespace es::app {

namespace {

// Decodes with AVAssetReader. On the Metal renderer the frames stay on the
// GPU: the reader asks for IOSurface-backed NV12 (the decoder's own output
// format, so VideoToolbox does no conversion), and each frame's CVPixelBuffer
// becomes an SDL texture sharing that memory. Otherwise frames come back as
// BGRA scaled to the window and are uploaded.
class MacSplash final : public SplashVideo {
public:
    MacSplash(SDL_Renderer* r, AVAssetReader* reader, AVAssetReaderTrackOutput* output, bool zero_copy, int w, int h)
        : renderer_(r), reader_(reader), output_(output), zero_copy_(zero_copy), width_(w), height_(h) {}

    ~MacSplash() override {
        [reader_ cancelReading];
        if (texture_) SDL_DestroyTexture(texture_);
        if (sample_) CFRelease(sample_);
    }

    bool next() override {
        if (reader_.status != AVAssetReaderStatusReading) return false;
        CMSampleBufferRef sample = [output_ copyNextSampleBuffer];
        if (!sample) return false;
        CVImageBufferRef image = CMSampleBufferGetImageBuffer(sample);
        if (!image) {
            CFRelease(sample);
            return false;
        }
        width_ = static_cast<int>(CVPixelBufferGetWidth(image));
        height_ = static_cast<int>(CVPixelBufferGetHeight(image));
        pts_ = CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(sample));

        bool ok;
        if (zero_copy_ && !copy_planes_) {
            ok = wrap(image);
            if (!ok) {
                // Wrapping refused: copy the NV12 planes into a regular
                // texture from now on (the GPU still converts YUV).
                copy_planes_ = true;
                ok = upload_nv12(image);
            }
        } else if (copy_planes_) {
            ok = upload_nv12(image);
        } else {
            ok = upload(image);
        }
        // Keep this frame's buffer alive while its texture may be drawn.
        if (sample_) CFRelease(sample_);
        sample_ = sample;
        return ok;
    }

    SDL_Texture* texture() const override { return texture_; }
    double pts() const override { return pts_; }
    int width() const override { return width_; }
    int height() const override { return height_; }
    const char* method() const override {
        return copy_planes_ ? "gpu decode, frames copied" : zero_copy_ ? "gpu (zero-copy)" : "cpu";
    }

private:
    bool wrap(CVImageBufferRef image) {
        if (texture_) SDL_DestroyTexture(texture_);
        SDL_PropertiesID p = SDL_CreateProperties();
        SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, SDL_PIXELFORMAT_NV12);
        SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STATIC);
        SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, width_);
        SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, height_);
        // The clip is BT.709, limited ("TV") range.
        SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER, SDL_COLORSPACE_BT709_LIMITED);
        SDL_SetPointerProperty(p, SDL_PROP_TEXTURE_CREATE_METAL_PIXELBUFFER_POINTER, image);
        texture_ = SDL_CreateTextureWithProperties(renderer_, p);
        SDL_DestroyProperties(p);
        if (texture_) SDL_SetTextureScaleMode(texture_, SDL_SCALEMODE_LINEAR);
        return texture_ != nullptr;
    }

    bool upload_nv12(CVImageBufferRef image) {
        if (!texture_ || !nv12_texture_) {
            if (texture_) SDL_DestroyTexture(texture_);
            SDL_PropertiesID p = SDL_CreateProperties();
            SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, SDL_PIXELFORMAT_NV12);
            SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STREAMING);
            SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, width_);
            SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, height_);
            SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER, SDL_COLORSPACE_BT709_LIMITED);
            texture_ = SDL_CreateTextureWithProperties(renderer_, p);
            SDL_DestroyProperties(p);
            if (!texture_) return false;
            SDL_SetTextureScaleMode(texture_, SDL_SCALEMODE_LINEAR);
            nv12_texture_ = true;
        }
        CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
        const bool ok = SDL_UpdateNVTexture(
            texture_, nullptr, static_cast<const Uint8*>(CVPixelBufferGetBaseAddressOfPlane(image, 0)),
            static_cast<int>(CVPixelBufferGetBytesPerRowOfPlane(image, 0)),
            static_cast<const Uint8*>(CVPixelBufferGetBaseAddressOfPlane(image, 1)),
            static_cast<int>(CVPixelBufferGetBytesPerRowOfPlane(image, 1)));
        CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
        return ok;
    }

    bool upload(CVImageBufferRef image) {
        if (!texture_) {
            texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, width_,
                                         height_);
            if (!texture_) return false;
            SDL_SetTextureScaleMode(texture_, SDL_SCALEMODE_LINEAR);
        }
        CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
        const bool ok = SDL_UpdateTexture(texture_, nullptr, CVPixelBufferGetBaseAddress(image),
                                          static_cast<int>(CVPixelBufferGetBytesPerRow(image)));
        CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
        return ok;
    }

    SDL_Renderer* renderer_;
    AVAssetReader* reader_;
    AVAssetReaderTrackOutput* output_;
    bool zero_copy_;
    bool copy_planes_ = false;
    bool nv12_texture_ = false;
    CMSampleBufferRef sample_ = nullptr;
    SDL_Texture* texture_ = nullptr;
    int width_ = 0, height_ = 0;
    double pts_ = 0;
};

}  // namespace

std::unique_ptr<SplashVideo> SplashVideo::open(const std::string& path, SDL_Renderer* renderer, int max_width,
                                               int max_height) {
    @autoreleasepool {
        NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]];
        AVURLAsset* asset = [AVURLAsset URLAssetWithURL:url options:nil];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        // Synchronous track loading is fine for a local file at startup.
        NSArray<AVAssetTrack*>* tracks = [asset tracksWithMediaType:AVMediaTypeVideo];
#pragma clang diagnostic pop
        if (tracks.count == 0) return nullptr;
        AVAssetTrack* track = tracks[0];

        const bool metal = renderer && SDL_strcmp(SDL_GetRendererName(renderer), "metal") == 0;
        for (int attempt = metal ? 0 : 1; attempt < 2; ++attempt) {
            const bool zero_copy = attempt == 0;
            NSDictionary* settings;
            if (zero_copy) {
                // Native size: the GPU scales when drawing.
                settings = @{
                    (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
                    (id)kCVPixelBufferIOSurfacePropertiesKey : @{},
                    (id)kCVPixelBufferMetalCompatibilityKey : @YES,
                };
            } else {
                const CGSize natural = track.naturalSize;
                double scale = 1.0;
                if (natural.width > max_width || natural.height > max_height)
                    scale = std::min(max_width / natural.width, max_height / natural.height);
                settings = @{
                    (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA),
                    (id)kCVPixelBufferWidthKey : @(static_cast<int>(natural.width * scale)),
                    (id)kCVPixelBufferHeightKey : @(static_cast<int>(natural.height * scale)),
                };
            }
            NSError* error = nil;
            AVAssetReader* reader = [AVAssetReader assetReaderWithAsset:asset error:&error];
            if (!reader) continue;
            AVAssetReaderTrackOutput* output = [AVAssetReaderTrackOutput assetReaderTrackOutputWithTrack:track
                                                                                          outputSettings:settings];
            output.alwaysCopiesSampleData = NO;
            if (![reader canAddOutput:output]) continue;
            [reader addOutput:output];
            if (![reader startReading]) continue;
            // Frame size as decoded: native for zero-copy, else the scaled size.
            const int w = zero_copy ? static_cast<int>(track.naturalSize.width)
                                    : [settings[(id)kCVPixelBufferWidthKey] intValue];
            const int h = zero_copy ? static_cast<int>(track.naturalSize.height)
                                    : [settings[(id)kCVPixelBufferHeightKey] intValue];
            auto video = std::make_unique<MacSplash>(renderer, reader, output, zero_copy, w, h);
            return video;
        }
        return nullptr;
    }
}

}  // namespace es::app
