#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>

#include "app/platform.hpp"

namespace es::app {

void keep_awake() {
    // Held for the life of the process; never ended.
    static id<NSObject> activity = nil;
    if (activity) return;
    activity = [[NSProcessInfo processInfo]
        beginActivityWithOptions:NSActivityUserInitiated | NSActivityLatencyCritical
                          reason:@"Everscore is running a live scoreboard."];
#if !__has_feature(objc_arc)
    [activity retain];
#endif
}

std::string system_font_path(const char* postscript_name) {
    @autoreleasepool {
        CFStringRef name = CFStringCreateWithCString(nullptr, postscript_name, kCFStringEncodingUTF8);
        CTFontRef font = CTFontCreateWithName(name, 12.0, nullptr);
        CFRelease(name);
        if (!font) return {};
        std::string out;
        // CoreText substitutes a default for unknown names; only accept an
        // exact match.
        CFStringRef actual = CTFontCopyPostScriptName(font);
        NSString* want = [NSString stringWithUTF8String:postscript_name];
        if (actual && [(__bridge NSString*)actual isEqualToString:want]) {
            if (CFURLRef url = static_cast<CFURLRef>(CTFontCopyAttribute(font, kCTFontURLAttribute))) {
                char path[1024];
                if (CFURLGetFileSystemRepresentation(url, true, reinterpret_cast<UInt8*>(path), sizeof path))
                    out = path;
                CFRelease(url);
            }
        }
        if (actual) CFRelease(actual);
        CFRelease(font);
        return out;
    }
}

bool system_font_for_family(const std::string& family, bool bold, SystemFace* out) {
    @autoreleasepool {
        NSString* fam = [NSString stringWithUTF8String:family.c_str()];
        NSDictionary* traits = @{(id)kCTFontSymbolicTrait : @(bold ? kCTFontBoldTrait : 0)};
        NSDictionary* attrs = @{(id)kCTFontFamilyNameAttribute : fam, (id)kCTFontTraitsAttribute : traits};
        CTFontDescriptorRef want = CTFontDescriptorCreateWithAttributes((__bridge CFDictionaryRef)attrs);
        NSSet* mandatory = [NSSet setWithObject:(id)kCTFontFamilyNameAttribute];
        CTFontDescriptorRef got =
            CTFontDescriptorCreateMatchingFontDescriptor(want, (__bridge CFSetRef)mandatory);
        CFRelease(want);
        if (!got) return false;
        bool ok = false;
        CFURLRef url = static_cast<CFURLRef>(CTFontDescriptorCopyAttribute(got, kCTFontURLAttribute));
        CFStringRef fname = static_cast<CFStringRef>(CTFontDescriptorCopyAttribute(got, kCTFontFamilyNameAttribute));
        CFStringRef sname = static_cast<CFStringRef>(CTFontDescriptorCopyAttribute(got, kCTFontStyleNameAttribute));
        char path[1024];
        if (url && CFURLGetFileSystemRepresentation(url, true, reinterpret_cast<UInt8*>(path), sizeof path)) {
            out->path = path;
            out->family = fname ? [(__bridge NSString*)fname UTF8String] : family;
            out->style = sname ? [(__bridge NSString*)sname UTF8String] : "";
            ok = true;
        }
        if (url) CFRelease(url);
        if (fname) CFRelease(fname);
        if (sname) CFRelease(sname);
        CFRelease(got);
        return ok;
    }
}

}  // namespace es::app
