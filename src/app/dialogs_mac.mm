#import <Cocoa/Cocoa.h>

#include "app/dialogs.hpp"

namespace {

es::app::ColorTarget g_color_target = es::app::ColorTarget::Home;
es::core::Rgba g_picked_color;
bool g_has_color = false;

std::string g_picked_family;
bool g_has_font = false;

es::core::Rgba rgba_from(NSColor* color) {
    // The panel hands back whatever space the user picked in; only sRGB has
    // the components we store.
    NSColor* srgb = [color colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
    if (!srgb) return {255, 255, 255, 255};
    const auto to_byte = [](CGFloat v) -> std::uint8_t {
        v = v < 0 ? 0 : v > 1 ? 1 : v;
        return static_cast<std::uint8_t>(v * 255.0 + 0.5);
    };
    return {to_byte([srgb redComponent]), to_byte([srgb greenComponent]), to_byte([srgb blueComponent]), 255};
}

}  // namespace

@interface EsPickerTarget : NSObject
- (void)colorChanged:(id)sender;
- (void)changeFont:(id)sender;
@end

@implementation EsPickerTarget
- (void)colorChanged:(id)sender {
    g_picked_color = rgba_from([(NSColorPanel*)sender color]);
    g_has_color = true;
}
// NSFontManager sends this up the responder chain to its target.
- (void)changeFont:(id)sender {
    NSFont* font = [(NSFontManager*)sender convertFont:[NSFont systemFontOfSize:14]];
    if (NSString* family = [font familyName]) {
        g_picked_family = [family UTF8String];
        g_has_font = true;
    }
}
- (NSFontPanelModeMask)validModesForFontPanel:(NSFontPanel*)panel {
    (void)panel;
    return NSFontPanelModeMaskCollection | NSFontPanelModeMaskFace;
}
@end

static EsPickerTarget* g_target = nil;

namespace es::app {

void open_color_picker(ColorTarget target, core::Rgba initial) {
    if (!g_target) g_target = [[EsPickerTarget alloc] init];
    g_color_target = target;
    NSColorPanel* panel = [NSColorPanel sharedColorPanel];
    // Set the color before becoming the target: assigning it fires the
    // action, which would report the starting value as a pick.
    [panel setTarget:nil];
    [panel setColor:[NSColor colorWithSRGBRed:initial.r / 255.0 green:initial.g / 255.0 blue:initial.b / 255.0
                                        alpha:1.0]];
    [panel setTarget:g_target];
    [panel setAction:@selector(colorChanged:)];
    [panel setShowsAlpha:NO];
    [panel setTitle:target == ColorTarget::Home ? @"Select Home Color" : @"Select Opponent Color"];
    [panel makeKeyAndOrderFront:nil];
    g_has_color = false;
}

bool take_picked_color(ColorTarget* target, core::Rgba* color) {
    if (!g_has_color) return false;
    g_has_color = false;
    *target = g_color_target;
    *color = g_picked_color;
    return true;
}

void open_font_picker(const std::string& current_family) {
    if (!g_target) g_target = [[EsPickerTarget alloc] init];
    NSFontManager* fm = [NSFontManager sharedFontManager];
    [fm setTarget:g_target];
    NSString* family = [NSString stringWithUTF8String:current_family.c_str()];
    NSFont* start = family.length ? [NSFont fontWithName:family size:14] : nil;
    [fm setSelectedFont:start ? start : [NSFont systemFontOfSize:14] isMultiple:NO];
    [[fm fontPanel:YES] setTitle:@"Select Font"];
    [fm orderFrontFontPanel:nil];
    g_has_font = false;
}

bool picker_open() {
    // Only ask about panels that exist: the shared accessors create them.
    return ([NSColorPanel sharedColorPanelExists] && [[NSColorPanel sharedColorPanel] isVisible]) ||
           ([NSFontPanel sharedFontPanelExists] && [[NSFontPanel sharedFontPanel] isVisible]);
}

bool take_picked_font(std::string* family) {
    if (!g_has_font) return false;
    g_has_font = false;
    *family = g_picked_family;
    return true;
}

}  // namespace es::app
