/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "app.h"

#include "application_config.h"
#include "asset_manager.h"
#include "help_popup.h"
#include "logger.h"
#include "linux_input.h"
#include "screenshot_service.h"
#include "screen_manager.h"
#include "store_update.h"
#include "base_viewmodel.h"
#include "camera_controller.h"
#include "watermark.h"
#include "theme.h"
#include "toast.h"

#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>

#if USE_DESKTOP
#include "desktop_simulator_frame.h"
#endif

#if !USE_DESKTOP
#if APP_USE_DRM
#include "src/drivers/display/drm/lv_linux_drm.h"
#else
#include "src/drivers/display/fb/lv_linux_fbdev.h"
#endif
#endif

#ifndef APP_FRAMEBUFFER_DEVICE
#define APP_FRAMEBUFFER_DEVICE "/dev/fb0"
#endif

#ifndef APP_DRM_DEVICE
#define APP_DRM_DEVICE "/dev/dri/card0"
#endif

#ifndef APP_DRM_CONNECTOR_ID
#define APP_DRM_CONNECTOR_ID -1
#endif

#ifndef APP_CONFIG_FILE
#define APP_CONFIG_FILE "phimtho.conf"
#endif

namespace app {
namespace {

// SIGTERM (systemd at poweroff, the power slider, the launcher closing us),
// SIGINT and SIGHUP end the app through the same path as holding Esc. The
// handler only sets a flag (the loop sleeps at most 16 ms), both async-signal-safe.
volatile std::sig_atomic_t g_stop_signal = 0;

void on_stop_signal(int sig) {
    g_stop_signal = sig;
}

void install_stop_signals() {
    struct sigaction sa {};
    sa.sa_handler = on_stop_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGHUP, &sa, nullptr);
}

void quit_requested_observer(lv_observer_t* observer, lv_subject_t* subject) {
    auto* running = static_cast<bool*>(lv_observer_get_user_data(observer));
    if (running && lv_subject_get_int(subject)) {
        *running = false;
    }
}

struct DarkModePersistence {
    std::string config_path;
    bool last_dark_mode;
};

std::string writable_config_path() {
#if USE_DESKTOP
    return APP_CONFIG_FILE;
#else
    if (const char* xdg_config_home = std::getenv("XDG_CONFIG_HOME")) {
        const std::filesystem::path root(xdg_config_home);
        if (!root.empty() && root.is_absolute()) {
            return (root / "phimtho" / "phimtho.conf").string();
        }
    }
    if (const char* home = std::getenv("HOME")) {
        const std::filesystem::path root(home);
        if (!root.empty() && root.is_absolute()) {
            return (root / ".config" / "phimtho" / "phimtho.conf").string();
        }
    }
    return APP_CONFIG_FILE;
#endif
}

bool save_option(const std::string& path, const std::string& key, bool value) {
    std::string error;
    const bool saved = save_application_option(path, key, value, error);
    if (saved) {
        LOG_INFO("saved config: {} ({}={})", path, key, value ? "yes" : "no");
    } else {
        LOG_WARN("failed to save config {}: {}", path, error);
    }
    return saved;
}

void persist_dark_mode_observer(lv_observer_t* observer, lv_subject_t* subject) {
    auto* persistence = static_cast<DarkModePersistence*>(lv_observer_get_user_data(observer));
    if (!persistence) {
        return;
    }
    const bool dark_mode = lv_subject_get_int(subject) != 0;
    if (dark_mode == persistence->last_dark_mode) {
        return;
    }
    persistence->last_dark_mode = dark_mode;

    save_option(persistence->config_path, "dark_mode", dark_mode);
}

class ShortcutController {
public:
    ShortcutController(viewmodel::BaseViewModel& view_model, AssetManager& assets, ScreenManager& screens)
        : view_model_(view_model),
          screens_(screens),
          toast_(std::make_unique<view::widgets::Toast>(lv_layer_top(), view_model, assets)),
          help_popup_(std::make_unique<view::widgets::HelpPopup>(lv_layer_top(), view_model, assets)) {
        toast_->build();
        help_popup_->build();
        platform::set_global_key_listener(global_key_listener, this);
        platform::set_key_release_listener(key_release_listener, this);
    }

    ~ShortcutController() {
        platform::clear_key_release_listener(key_release_listener, this);
        platform::clear_global_key_listener(global_key_listener, this);
    }

    /// The reminder about a new version, until the next key; R answers it with "never again".
    /// False when something else is there.
    bool remind(const std::string& text) {
        if (toast_->visible() || help_popup_->visible() || exit_key_pressed_ != 0) {
            return false;
        }
        toast_->show_highlighted(text + "\n", "R", "  don't remind me again", view::widgets::ToastTone::Default, 10000);
        reminding_ = true;
        return true;
    }

    /// Whether reminders are on, and what to call when R changes that (false: could not save it).
    void set_reminders(bool on, std::function<bool(bool on)> changed) {
        reminders_ = on;
        reminders_changed_ = std::move(changed);
    }

private:
    /// R: off while a reminder shows, on again at any time.
    bool switch_reminders(bool shown) {
        if (!reminders_changed_ || exit_key_pressed_ != 0 || (reminders_ && !shown)) {
            return false;
        }
        reminders_ = !reminders_;
        if (!reminders_changed_(reminders_)) {
            toast_->show("Couldn't save that.\nIt only counts until you leave.", view::widgets::ToastTone::Error, 4000);
        } else if (reminders_) {
            toast_->show("Reminders about new versions are on");
        } else {
            toast_->show_highlighted("No more reminders. ", "R", " turns them back on.", view::widgets::ToastTone::Default,
                                     4000);
        }
        return true;
    }

    bool handle_key(uint32_t key, bool long_pressed) {
        const bool reminder_shown = reminding_ && toast_->visible();
        if (reminding_ && !long_pressed) {
            reminding_ = false;
            toast_->hide();
        }
        if ((key == 'r' || key == 'R') && !long_pressed && !help_popup_->visible() && switch_reminders(reminder_shown)) {
            return true;
        }
        if (key == platform::kKeyPrintScreen) {
            if (!long_pressed) {
                const auto result = platform::screenshot::capture_active_screen();
                if (result.success) {
                    LOG_INFO("screenshot saved: {}", result.path);
                    toast_->show_highlighted("Saved to ",
                                             result.path,
                                             "",
                                             view::widgets::ToastTone::Success,
                                             5200,
                                             true);
                }
                else {
                    LOG_WARN("screenshot failed: {}", result.error);
                    toast_->show("Screenshot failed: " + result.error,
                                 view::widgets::ToastTone::Error,
                                 3200);
                }
            }
            return true;
        }

        if (key == platform::kKeyHelp) {
            if (!long_pressed) {
                toast_->hide();
                if (help_popup_->visible()) {
                    help_popup_->hide();
                }
                else {
                    help_popup_->show(view_model_.current_page(), reminders_ ? "" : "R  Turn update reminders on");
                }
            }
            return true;
        }

        if (help_popup_->visible()) {
            if (key == LV_KEY_ESC && !long_pressed) {
                help_popup_->hide();
            }
            return true;
        }

        const bool is_escape = key == LV_KEY_ESC;
        if (!is_escape) {
            return screens_.dispatch_key(key, long_pressed);
        }
        // A short Esc first goes to the page (it closes the camera's settings sheet).
        if (!long_pressed && exit_key_pressed_ == 0 && screens_.dispatch_key(key, false)) {
            return true;
        }

        if (long_pressed) {
            if (exit_key_pressed_ == key && exit_armed_) {
                toast_->hide();
                view_model_.request_quit();
            }
        }
        else {
            exit_key_pressed_ = key;
            exit_armed_ = view_model_.current_page() == model::AppPage::Camera;
            if (exit_armed_) {
                toast_->show_persistent_highlighted("Hold ",
                                                    "ESC",
                                                    " to exit",
                                                    view::widgets::ToastTone::Warning);
            }
        }
        return true;
    }

    void handle_release(uint32_t key) {
        if (key != exit_key_pressed_) {
            screens_.dispatch_key_release(key);
            return;
        }

        if (exit_armed_) {
            toast_->hide();
        } else if (key == LV_KEY_ESC &&
                   view_model_.current_page() == model::AppPage::Gallery) {
            view_model_.show_camera_page();
        }
        exit_key_pressed_ = 0;
        exit_armed_ = false;
    }

    static bool global_key_listener(uint32_t key,
                                    const char*,
                                    bool long_pressed,
                                    void* user_data) {
        auto* controller = static_cast<ShortcutController*>(user_data);
        return controller && controller->handle_key(key, long_pressed);
    }

    static void key_release_listener(uint32_t key, const char*, void* user_data) {
        auto* controller = static_cast<ShortcutController*>(user_data);
        if (controller) {
            controller->handle_release(key);
        }
    }

    viewmodel::BaseViewModel& view_model_;
    ScreenManager& screens_;
    std::unique_ptr<view::widgets::Toast> toast_;
    std::unique_ptr<view::widgets::HelpPopup> help_popup_;
    uint32_t exit_key_pressed_{0};
    bool exit_armed_{false};
    bool reminding_{false};
    bool reminders_{true};
    std::function<bool(bool on)> reminders_changed_;
};

#if !USE_DESKTOP
// LVGL's fbdev driver installs a tick source but no delay callback, and lv_delay_ms() without
// one busy-waits: the main loop's 5 ms "sleep" kept a whole A53 core at 100%.
void sleep_ms(uint32_t ms) {
    usleep(static_cast<useconds_t>(ms) * 1000);
}

// The CP0 LCD is a DRM SPI panel; /dev/fb0 is the kernel's fbdev emulation,
// which sends mmap writes to the panel from a deferred-I/O timer (every 50 ms).
// That capped the viewfinder at ~12-15 fps on the glass and delayed every key
// by up to 50 ms. fsync() on the fbdev runs the flush at once, so a frame that
// changed a large part of the screen (a viewfinder frame, a page switch) goes
// out immediately; small updates keep the batched pace. PHIMTHO_FB_SYNC=0
// turns it off.
int g_frame_push_fd = -1;
uint32_t g_frame_pixels = 0;
uint32_t g_frame_push_min_pixels = 0;

void frame_push_cb(lv_event_t* event) {
    if (lv_event_get_code(event) == LV_EVENT_FLUSH_START) {
        if (const auto* area = static_cast<const lv_area_t*>(lv_event_get_param(event))) {
            g_frame_pixels += static_cast<uint32_t>(lv_area_get_size(area));
        }
        return;
    }
    if (g_frame_pixels > 0 && g_frame_pixels >= g_frame_push_min_pixels) {
        fsync(g_frame_push_fd);
    }
    g_frame_pixels = 0;
}

[[maybe_unused]] void enable_frame_push(lv_display_t* display, const char* framebuffer) {
    const char* enabled = std::getenv("PHIMTHO_FB_SYNC");
    if (enabled && std::strcmp(enabled, "0") == 0) {
        return;
    }
    g_frame_push_fd = open(framebuffer, O_RDWR | O_CLOEXEC);
    if (g_frame_push_fd < 0) {
        return;
    }
    const uint32_t screen = static_cast<uint32_t>(lv_display_get_horizontal_resolution(display)) *
                            static_cast<uint32_t>(lv_display_get_vertical_resolution(display));
    g_frame_push_min_pixels = screen * 12U / 100U;
    lv_display_add_event_cb(display, frame_push_cb, LV_EVENT_FLUSH_START, nullptr);
    lv_display_add_event_cb(display, frame_push_cb, LV_EVENT_REFR_READY, nullptr);
}

// Which framebuffer the LCD is: with a monitor plugged in at boot, /dev/fb0 can be the monitor.
// The launcher passes its own choice on; the image's udev rule and /proc/fb know it too.
[[maybe_unused]] std::string lcd_framebuffer() {
    if (const char* chosen = std::getenv("LV_LINUX_FBDEV_DEVICE"); chosen && *chosen) {
        return chosen;
    }
    if (access("/dev/fb_lcd", F_OK) == 0) {
        return "/dev/fb_lcd";
    }
    std::ifstream list("/proc/fb");  // "1 fb_st7789v"
    std::string line;
    while (std::getline(list, line)) {
        if (line.find("st7789") != std::string::npos) {
            return "/dev/fb" + std::to_string(std::atoi(line.c_str()));
        }
    }
    return APP_FRAMEBUFFER_DEVICE;
}

lv_display_t* init_device_display() {
    lv_delay_set_cb(sleep_ms);
#if APP_USE_DRM
    auto* display = lv_linux_drm_create();
    if (!display) {
        return nullptr;
    }

    if (lv_linux_drm_set_file(display, APP_DRM_DEVICE, APP_DRM_CONNECTOR_ID) != LV_RESULT_OK) {
        lv_display_delete(display);
        return nullptr;
    }

    platform::init_key_input(display);
    return display;
#else
    auto* display = lv_linux_fbdev_create();
    if (!display) {
        return nullptr;
    }

    const std::string framebuffer = lcd_framebuffer();
    LOG_INFO("screen: {}", framebuffer);
    if (lv_linux_fbdev_set_file(display, framebuffer.c_str()) != LV_RESULT_OK) {
        lv_display_delete(display);
        return nullptr;
    }

    enable_frame_push(display, framebuffer.c_str());
    platform::init_key_input(display);
    return display;
#endif
}
#endif

} // namespace

int Application::run() {
    logger::Logger::init();
    logger::Logger::set_tag("phimtho");

    lv_init();

    AssetManager assets;
    for (const auto& root : assets.roots()) {
        LOG_INFO("asset root: {}", root.string());
    }

    viewmodel::BaseViewModel view_model;
    const std::string user_config_path = writable_config_path();
    // The user's file goes on top of the packaged one, so it only needs the lines they change.
    ApplicationConfig config;
    for (const auto& path : {std::string(APP_CONFIG_FILE), user_config_path}) {
        std::error_code filesystem_error;
        std::string config_error;
        if (!std::filesystem::is_regular_file(path, filesystem_error)) continue;
        if (load_application_config(path, config, config_error)) {
            LOG_INFO("loaded config: {}", path);
        } else {
            LOG_WARN("failed to load config {}: {}", path, config_error);
        }
        if (path == user_config_path) break;  // the same file in the simulator
    }
    view_model.set_dark_mode(config.dark_mode);

#if USE_DESKTOP
    DesktopSimulatorFrame simulator_frame(assets);
    auto* display = simulator_frame.display();
#else
    auto* display = init_device_display();
#endif
    if (!display) {
        LOG_ERROR("failed to initialize display");
        return 1;
    }

    auto* standard_font = assets.load_standard_font(14);
    view::apply_lvgl_theme(display,
                           view_model.is_dark_mode(),
                           standard_font ? standard_font : LV_FONT_DEFAULT);

#if USE_DESKTOP
    simulator_frame.bind_dark_mode(view_model.dark_mode_subject());
#endif

    // Looks live next to the other assets (<root>/luts/<id>.png), but a file of the same name in
    // ~/.config/phimtho/luts wins, so your own looks survive updates. The watermark uses the
    // system's Noto Sans CJK on the device and a system face in the simulator.
    std::vector<std::filesystem::path> lut_dirs{std::filesystem::path(user_config_path).parent_path() / "luts"};
    for (const auto& root : assets.roots()) {
        lut_dirs.push_back(root / "luts");
    }
#if USE_DESKTOP
    photo::set_watermark_fonts({"/System/Library/Fonts/Helvetica.ttc", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"},
                               {"/System/Library/Fonts/HelveticaNeue.ttc", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"});
#else
    photo::set_watermark_fonts({"/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
                                "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"},
                               {"/usr/share/fonts/opentype/noto/NotoSansCJK-Medium.ttc",
                                "/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc",
                                "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"});
#endif
    const std::string settings_path =
        (std::filesystem::path(user_config_path).parent_path() / "camera.state").string();
    capture::CameraController camera(lut_dirs, settings_path);

    ScreenManager screen_manager(view_model, assets, camera);
    screen_manager.start();
    ShortcutController shortcuts(view_model, assets, screen_manager);

    StoreUpdate store_update({"Phim Thô", "phimtho", APP_VERSION,
                              (std::filesystem::path(user_config_path).parent_path() / "update.state").string(),
                              [&](const std::string& text) { return !camera.busy() && shortcuts.remind(text); }});
    if (config.update_check) {
        store_update.start();
    }
    shortcuts.set_reminders(config.update_check, [&](bool on) {
        if (on) {
            store_update.start();
        }
        return save_option(user_config_path, "update_check", on);
    });

    DarkModePersistence dark_mode_persistence{user_config_path, view_model.is_dark_mode()};
    auto* dark_mode_observer = lv_subject_add_observer(view_model.dark_mode_subject(),
                                                        persist_dark_mode_observer,
                                                        &dark_mode_persistence);

    bool running = true;
    auto* quit_observer = lv_subject_add_observer(view_model.quit_requested_subject(),
                                                  quit_requested_observer,
                                                  &running);

    install_stop_signals();
    LOG_INFO("LVGL app started at {}x{}", lv_display_get_horizontal_resolution(display),
             lv_display_get_vertical_resolution(display));
    while (running && !g_stop_signal
#if USE_DESKTOP
           && simulator_frame.process_events()
#endif
    ) {
        screen_manager.tick();
        // Sleep until LVGL's next timer is due (refresh 16 ms, input read 30 ms) instead of
        // waking every 5 ms: ~60 wakeups/s instead of ~200 on a battery device.
        const uint32_t next = lv_timer_handler();
        lv_delay_ms(next == LV_NO_TIMER_READY ? 16 : LV_CLAMP(1, next, 16));
    }

    if (g_stop_signal) {
        LOG_INFO("signal {} received, quitting", static_cast<int>(g_stop_signal));
    }
    if (quit_observer) {
        lv_observer_remove(quit_observer);
    }
    if (dark_mode_observer) {
        lv_observer_remove(dark_mode_observer);
    }

    return 0;
}

} // namespace app
