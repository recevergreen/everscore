#import <AVFoundation/AVFoundation.h>
#import <CoreVideo/CoreVideo.h>

#include <vector>

#include "app/splash_video.hpp"

namespace es::app {

namespace {

class MacSplash final : public SplashVideo {
public:
    MacSplash(AVAssetReader* reader, AVAssetReaderTrackOutput* output) : reader_(reader), output_(output) {}
    ~MacSplash() override {
        [reader_ cancelReading];
        if (sample_) CFRelease(sample_);
    }

    bool next() override {
        if (sample_) {
            CFRelease(sample_);
            sample_ = nullptr;
        }
        if (reader_.status != AVAssetReaderStatusReading) return false;
        CMSampleBufferRef sample = [output_ copyNextSampleBuffer];
        if (!sample) return false;
        CVImageBufferRef image = CMSampleBufferGetImageBuffer(sample);
        if (!image) {
            CFRelease(sample);
            return false;
        }
        CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
        width_ = static_cast<int>(CVPixelBufferGetWidth(image));
        height_ = static_cast<int>(CVPixelBufferGetHeight(image));
        pitch_ = static_cast<int>(CVPixelBufferGetBytesPerRow(image));
        const auto* base = static_cast<const std::uint8_t*>(CVPixelBufferGetBaseAddress(image));
        frame_.assign(base, base + static_cast<std::size_t>(pitch_) * static_cast<std::size_t>(height_));
        CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
        pts_ = CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(sample));
        sample_ = sample;
        return true;
    }

    const std::uint8_t* pixels() const override { return frame_.data(); }
    int pitch() const override { return pitch_; }
    int width() const override { return width_; }
    int height() const override { return height_; }
    double pts() const override { return pts_; }

private:
    AVAssetReader* reader_;
    AVAssetReaderTrackOutput* output_;
    CMSampleBufferRef sample_ = nullptr;
    std::vector<std::uint8_t> frame_;
    int width_ = 0, height_ = 0, pitch_ = 0;
    double pts_ = 0;
};

}  // namespace

std::unique_ptr<SplashVideo> SplashVideo::open(const std::string& path, int max_width, int max_height) {
    @autoreleasepool {
        NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]];
        AVURLAsset* asset = [AVURLAsset URLAssetWithURL:url options:nil];
        // Synchronous track loading is fine for a local file at startup.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        NSArray<AVAssetTrack*>* tracks = [asset tracksWithMediaType:AVMediaTypeVideo];
#pragma clang diagnostic pop
        if (tracks.count == 0) return nullptr;
        AVAssetTrack* track = tracks[0];
        const CGSize natural = track.naturalSize;
        double scale = 1.0;
        if (natural.width > max_width || natural.height > max_height)
            scale = std::min(max_width / natural.width, max_height / natural.height);
        NSDictionary* settings = @{
            (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA),
            (id)kCVPixelBufferWidthKey : @(static_cast<int>(natural.width * scale)),
            (id)kCVPixelBufferHeightKey : @(static_cast<int>(natural.height * scale)),
        };
        NSError* error = nil;
        AVAssetReader* reader = [AVAssetReader assetReaderWithAsset:asset error:&error];
        if (!reader) return nullptr;
        AVAssetReaderTrackOutput* output = [AVAssetReaderTrackOutput assetReaderTrackOutputWithTrack:track
                                                                                      outputSettings:settings];
        output.alwaysCopiesSampleData = NO;
        if (![reader canAddOutput:output]) return nullptr;
        [reader addOutput:output];
        if (![reader startReading]) return nullptr;
        return std::make_unique<MacSplash>(reader, output);
    }
}

}  // namespace es::app
