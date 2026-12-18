// everscore -- SDL3 frontend.
//
//   everscore [--host 255.255.255.255] [--port 54545]
//   everscore --screenshot out.png [--scale 2] [--settings s.json] [--state g.json]
//             [--manual] [--send] [--settings-page]
//
// --screenshot renders one frame of the whole window offscreen and exits; the
// other flags set up what it shows. --settings takes the QSettings-keyed JSON
// the settings file uses; --state takes {"home_score", "visitor_score",
// "home_fouls", "visitor_fouls", "period", "shot", "clock_tenths"}.

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3_image/SDL_image.h>
#include <SDL3_ttf/SDL_ttf.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "core/log.hpp"
#include "app/control_panel.hpp"
#include "app/dialogs.hpp"
#include "app/fonts.hpp"
#include "app/io_threads.hpp"
#include "app/ndi.hpp"
#include "app/platform.hpp"
#include "app/scorebug.hpp"
#include "app/splash_video.hpp"
#include "app/ui/painter.hpp"
#include "app/ui/widgets.hpp"
#include "core/color.hpp"
#include "core/game_packet.hpp"
#include "core/json.hpp"
#include "core/scoreboard.hpp"
#include "core/session.hpp"
#include "core/settings.hpp"
#include "core/udp_socket.hpp"

using namespace es;

namespace {

constexpr float kBugWidth = 960;
constexpr float kWindowWidth = kBugWidth + app::ControlPanel::kWidth;  // 1365
constexpr float kWindowHeight = 540;

// Assets ship next to the executable (Windows), in Resources (macOS bundle),
// or, when running from the build tree, in the source checkout.
std::string asset_root() {
    const char* base = SDL_GetBasePath();
    const std::string b = base ? base : "";
    for (const std::string& dir : {b, b + "../Resources/"}) {
        SDL_PathInfo info;
        if (SDL_GetPathInfo((dir + "media").c_str(), &info) && info.type == SDL_PATHTYPE_DIRECTORY) return dir;
    }
#ifdef EVERSCORE_SOURCE_DIR
    return std::string(EVERSCORE_SOURCE_DIR) + "/";
#else
    return b;
#endif
}

std::optional<core::Json> read_json(const char* path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::stringstream ss;
    ss << in.rdbuf();
    return core::Json::parse(ss.str());
}

void board_from_json(const core::Json& j, core::Scoreboard& b) {
    auto get = [&](const char* k, int fallback) { return core::json_to_int(j.find(k), fallback); };
    b.set_home_score(get("home_score", 0));
    b.set_visitor_score(get("visitor_score", 0));
    b.set_home_fouls(get("home_fouls", 0));
    b.set_visitor_fouls(get("visitor_fouls", 0));
    b.set_period(get("period", 1));
    b.set_shot(get("shot", 0));
    b.clock_tenths = std::clamp(get("clock_tenths", 0), 0, 59999);
}

std::string settings_path() {
    char* pref = SDL_GetPrefPath("The Evergreen State College", "everscore");
    std::string p = pref ? std::string(pref) + "settings.json" : "everscore-settings.json";
    SDL_free(pref);
    return p;
}

double now_seconds() { return static_cast<double>(SDL_GetTicksNS()) / 1e9; }

struct Options {
    std::string host = "255.255.255.255";
    int port = 54545;
    const char* screenshot = nullptr;
    float shot_scale = 2.0f;
    const char* settings_file = nullptr;
    const char* state_file = nullptr;
    const char* packets_file = nullptr;     // lines of "ip json", fed as received UDP
    std::vector<std::pair<float, float>> clicks;  // simulated before the screenshot
    bool manual = false, send = false, settings_page = false;
    bool intro = true;
};

Options parse_args(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool has_value = i + 1 < argc;
        if (a == "--host" && has_value) o.host = argv[++i];
        else if (a == "--port" && has_value) o.port = std::atoi(argv[++i]);
        else if (a == "--screenshot" && has_value) o.screenshot = argv[++i];
        else if (a == "--scale" && has_value) o.shot_scale = static_cast<float>(std::atof(argv[++i]));
        else if (a == "--settings" && has_value) o.settings_file = argv[++i];
        else if (a == "--state" && has_value) o.state_file = argv[++i];
        else if (a == "--packets" && has_value) o.packets_file = argv[++i];
        else if (a == "--click" && has_value) {
            float x = 0, y = 0;
            if (std::sscanf(argv[++i], "%f,%f", &x, &y) == 2) o.clicks.emplace_back(x, y);
        }
        else if (a == "--manual") o.manual = true;
        else if (a == "--send") o.send = true;
        else if (a == "--settings-page") o.settings_page = true;
        else if (a == "--no-intro") o.intro = false;
    }
    return o;
}

}  // namespace

int main(int argc, char** argv) {
    // Line-buffered so log lines survive the process being killed.
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    const Options opt = parse_args(argc, argv);

    SDL_SetAppMetadata("everscore", "2.0.0", "com.evergreen.everscore");
    if (!SDL_Init(SDL_INIT_VIDEO) || !TTF_Init()) {
        core::log_line("init: %s\n", SDL_GetError());
        return 1;
    }
    app::keep_awake();

    // The log file sits beside the settings. Screenshot runs don't touch it.
    if (!opt.screenshot) {
        char* pref = SDL_GetPrefPath("The Evergreen State College", "everscore");
        if (pref) {
            core::log_open(std::string(pref) + "everscore.log");
            SDL_free(pref);
        }
        SDL_SetLogOutputFunction(
            [](void*, int, SDL_LogPriority, const char* message) { core::log_line("%s", message); }, nullptr);
    }
    core::log_line("everscore %s on %s, %d logical cores, %d MB RAM", "2.0.0", SDL_GetPlatform(),
                   SDL_GetNumLogicalCPUCores(), SDL_GetSystemRAM());
    if (!core::log_path().empty()) core::log_line("log: %s", core::log_path().c_str());

    // ---- Settings ---------------------------------------------------------
    core::AppSettings settings;
    const std::string settings_file = settings_path();
    if (opt.settings_file) {
        if (auto j = read_json(opt.settings_file)) settings = core::AppSettings::from_json(*j);
    } else {
        bool imported = false;
        settings = core::load_settings(settings_file, &imported);
        if (imported) core::log_line("imported settings from the previous everscore into %s\n", settings_file.c_str());
    }
    const bool persist = !opt.settings_file && !opt.screenshot;

    // ---- Network ------------------------------------------------------------
    core::UdpSocket udp;
    std::string err;
    if (!opt.screenshot) {
        if (!udp.bind(static_cast<std::uint16_t>(opt.port), &err)) {
            core::log_line("failed to bind UDP socket on 0.0.0.0:%d: %s\n", opt.port, err.c_str());
            return 1;
        }
        core::log_line("listening for scoreboard data on UDP 0.0.0.0:%d\n", opt.port);
    }
    // Multicast alongside broadcast, so everscores on other subnets of the
    // same campus network find each other with no address typed in.
    std::string multicast_iface;
    auto setup_multicast = [&] {
        if (!udp.is_open()) return;
        const std::string ip = core::local_ipv4_address();
        if (ip == multicast_iface) return;
        std::string why;
        if (!udp.set_multicast_sending(ip, 16, &why)) core::log_line("multicast send setup: %s\n", why.c_str());
        if (udp.join_group(core::kEverscoreGroup, ip, &why))
            core::log_line("joined multicast group %s on %s\n", core::kEverscoreGroup, ip.c_str());
        else
            core::log_line("multicast join: %s\n", why.c_str());
        multicast_iface = ip;
    };
    setup_multicast();
    core::Session session(&settings, [&](const std::string& payload) {
        if (!udp.is_open()) return;
        const auto port = static_cast<std::uint16_t>(opt.port);
        if (!udp.send_to(opt.host, port, payload)) core::log_line("failed to send UDP packet\n");
        // Receivers on the same subnet get both copies; the sequence filter
        // drops the second.
        udp.send_to(core::kEverscoreGroup, port, payload);
        // And straight to every receiver that asked: no waiting for a Wi-Fi
        // beacon, and lost packets are retried.
        for (const std::string& ip : session.subscribers()) udp.send_to(ip, port, payload);
    });
    // Every launch starts in Automatic. The scorer's-table machine is the
    // Windows one, so it starts sending; Macs start listening. (Saved modes
    // are not restored -- the QML never restored them either.)
    session.set_manual(false);
#ifdef _WIN32
    session.set_send(true);
#else
    session.set_send(false);
#endif
    if (opt.manual) session.set_manual(true);
    else if (opt.send) session.set_send(true);
    if (opt.state_file)
        if (auto j = read_json(opt.state_file)) board_from_json(*j, session.board());
    session.take_settings_dirty();  // the switches above are not user edits
    session.set_sender_name(core::host_name());

    // ---- Window -------------------------------------------------------------
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    const SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY | (opt.screenshot ? SDL_WINDOW_HIDDEN : 0);
    // The intro opens the window at the score bug's width and widens it once
    // the clip has played.
    const std::string root_for_intro = asset_root();
    std::unique_ptr<app::SplashVideo> splash;
    if (opt.intro && !opt.screenshot) {
        splash = app::SplashVideo::open(root_for_intro + "media/splash.mp4", 1920, 1080);
        if (splash) core::log_line("intro: decoding splash at %dx%d", splash->width(), splash->height());
        else core::log_line("intro: could not decode media/splash.mp4; skipping the intro");
    }
    const float initial_width = splash ? kBugWidth : kWindowWidth;
    if (!SDL_CreateWindowAndRenderer("everscore", static_cast<int>(initial_width), static_cast<int>(kWindowHeight),
                                     flags, &window, &renderer)) {
        core::log_line("window: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(renderer, 1);
    {
        int pw = 0, ph = 0;
        SDL_GetRenderOutputSize(renderer, &pw, &ph);
        core::log_line("renderer: %s, output %dx%d, display scale %.2f, video driver %s", SDL_GetRendererName(renderer),
                       pw, ph, SDL_GetWindowDisplayScale(window), SDL_GetCurrentVideoDriver());
        int count = 0;
        SDL_DisplayID* displays = SDL_GetDisplays(&count);
        for (int i = 0; i < count; ++i) {
            SDL_Rect b{};
            SDL_GetDisplayBounds(displays[i], &b);
            core::log_line("display %d: %s %dx%d at %d,%d%s", i, SDL_GetDisplayName(displays[i]), b.w, b.h, b.x, b.y,
                           displays[i] == SDL_GetPrimaryDisplay() ? " (primary)" : "");
        }
        SDL_free(displays);
    }

    const std::string root = asset_root();
    auto fonts = std::make_unique<app::FontLibrary>(root);
    auto bug = std::make_unique<app::Scorebug>(renderer, root, fonts.get());
    auto painter = std::make_unique<app::ui::Painter>(renderer, fonts.get());
    auto ui = std::make_unique<app::ui::Ui>(painter.get());
    auto panel = std::make_unique<app::ControlPanel>(renderer, root);
    // Screenshot set-up: received packets, then clicks, each click one
    // press/release pair of offscreen frames.
    if (opt.packets_file) {
        std::ifstream in(opt.packets_file);
        std::string line;
        double t = 1.0;
        while (std::getline(in, line)) {
            const auto sp = line.find(' ');
            if (sp == std::string::npos) continue;
            session.on_udp(line.substr(sp + 1), line.substr(0, sp), t);
            t += 0.01;
        }
    }
    std::vector<std::pair<float, float>> clicks = opt.clicks;
    if (opt.settings_page) clicks.insert(clicks.begin(), {kBugWidth + 360, 40});
    for (const auto& [cx, cy] : clicks) {
        app::ControlPanel::Status st;
        SDL_Event press{};
        press.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        press.button.button = SDL_BUTTON_LEFT;
        press.button.x = cx;
        press.button.y = cy;
        ui->on_event(press, 1, 1);
        ui->begin_frame(now_seconds());
        panel->frame(*ui, kBugWidth, session, settings, st);
        ui->end_frame();
        SDL_Event release = press;
        release.type = SDL_EVENT_MOUSE_BUTTON_UP;
        ui->on_event(release, 1, 1);
        ui->begin_frame(now_seconds());
        panel->frame(*ui, kBugWidth, session, settings, st);
        ui->end_frame();
    }
    if (!clicks.empty()) {
        SDL_Event away{};
        away.type = SDL_EVENT_WINDOW_MOUSE_LEAVE;
        ui->on_event(away, 1, 1);
    }

    app::ControlPanel::Status status;
    status.local_ip = core::local_ipv4_address();
    core::log_line("assets: %s", root.c_str());
    core::log_line("fonts: body %s; this computer is %s at %s", fonts->body_family().c_str(), core::host_name().c_str(),
                   status.local_ip.c_str());
    core::log_line("settings: %s, sport %s, %zu preset(s), source IP %s", settings_file.c_str(),
                   core::sport_key(settings.sport), settings.presets.size(),
                   settings.source_ip.empty() ? "(auto)" : settings.source_ip.c_str());
    core::log_line("mode at start: %s + %s", session.manual() ? "manual" : "automatic",
                   session.sending() ? "send" : "listen");

    auto draw = [&](float scale) {
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        bug->draw(SDL_FRect{0, 0, kBugWidth * scale, kWindowHeight * scale}, session.board(), settings);
        painter->begin(scale);
        ui->begin_frame(now_seconds());
        const auto actions = panel->frame(*ui, kBugWidth, session, settings, status);
        ui->end_frame();
        painter->end();
        return actions;
    };

    if (opt.screenshot) {
        const int w = static_cast<int>(kWindowWidth * opt.shot_scale), h = static_cast<int>(kWindowHeight * opt.shot_scale);
        SDL_Texture* target = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, w, h);
        SDL_SetRenderTarget(renderer, target);
        draw(opt.shot_scale);
        SDL_Surface* s = SDL_RenderReadPixels(renderer, nullptr);
        const bool ok = s && IMG_SavePNG(s, opt.screenshot);
        core::log_line("screenshot %s: %s\n", ok ? "written" : "failed", opt.screenshot);
        if (s) SDL_DestroySurface(s);
        SDL_SetRenderTarget(renderer, nullptr);
        SDL_DestroyTexture(target);
        panel.reset();
        ui.reset();
        painter.reset();
        bug.reset();
        fonts.reset();
        SDL_Quit();
        return ok ? 0 : 1;
    }

    // ---- Live -----------------------------------------------------------------
    const Uint32 wake_event = SDL_RegisterEvents(1);
    // A logo file was chosen: code 0 home, 1 away, 2 custom; data1 is a malloc'd path.
    const Uint32 logo_event = SDL_RegisterEvents(1);
    struct LogoRequest {
        Uint32 event;
        int which;
    };
    static LogoRequest logo_requests[3] = {{logo_event, 0}, {logo_event, 1}, {logo_event, 2}};
    auto pick_logo = [&](int which) {
        static const SDL_DialogFileFilter filters[] = {{"Images", "png;jpg;jpeg;svg;bmp;gif;tga"}, {"All files", "*"}};
        SDL_ShowOpenFileDialog(
            [](void* userdata, const char* const* files, int) {
                // May run on another thread: hand the path to the main loop.
                const auto* req = static_cast<LogoRequest*>(userdata);
                if (!files || !files[0]) return;
                SDL_Event ev{};
                ev.type = req->event;
                ev.user.code = req->which;
                ev.user.data1 = SDL_strdup(files[0]);
                SDL_PushEvent(&ev);
            },
            &logo_requests[which], window, filters, 2, nullptr, false);
    };
    auto io = std::make_unique<app::IoThreads>(&udp, wake_event);
    const SDL_WindowID main_id = SDL_GetWindowID(window);

    // Projection: a second window showing only the score bug, fullscreen on
    // the first display that isn't the main one, else a 960x540 window.
    struct Projection {
        SDL_Window* window = nullptr;
        SDL_Renderer* renderer = nullptr;
        std::unique_ptr<app::Scorebug> bug;
    } proj;
    auto close_projection = [&] {
        if (!proj.window) return;
        proj.bug.reset();
        SDL_DestroyRenderer(proj.renderer);
        SDL_DestroyWindow(proj.window);
        proj = {};
    };
    auto open_projection = [&] {
        if (proj.window) return;
        int count = 0;
        SDL_DisplayID* displays = SDL_GetDisplays(&count);
        const SDL_DisplayID primary = SDL_GetPrimaryDisplay();
        SDL_DisplayID external = 0;
        for (int i = 0; i < count; ++i)
            if (displays[i] != primary) {
                external = displays[i];
                break;
            }
        SDL_free(displays);
        if (!SDL_CreateWindowAndRenderer("Projection", 960, 540, SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_RESIZABLE,
                                         &proj.window, &proj.renderer)) {
            core::log_line("projection window: %s\n", SDL_GetError());
            proj = {};
            return;
        }
        SDL_SetRenderVSync(proj.renderer, 1);
        if (external) {
            SDL_Rect bounds;
            SDL_GetDisplayBounds(external, &bounds);
            SDL_SetWindowPosition(proj.window, bounds.x, bounds.y);
            SDL_SetWindowFullscreen(proj.window, true);
        }
        proj.bug = std::make_unique<app::Scorebug>(proj.renderer, root, fonts.get());
    };
    auto draw_projection = [&] {
        if (!proj.window) return;
        int w = 0, h = 0;
        SDL_GetRenderOutputSize(proj.renderer, &w, &h);
        SDL_SetRenderDrawColor(proj.renderer, 0, 0, 0, 255);
        SDL_RenderClear(proj.renderer);
        // Aspect-fit, centered on black.
        const float s = std::min(static_cast<float>(w) / kBugWidth, static_cast<float>(h) / kWindowHeight);
        const SDL_FRect dst{(static_cast<float>(w) - kBugWidth * s) / 2, (static_cast<float>(h) - kWindowHeight * s) / 2,
                            kBugWidth * s, kWindowHeight * s};
        proj.bug->draw(dst, session.board(), settings);
        SDL_RenderPresent(proj.renderer);
    };

    // NDI: the score bug rendered offscreen at 1920x1080, 30 times a second.
    app::NdiSender ndi;
    core::log_line("NDI support available: %s\n", ndi.available() ? ndi.library_path().c_str() : "no");
    SDL_Texture* ndi_target = nullptr;
    double next_ndi = 0;
    auto ndi_frame = [&] {
        if (!ndi_target) {
            ndi_target = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET,
                                           app::NdiSender::kWidth, app::NdiSender::kHeight);
            if (!ndi_target) return;
        }
        SDL_SetRenderTarget(renderer, ndi_target);
        bug->draw(SDL_FRect{0, 0, static_cast<float>(app::NdiSender::kWidth), static_cast<float>(app::NdiSender::kHeight)},
                  session.board(), settings);
        SDL_Surface* frame = SDL_RenderReadPixels(renderer, nullptr);
        SDL_SetRenderTarget(renderer, nullptr);
        if (!frame) return;
        // ARGB8888 is B,G,R,A in memory on little-endian machines: NDI's BGRX.
        if (frame->format != SDL_PIXELFORMAT_ARGB8888 && frame->format != SDL_PIXELFORMAT_XRGB8888) {
            SDL_Surface* conv = SDL_ConvertSurface(frame, SDL_PIXELFORMAT_ARGB8888);
            SDL_DestroySurface(frame);
            frame = conv;
            if (!frame) return;
        }
        ndi.send(static_cast<const std::uint8_t*>(frame->pixels), frame->pitch);
        SDL_DestroySurface(frame);
    };
    // ---- Intro -----------------------------------------------------------------
    enum class Phase { Splash, Reveal, Normal };
    Phase phase = splash ? Phase::Splash : Phase::Normal;
    SDL_Texture* splash_tex = nullptr;
    double splash_start = 0, next_splash_frame = 0, reveal_start = 0;
    int reveal_x0 = 0, reveal_y0 = 0;
    bool splash_has_frame = false;
    auto advance_splash = [&](double t) {
        if (splash_start == 0) splash_start = t;
        // Decode up to the frame due now; the clip is 30 fps and short.
        while (t - splash_start >= next_splash_frame) {
            if (!splash->next()) {
                splash.reset();
                phase = Phase::Reveal;
                reveal_start = t;
                SDL_GetWindowPosition(window, &reveal_x0, &reveal_y0);
                return;
            }
            if (!splash_tex)
                splash_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                               splash->width(), splash->height());
            if (splash_tex) {
                SDL_SetTextureScaleMode(splash_tex, SDL_SCALEMODE_LINEAR);
                SDL_UpdateTexture(splash_tex, nullptr, splash->pixels(), splash->pitch());
                splash_has_frame = true;
            }
            next_splash_frame = splash->pts() + 1.0 / 30.0;
        }
    };
    auto draw_splash = [&] {
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        if (splash_tex && splash_has_frame) {
            int w = 0, h = 0;
            SDL_GetRenderOutputSize(renderer, &w, &h);
            float tw = 0, th = 0;
            SDL_GetTextureSize(splash_tex, &tw, &th);
            const float s = std::min(static_cast<float>(w) / tw, static_cast<float>(h) / th);
            const SDL_FRect d{(static_cast<float>(w) - tw * s) / 2, (static_cast<float>(h) - th * s) / 2, tw * s, th * s};
            SDL_RenderTexture(renderer, splash_tex, nullptr, &d);
        }
        SDL_RenderPresent(renderer);
    };
    bool text_input_on = false;
    double next_network_check = now_seconds() + 10;
    double save_at = 0;
    bool running = true;
    bool dirty = true;

    while (running) {
        const double now = now_seconds();
        double wake = std::min(session.next_tick(now), ui->next_blink());
        if (save_at > 0) wake = std::min(wake, save_at);
        wake = std::min(wake, next_network_check);
        if (ui->wants_frames()) wake = std::min(wake, now + 1.0 / 60.0);
        if (app::picker_open()) wake = std::min(wake, now + 0.05);
        if (ndi.streaming()) wake = std::min(wake, next_ndi);
        if (phase == Phase::Splash) wake = std::min(wake, splash_start + next_splash_frame);
        if (phase == Phase::Reveal) wake = now;
        if (dirty) wake = now;

        SDL_Event e;
        const Sint32 timeout = static_cast<Sint32>(std::clamp((wake - now) * 1000.0, 0.0, 1000.0));
        if (SDL_WaitEventTimeout(&e, timeout)) {
            do {
                switch (e.type) {
                    case SDL_EVENT_QUIT: running = false; break;
                    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                        if (e.window.windowID == main_id) running = false;
                        else close_projection();
                        dirty = true;
                        break;
                    case SDL_EVENT_WINDOW_EXPOSED:
                    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: dirty = true; break;
                    case SDL_EVENT_KEY_DOWN:
                        if (proj.window && e.key.windowID == SDL_GetWindowID(proj.window)) {
                            if (e.key.key == SDLK_ESCAPE) close_projection();
                            dirty = true;
                            break;
                        }
                        [[fallthrough]];
                    default:
                        if (e.type == logo_event) {
                            const std::string url = app::path_to_file_url(static_cast<char*>(e.user.data1));
                            SDL_free(e.user.data1);
                            (e.user.code == 0   ? settings.home_logo
                             : e.user.code == 1 ? settings.opponent_logo
                                                : settings.custom_logo_file) = url;
                            save_at = now_seconds() + 0.5;
                            dirty = true;
                        } else if (e.type == wake_event) {
                            const double t = now_seconds();
                            for (const app::IoEvent& ev : io->drain()) {
                                if (const auto* su = std::get_if<app::SerialUpdate>(&ev))
                                    dirty |= session.on_serial(su->state);
                                else if (const auto* up = std::get_if<app::UdpPacket>(&ev)) {
                                    if (core::is_subscribe(up->payload)) session.on_subscribe(up->from_ip, t);
                                    else dirty |= session.on_udp(up->payload, up->from_ip, t);
                                }
                            }
                        } else {
                            // Mouse/keyboard for the panel, in logical coordinates.
                            SDL_Window* from = SDL_GetWindowFromEvent(&e);
                            if (from && from != window) break;
                            ui->on_event(e, 1.0f, 1.0f);
                            if (e.type == SDL_EVENT_MOUSE_MOTION || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                                e.type == SDL_EVENT_MOUSE_BUTTON_UP || e.type == SDL_EVENT_KEY_DOWN ||
                                e.type == SDL_EVENT_TEXT_INPUT || e.type == SDL_EVENT_WINDOW_MOUSE_LEAVE)
                                dirty = true;
                        }
                        break;
                }
            } while (SDL_PollEvent(&e));
        }
        if (!running) break;

        const double t = now_seconds();
        dirty |= session.tick(t);
        if (const std::string to = session.subscription_due(t); !to.empty() && udp.is_open())
            udp.send_to(to, static_cast<std::uint16_t>(opt.port), core::subscribe_payload());
        {
            app::ColorTarget target;
            core::Rgba color;
            while (app::take_picked_color(&target, &color)) {
                (target == app::ColorTarget::Home ? settings.home_color : settings.opponent_color) =
                    core::format_color(color);
                save_at = t + 0.5;
                dirty = true;
            }
            std::string family;
            if (app::take_picked_font(&family)) {
                settings.font_family = family;
                save_at = t + 0.5;
                dirty = true;
            }
        }
        if (ui->wants_frames() && t >= wake) dirty = true;
        if (save_at > 0 && t >= save_at) {
            save_settings(settings_file, settings);
            save_at = 0;
        }
        if (t >= next_network_check) {
            // A laptop that changed networks rejoins the group on its new
            // interface, and shows its new address.
            next_network_check = t + 10;
            const std::string ip = core::local_ipv4_address();
            if (ip != status.local_ip) {
                status.local_ip = ip;
                dirty = true;
            }
            setup_multicast();
        }
        if (ndi.streaming() && t >= next_ndi) {
            ndi_frame();
            next_ndi = std::max(next_ndi + 1.0 / app::NdiSender::kFps, t);
        }
        if (phase == Phase::Splash) {
            advance_splash(t);
            if (phase == Phase::Splash) {
                draw_splash();
                continue;
            }
        }
        if (phase == Phase::Reveal) {
            // QML: lockedWidth 960 -> 1365 and x -= 202, both over 1 s InOutQuad.
            const float k = static_cast<float>(std::min(1.0, (t - reveal_start) / 1.0));
            const float e = k < 0.5f ? 2 * k * k : 1 - (-2 * k + 2) * (-2 * k + 2) / 2;
            SDL_SetWindowSize(window, static_cast<int>(std::lround(kBugWidth + (kWindowWidth - kBugWidth) * e)),
                              static_cast<int>(kWindowHeight));
            SDL_SetWindowPosition(window, reveal_x0 - static_cast<int>(std::lround(202 * e)), reveal_y0);
            if (k >= 1.0f) {
                phase = Phase::Normal;
                if (splash_tex) SDL_DestroyTexture(splash_tex);
                splash_tex = nullptr;
            }
            dirty = true;
        }
        if (!dirty) continue;

        status.projecting = proj.window != nullptr;
        status.ndi_available = ndi.available();
        status.ndi_streaming = ndi.streaming();
        const auto actions = draw(SDL_GetWindowPixelDensity(window));
        SDL_RenderPresent(renderer);
        draw_projection();
        dirty = false;

        for (app::ControlPanel::Action a : actions) {
            switch (a) {
                case app::ControlPanel::Action::ClearGraphics:
                    settings.home_name = "HOME";
                    settings.opponent_name = "GUEST";
                    settings.home_logo.clear();
                    settings.opponent_logo.clear();
                    session.send_manual_update();
                    save_at = t + 0.5;
                    break;
                case app::ControlPanel::Action::SettingsChanged: save_at = t + 0.5; break;
                case app::ControlPanel::Action::PickHomeColor:
                    app::open_color_picker(app::ColorTarget::Home,
                                           core::parse_color(settings.home_color).value_or(core::Rgba{255, 0, 0, 255}));
                    break;
                case app::ControlPanel::Action::PickAwayColor:
                    app::open_color_picker(app::ColorTarget::Away, core::parse_color(settings.opponent_color)
                                                                       .value_or(core::Rgba{0, 0, 255, 255}));
                    break;
                case app::ControlPanel::Action::PickHomeLogo: pick_logo(0); break;
                case app::ControlPanel::Action::PickAwayLogo: pick_logo(1); break;
                case app::ControlPanel::Action::PickCustomLogo: pick_logo(2); break;
                case app::ControlPanel::Action::PickFont: app::open_font_picker(settings.font_family); break;
                case app::ControlPanel::Action::ToggleProjection:
                    if (proj.window) close_projection();
                    else open_projection();
                    break;
                case app::ControlPanel::Action::ToggleNdi:
                    if (ndi.streaming()) {
                        ndi.stop();
                    } else if (ndi.start()) {
                        next_ndi = t;
                    }
                    break;
            }
            dirty = true;
        }
        if (session.take_settings_dirty()) save_at = t + 0.5;
        if (!persist) save_at = 0;

        if (ui->has_text_focus() != text_input_on) {
            text_input_on = ui->has_text_focus();
            if (text_input_on) SDL_StartTextInput(window);
            else SDL_StopTextInput(window);
        }
    }

    if (persist) save_settings(settings_file, settings);
    core::log_line("quitting");
    ndi.stop();
    if (ndi_target) SDL_DestroyTexture(ndi_target);
    close_projection();
    io.reset();
    udp.close();
    panel.reset();
    ui.reset();
    painter.reset();
    bug.reset();
    fonts.reset();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    TTF_Quit();
    SDL_Quit();
    return 0;
}
