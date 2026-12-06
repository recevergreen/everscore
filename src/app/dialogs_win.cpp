// Windows color and font pickers. Each runs its modal dialog on its own
// thread so the scoreboard keeps updating; the result is polled.

#include "app/dialogs.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>

#include <atomic>
#include <mutex>
#include <thread>

namespace es::app {

namespace {

std::mutex g_mutex;
std::atomic<bool> g_color_busy{false};
std::atomic<bool> g_font_busy{false};
bool g_has_color = false;
ColorTarget g_color_target = ColorTarget::Home;
core::Rgba g_color;
bool g_has_font = false;
std::string g_family;

std::string narrow(const wchar_t* w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n > 0 ? n - 1 : 0), '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

}  // namespace

void open_color_picker(ColorTarget target, core::Rgba initial) {
    if (g_color_busy.exchange(true)) return;
    std::thread([target, initial] {
        static COLORREF custom[16] = {};
        CHOOSECOLORW cc{};
        cc.lStructSize = sizeof cc;
        cc.rgbResult = RGB(initial.r, initial.g, initial.b);
        cc.lpCustColors = custom;
        cc.Flags = CC_FULLOPEN | CC_RGBINIT;
        if (ChooseColorW(&cc)) {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_color = {GetRValue(cc.rgbResult), GetGValue(cc.rgbResult), GetBValue(cc.rgbResult), 255};
            g_color_target = target;
            g_has_color = true;
        }
        g_color_busy = false;
    }).detach();
}

bool take_picked_color(ColorTarget* target, core::Rgba* color) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_has_color) return false;
    g_has_color = false;
    *target = g_color_target;
    *color = g_color;
    return true;
}

void open_font_picker(const std::string& current_family) {
    if (g_font_busy.exchange(true)) return;
    std::thread([current_family] {
        LOGFONTW lf{};
        MultiByteToWideChar(CP_UTF8, 0, current_family.c_str(), -1, lf.lfFaceName, LF_FACESIZE);
        CHOOSEFONTW cf{};
        cf.lStructSize = sizeof cf;
        cf.lpLogFont = &lf;
        cf.Flags = CF_SCREENFONTS | CF_NOSIZESEL | CF_NOSTYLESEL | (current_family.empty() ? 0 : CF_INITTOLOGFONTSTRUCT);
        if (ChooseFontW(&cf)) {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_family = narrow(lf.lfFaceName);
            g_has_font = true;
        }
        g_font_busy = false;
    }).detach();
}

bool picker_open() { return g_color_busy || g_font_busy; }

bool take_picked_font(std::string* family) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_has_font) return false;
    g_has_font = false;
    *family = g_family;
    return true;
}

}  // namespace es::app
