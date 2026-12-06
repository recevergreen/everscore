#pragma once

#include <SDL3/SDL.h>

#include <string>
#include <vector>

#include "app/ui/widgets.hpp"
#include "core/session.hpp"
#include "core/settings.hpp"

namespace es::app {

// The 405 px column right of the score bug: mode switches, network and
// projection, and either the game controls (manual mode) or the settings
// page. Laid out to the QML's measured geometry.
class ControlPanel {
public:
    static constexpr float kWidth = 405;

    enum class Action {
        ToggleProjection,
        ToggleNdi,
        PickHomeColor,
        PickAwayColor,
        PickHomeLogo,
        PickAwayLogo,
        PickCustomLogo,
        PickFont,
        ClearGraphics,
        SettingsChanged,  // something the score bug shows changed
    };

    struct Status {
        std::string local_ip;
        bool projecting = false;
        bool ndi_available = false;
        bool ndi_streaming = false;
    };

    ControlPanel(SDL_Renderer* renderer, const std::string& asset_root);
    ~ControlPanel();

    // Draws at x (the panel's left edge) and returns what the user asked for.
    std::vector<Action> frame(ui::Ui& ui, float x, core::Session& session, core::AppSettings& settings,
                              const Status& status);

private:
    void main_page(ui::Ui& ui, float x0, float y, core::Session& s, core::AppSettings& st, const Status& status,
                   std::vector<Action>& out);
    void settings_page(ui::Ui& ui, float x0, float y, core::Session& s, core::AppSettings& st,
                       std::vector<Action>& out);
    void stepper(ui::Ui& ui, const std::string& id, const ui::Rect& box, const std::string& title, int which,
                 core::Session& s);

    SDL_Texture* gear_ = nullptr;
    bool settings_open_ = false;
    std::string minutes_ = "00";
    std::string seconds_ = "00";
    std::string source_ip_;
    bool source_ip_loaded_ = false;
};

}  // namespace es::app
