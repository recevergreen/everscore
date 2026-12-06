#pragma once

#include <string>

#include "core/color.hpp"

namespace es::app {

// The OS pickers the QML's ColorDialog and FontDialog put on screen. Results
// are polled from the main loop rather than delivered by callback: the
// pickers report on the OS's turn of the event loop (macOS) or on a dialog
// thread (Windows), and the app applies them between frames.

enum class ColorTarget { Home, Away };

void open_color_picker(ColorTarget target, core::Rgba initial);
// True once per change; the macOS panel reports live as the user drags.
bool take_picked_color(ColorTarget* target, core::Rgba* color);

void open_font_picker(const std::string& current_family);
bool take_picked_font(std::string* family);

// Whether a picker is on screen (the main loop polls faster while one is).
bool picker_open();

// "file:///path%20with%20spaces/logo.png", the form QML stored logos in.
std::string path_to_file_url(const std::string& path);

}  // namespace es::app
