#pragma once

#include "looks.h"
#include "pipeline.h"
#include "watermark.h"

#include "services/camera_service.h"
#include "services/still_hook.h"

#include <atomic>
#include <filesystem>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace capture {

enum class ShotState { None, Developing, Saved, Failed };

struct ShotEvent {
    ShotState state{ShotState::None};
    std::string path;
};

/// The camera as the UI sees it: a viewfinder already showing the chosen look, a shutter
/// that develops through that look and frame, and the settings that persist between runs.
class CameraController {
public:
    CameraController(std::vector<std::filesystem::path> lut_dirs, std::string settings_path);
    ~CameraController();

    CameraController(const CameraController&) = delete;
    CameraController& operator=(const CameraController&) = delete;

    void start();
    void stop();
    /// Pumps the camera; call from the UI thread.
    void update(uint32_t delta_ms);

    bool ready() const;
    std::string status() const;
    /// No picture is coming and the camera is being started again (see watch()).
    bool stalled() const { return stalled_; }

    /// The newest viewfinder frame with the look applied (RGB565), if there is one.
    bool consume_preview(std::vector<uint16_t>& pixels, int& width, int& height);

    // Look
    size_t look_count() const { return looks_.count(); }
    size_t look_index() const { return look_; }
    const photo::LookInfo& look() const { return looks_.info(look_); }
    void step_look(int delta);

    // How much of the current look is used, in percent (0..100, steps of 10); each look keeps its own
    int strength() const;
    void step_strength(int delta);

    // Frame
    photo::WatermarkStyle watermark() const { return watermark_; }
    void step_watermark(int delta);

    // Exposure compensation, in 1/3 EV steps (-6..+6 = -2..+2 EV)
    int ev_thirds() const { return ev_thirds_; }
    void step_ev(int delta);
    void reset_ev();

    /// Night mode: a burst of binned frames, aligned and averaged into a 1640x1232 photo.
    bool night() const { return night_; }
    void toggle_night();

    /// How the camera is held, from the accelerometer (BMI270 over IIO); the photo is turned
    /// upright by this. Lying flat or in between keeps the last clear reading.
    photo::Rotation orientation() const { return orientation_; }

    /// Starts a capture with the current look and frame. False when busy or not ready.
    bool shutter();
    bool busy() const { return developing_.load(); }
    ShotEvent consume_shot();
    /// True once per shot, when the frame has been captured (the camera may move again).
    bool consume_exposed();
    std::string photo_dir() const;
    bool storage_full() const;

private:
    void rebuild_preview_table();
    void update_lift(const uint16_t* pixels, size_t count);
    void read_orientation();
    void load_settings();
    void settings_changed() { save_in_ms_ = 1000; }
    void save_settings();
    void watch(uint32_t delta_ms);
    bool develop(const service::camera_backend::StillFrame& frame);

    photo::LookLibrary looks_;
    std::string settings_path_;
    uint32_t save_in_ms_{0};  // 0: nothing to save
    service::CameraService camera_;
    bool started_{false};
    bool stalled_{false};
    uint32_t quiet_ms_{0};  // since the last live-view frame
    uint32_t patience_ms_{0};

    size_t look_{0};
    std::map<std::string, int> strengths_;  // by look id; a look that is not here is at 100
    std::shared_ptr<const photo::Lut> look_lut_;  // the look at that strength, null = no change
    photo::WatermarkStyle watermark_{photo::WatermarkStyle::LightBar};
    int ev_thirds_{0};
    bool night_{false};
    // Night's brightening as the viewfinder shows it, per 5- and 6-bit channel.
    float lift_{0};
    float table_lift_{-1};
    uint8_t lift5_[32]{};
    uint8_t lift6_[64]{};
    photo::Rotation orientation_{photo::Rotation::None};
    std::string accel_dir_;  // /sys/bus/iio/devices/iio:deviceN of the bmi270, empty if none
    uint32_t since_orientation_ms_{1000};
    std::vector<uint16_t> preview_table_;
    bool preview_identity_{true};

    // The recipe of the shot in flight, read by the backend's encode thread.
    std::mutex recipe_mutex_;
    photo::Recipe pending_recipe_;
    std::atomic<bool> developing_{false};
    std::atomic<int> develop_result_{0};  // 0 none, 1 saved, -1 failed
    std::string developed_path_;          // guarded by recipe_mutex_

#if USE_DESKTOP
    photo::RgbImage sample_;
    std::vector<uint16_t> sample_preview_;
    std::thread sim_worker_;
    bool sim_started_{false};
#endif
    bool reported_developing_{false};
};

} // namespace capture
