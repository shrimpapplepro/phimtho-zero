#include "camera_controller.h"

#include "night_merge.h"

#include "services/camera_backend_utils.h"
#include "services/still_hook.h"
#include "utils/logger.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace capture {
namespace fs = std::filesystem;
using service::camera_backend::kPreviewHeight;
using service::camera_backend::kPreviewWidth;

namespace {

constexpr int kEvMinThirds = -6;
constexpr int kEvMaxThirds = 6;

// The live view brings 20 to 30 frames a second. After this long without one the camera is started
// again, then after twice as long, and so on up to the second value.
constexpr uint32_t kPatienceMs = 3000;
constexpr uint32_t kMaxPatienceMs = 24000;

std::string home_dir() {
    const char* home = std::getenv("HOME");
    return (home && home[0]) ? home : "/tmp";
}

#if USE_DESKTOP
std::vector<uint16_t> to_rgb565(const photo::RgbImage& img) {
    std::vector<uint16_t> out(static_cast<size_t>(img.width) * img.height);
    for (int y = 0; y < img.height; ++y) {
        const uint8_t* p = img.row(y);
        for (int x = 0; x < img.width; ++x, p += 3) {
            out[static_cast<size_t>(y) * img.width + x] =
                static_cast<uint16_t>(((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3));
        }
    }
    return out;
}
#endif

} // namespace

CameraController::CameraController(std::vector<fs::path> lut_dirs, std::string settings_path)
    : looks_(std::move(lut_dirs)), settings_path_(std::move(settings_path)) {
    load_settings();
    service::camera_backend::set_exposure_value(static_cast<float>(ev_thirds_) / 3.0f);
    service::camera_backend::set_night_mode(night_);
    rebuild_preview_table();

    // The CP0's IMU. Found by name: the IIO device numbers follow probe order.
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator("/sys/bus/iio/devices", ec)) {
        std::ifstream name(entry.path() / "name");
        std::string n;
        if (std::getline(name, n) && n == "bmi270") {
            accel_dir_ = entry.path().string();
            LOG_INFO("orientation from {}", accel_dir_);
            break;
        }
    }
    read_orientation();
    service::camera_backend::set_still_processor(
        [this](const service::camera_backend::StillFrame& frame) { return develop(frame); });

#if USE_DESKTOP
    // The simulator has no camera: a real IMX219 photo stands in for it when one is around.
    std::vector<std::string> candidates;
    if (const char* env = std::getenv("PHIMTHO_SAMPLE")) candidates.emplace_back(env);
    candidates.emplace_back("dev/sample.jpg");
    candidates.emplace_back("../../../dev/sample.jpg");
    for (const auto& path : candidates) {
        if (photo::decode_jpeg(path, sample_)) {
            photo::RgbImage small;
            photo::resize_box(sample_, small, kPreviewWidth, kPreviewHeight);
            sample_preview_ = to_rgb565(small);
            LOG_INFO("simulator sample photo: {} ({}x{})", path, sample_.width, sample_.height);
            break;
        }
    }
#endif
}

CameraController::~CameraController() {
    stop();
    service::camera_backend::set_still_processor(nullptr);
#if USE_DESKTOP
    if (sim_worker_.joinable()) sim_worker_.join();
#endif
}

void CameraController::start() {
#if USE_DESKTOP
    if (!sample_preview_.empty()) {
        sim_started_ = true;
        return;
    }
#endif
    started_ = true;
    stalled_ = false;
    quiet_ms_ = 0;
    patience_ms_ = kPatienceMs;
    camera_.start();
}

void CameraController::stop() {
#if USE_DESKTOP
    sim_started_ = false;
#endif
    started_ = false;
    camera_.stop();
    if (save_in_ms_) save_settings();
}

void CameraController::update(uint32_t delta_ms) {
    since_orientation_ms_ += delta_ms;
    if (since_orientation_ms_ >= 200) {  // three sysfs reads, five times a second
        since_orientation_ms_ = 0;
        read_orientation();
    }
    if (save_in_ms_) {
        save_in_ms_ -= std::min(save_in_ms_, delta_ms);
        if (!save_in_ms_) save_settings();
    }
#if USE_DESKTOP
    if (sim_started_) return;
#endif
    camera_.update(delta_ms);
    watch(delta_ms);
}

// The live view can stop without an error: when the sensor goes quiet libcamera cancels every
// request and waits for the camera to be started again. It can also fail to start because another
// program still has the camera, or not come back after a photo. All of that looks the same from
// here, no frames, and has the same cure.
void CameraController::watch(uint32_t delta_ms) {
    if (!started_ || developing_.load()) {
        quiet_ms_ = 0;
        return;
    }
    quiet_ms_ += std::min<uint32_t>(delta_ms, 100);  // time this thread spent elsewhere does not count
    if (quiet_ms_ < patience_ms_) return;
    LOG_WARN("no live view for {} ms ({}), starting the camera again", quiet_ms_, camera_.status_message());
    camera_.stop();
    camera_.start();
    stalled_ = true;
    quiet_ms_ = 0;
    patience_ms_ = std::min(patience_ms_ * 2, kMaxPatienceMs);
}

void CameraController::read_orientation() {
    // Desktop/testing: PHIMTHO_ORIENTATION=0|90|180|270 (degrees the image is turned
    // counter-clockwise to stand upright).
    if (const char* env = std::getenv("PHIMTHO_ORIENTATION")) {
        const int deg = std::atoi(env);
        orientation_ = deg == 90 ? photo::Rotation::Ccw90 : deg == 180 ? photo::Rotation::Half
                     : deg == 270 ? photo::Rotation::Cw90 : photo::Rotation::None;
        return;
    }
    if (accel_dir_.empty()) return;
    auto axis = [&](const char* file, long& value) {
        std::ifstream in(accel_dir_ + "/" + file);
        return static_cast<bool>(in >> value);
    };
    long x = 0, y = 0, z = 0;
    if (!axis("in_accel_x_raw", x) || !axis("in_accel_y_raw", y) || !axis("in_accel_z_raw", z)) return;
    // Calibrated on a CardputerZero, 2026-11-20 (screen facing you, held upright):
    //   landscape (keyboard down): x = -1 g    upside down:          x = +1 g
    //   left edge down:            y = +1 g    right edge down:      y = -1 g
    // Only a clear tilt changes it: one in-plane axis carries most of gravity and clearly more
    // than the other, so lying flat or being turned through 45 degrees keeps the last value.
    const double ax = std::abs(static_cast<double>(x)), ay = std::abs(static_cast<double>(y));
    const double g = std::sqrt(static_cast<double>(x) * x + static_cast<double>(y) * y + static_cast<double>(z) * z);
    if (g <= 0) return;
    if (ax > 0.6 * g && ax > 1.5 * ay) {
        orientation_ = x < 0 ? photo::Rotation::None : photo::Rotation::Half;
    } else if (ay > 0.6 * g && ay > 1.5 * ax) {
        orientation_ = y > 0 ? photo::Rotation::Ccw90 : photo::Rotation::Cw90;
    }
}

bool CameraController::ready() const {
#if USE_DESKTOP
    if (sim_started_) return true;
#endif
    return camera_.is_ready();
}

std::string CameraController::status() const {
#if USE_DESKTOP
    if (sim_started_) return "Simulator (sample photo)";
#endif
    return camera_.status_message();
}

bool CameraController::consume_preview(std::vector<uint16_t>& pixels, int& width, int& height) {
    const std::vector<uint16_t>* src = nullptr;
    service::CameraFrame frame;
#if USE_DESKTOP
    if (sim_started_) {
        src = &sample_preview_;
        width = kPreviewWidth;
        height = kPreviewHeight;
    }
#endif
    if (!src) {
        if (!camera_.consume_frame(frame) || !frame.valid()) return false;
        stalled_ = false;
        quiet_ms_ = 0;
        patience_ms_ = kPatienceMs;
        src = frame.rgb565.get();
        width = frame.width;
        height = frame.height;
    }
    const size_t count = static_cast<size_t>(width) * height;
    pixels.resize(count);
    if (night_) {
        update_lift(src->data(), count);
        const uint16_t* in = src->data();
        for (size_t i = 0; i < count; ++i) {
            const uint16_t p = in[i];
            const uint16_t q = static_cast<uint16_t>((lift5_[p >> 11] << 11) | (lift6_[(p >> 5) & 63] << 5) | lift5_[p & 31]);
            pixels[i] = preview_identity_ ? q : preview_table_[q];
        }
    } else if (preview_identity_) {
        std::copy_n(src->data(), count, pixels.data());
    } else {
        const uint16_t* in = src->data();
        const uint16_t* table = preview_table_.data();
        for (size_t i = 0; i < count; ++i) pixels[i] = table[in[i]];
    }
    return true;
}

void CameraController::update_lift(const uint16_t* pixels, size_t count) {
    float sum = 0;
    int n = 0;
    float linear[64];
    for (int i = 0; i < 64; ++i) linear[i] = photo::srgb_to_linear(i / 63.0f);
    for (size_t i = 0; i < count; i += 37, ++n) {
        const uint16_t p = pixels[i];
        sum += 0.2126f * linear[(p >> 11) * 2] + 0.7152f * linear[(p >> 5) & 63] + 0.0722f * linear[(p & 31) * 2];
    }
    const float wanted = photo::night_lift_stops(n ? sum / n : 0, static_cast<float>(ev_thirds_) / 3.0f);
    lift_ += (wanted - lift_) * 0.3f;  // eased, so it does not flicker
    if (std::abs(lift_ - table_lift_) < 0.04f) return;
    table_lift_ = lift_;
    for (int i = 0; i < 32; ++i) lift5_[i] = static_cast<uint8_t>(std::lround(31 * photo::night_lift(i / 31.0f, lift_)));
    for (int i = 0; i < 64; ++i) lift6_[i] = static_cast<uint8_t>(std::lround(63 * photo::night_lift(i / 63.0f, lift_)));
}

void CameraController::step_look(int delta) {
    const int n = static_cast<int>(looks_.count());
    if (n == 0) return;
    look_ = static_cast<size_t>(((static_cast<int>(look_) + delta) % n + n) % n);
    rebuild_preview_table();
    settings_changed();
}

int CameraController::strength() const {
    const auto it = strengths_.find(look().id);
    return it == strengths_.end() ? 100 : it->second;
}

void CameraController::step_strength(int delta) {
    const int next = std::clamp(strength() + delta * 10, 0, 100);
    if (next == strength()) return;
    strengths_[look().id] = next;
    rebuild_preview_table();
    settings_changed();
}

void CameraController::step_watermark(int delta) {
    const int n = static_cast<int>(photo::WatermarkStyle::Count);
    watermark_ = static_cast<photo::WatermarkStyle>(((static_cast<int>(watermark_) + delta) % n + n) % n);
    settings_changed();
}

void CameraController::step_ev(int delta) {
    ev_thirds_ = std::clamp(ev_thirds_ + delta, kEvMinThirds, kEvMaxThirds);
    service::camera_backend::set_exposure_value(static_cast<float>(ev_thirds_) / 3.0f);
    settings_changed();
}

void CameraController::reset_ev() { step_ev(-ev_thirds_); }

void CameraController::toggle_night() {
    night_ = !night_;
    service::camera_backend::set_night_mode(night_);
    settings_changed();
}

void CameraController::rebuild_preview_table() {
    look_lut_ = strength() > 0 ? looks_.lut(look_) : nullptr;
    if (look_lut_ && strength() < 100) {
        look_lut_ = std::make_shared<photo::Lut>(photo::blend_lut(*look_lut_, static_cast<float>(strength()) / 100.0f));
    }
    preview_identity_ = !look_lut_;
    if (look_lut_) photo::build_rgb565_table(*look_lut_, preview_table_);
}

std::string CameraController::photo_dir() const { return home_dir() + "/Pictures/DCIM/PhimTho"; }

bool CameraController::storage_full() const {
    std::error_code ec;
    const auto space = fs::space(photo_dir(), ec);
    return !ec && space.available < 12 * 1024 * 1024;  // a photo is 2 to 8 MB
}

bool CameraController::shutter() {
    if (!ready() || developing_.load()) return false;
    {
        std::lock_guard<std::mutex> lock(recipe_mutex_);
        pending_recipe_ = photo::Recipe{};
        pending_recipe_.lut = look_lut_;
        pending_recipe_.strength = strength();
        pending_recipe_.look_name = strength() > 0 ? look().name : "Original";
        pending_recipe_.watermark = watermark_;
        read_orientation();  // how it is held now, not up to 200 ms ago
        pending_recipe_.rotation = orientation_;
        developed_path_.clear();
    }
    develop_result_ = 0;
    developing_ = true;
    service::camera_backend::consume_still_exposed();  // drop a stale signal
    reported_developing_ = false;

#if USE_DESKTOP
    if (sim_started_) {
        if (sim_worker_.joinable()) sim_worker_.join();
        service::camera_backend::mark_still_exposed();  // the sample is "captured" at once
        sim_worker_ = std::thread([this] {
            auto meta = service::camera_backend::make_default_exif_metadata(sample_.width, sample_.height);
            meta.f_number_x100 = 200;
            meta.focal_length_mm_x100 = 285;
            meta.exposure_time_us = 8333;
            meta.iso_speed = 200;
            photo::Recipe recipe;
            {
                std::lock_guard<std::mutex> lock(recipe_mutex_);
                recipe = pending_recipe_;
            }
            const std::string path = service::camera_backend::make_photo_path();
            std::string error;
            const bool ok = photo::develop_rgb(sample_, recipe, meta, path, &error);
            if (!ok) LOG_ERROR("develop failed: {}", error);
            {
                std::lock_guard<std::mutex> lock(recipe_mutex_);
                developed_path_ = path;
            }
            develop_result_ = ok ? 1 : -1;
        });
        return true;
    }
#endif
    if (!camera_.request_capture()) {
        developing_ = false;
        return false;
    }
    return true;
}

bool CameraController::develop(const service::camera_backend::StillFrame& frame) {
    photo::Recipe recipe;
    {
        std::lock_guard<std::mutex> lock(recipe_mutex_);
        recipe = pending_recipe_;
    }
    std::string error;
    const uint8_t* yuv = frame.yuv420;
    auto metadata = frame.metadata;
    std::vector<uint8_t> merged;
    if (frame.burst) {
        photo::NightStats stats;
        merged = photo::merge_night(*frame.burst, frame.width, frame.height, frame.stride,
                                    service::camera_backend::exposure_value(), &stats);
        if (merged.empty()) {
            LOG_WARN("night merge failed; developing the first frame alone");
        } else {
            LOG_INFO("night merge: {} frames, reference {}, shift up to {:.0f} px, {:.2f} used per pixel, lift {:.2f} stops, {} ms",
                     frame.burst->size(), stats.reference, stats.max_shift, stats.used,
                     stats.lift, stats.ms);
            yuv = merged.data();
            metadata.user_comment = "night=" + std::to_string(frame.burst->size()) +
                                    (metadata.user_comment.empty() ? "" : "\n" + metadata.user_comment);
        }
    }
    const bool ok = photo::develop_yuv420(yuv, frame.width, frame.height, frame.stride, recipe, metadata,
                                          frame.path, &error);
    if (!ok) LOG_ERROR("develop failed: {}", error);
    {
        std::lock_guard<std::mutex> lock(recipe_mutex_);
        developed_path_ = frame.path;
    }
    develop_result_ = ok ? 1 : -1;
    return ok;
}

bool CameraController::consume_exposed() { return service::camera_backend::consume_still_exposed(); }

ShotEvent CameraController::consume_shot() {
    ShotEvent event;
    if (!developing_.load()) return event;

#if USE_DESKTOP
    const bool simulated = sim_started_;
#else
    const bool simulated = false;
#endif
    int result = 0;
    if (simulated) {
        result = develop_result_.load();
    } else {
        // The backend's own state also covers failures before our develop step ran
        // (a still that never arrived, a mode switch that failed).
        const auto capture = camera_.consume_capture_result();
        if (capture.state == service::CaptureState::Saved) result = 1;
        if (capture.state == service::CaptureState::Failed) result = -1;
    }

    if (result == 0) {
        if (!reported_developing_) {
            reported_developing_ = true;
            event.state = ShotState::Developing;
        }
        return event;
    }
    developing_ = false;
    event.state = result > 0 ? ShotState::Saved : ShotState::Failed;
    std::lock_guard<std::mutex> lock(recipe_mutex_);
    event.path = developed_path_;
    return event;
}

void CameraController::load_settings() {
    std::ifstream in(settings_path_);
    std::string line;
    while (std::getline(in, line)) {
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
        if (key == "look") {
            look_ = looks_.index_of(value);
        } else if (key.rfind("mix.", 0) == 0) {
            strengths_[key.substr(4)] = std::clamp(std::atoi(value.c_str()), 0, 100) / 10 * 10;
        } else if (key == "frame") {
            watermark_ = photo::watermark_from_id(value);
        } else if (key == "ev") {
            ev_thirds_ = std::clamp(std::atoi(value.c_str()), kEvMinThirds, kEvMaxThirds);
        } else if (key == "night") {
            night_ = value == "1";
        }
    }
}

void CameraController::save_settings() {
    save_in_ms_ = 0;
    std::error_code ec;
    fs::create_directories(fs::path(settings_path_).parent_path(), ec);
    const std::string temp = settings_path_ + ".tmp";
    bool written = false;
    {
        std::ofstream out(temp, std::ios::trunc);
        out << "look=" << looks_.info(look_).id << "\n"
            << "frame=" << photo::watermark_id(watermark_) << "\n"
            << "ev=" << ev_thirds_ << "\n"
            << "night=" << (night_ ? 1 : 0) << "\n";
        for (const auto& [id, percent] : strengths_) {
            if (percent != 100) out << "mix." << id << "=" << percent << "\n";
        }
        out.close();
        written = !out.fail();
    }
    if (written) fs::rename(temp, settings_path_, ec);
    if (!written || ec) {  // a full disk, say: the old settings stay
        LOG_WARN("could not save {}", settings_path_);
        fs::remove(temp, ec);
    }
}

} // namespace capture
