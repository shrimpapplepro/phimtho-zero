#include "gallery_screen.h"

#include "asset_manager.h"
#include "device_status.h"
#include "logger.h"
#include "pipeline.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>

namespace screen {
namespace fs = std::filesystem;
namespace {

constexpr int kScreenW = 320;
constexpr int kScreenH = 170;
constexpr int kViewW = 226;  // same split as the camera
constexpr int kPanelW = kScreenW - kViewW;
constexpr int kPad = 8;

const lv_color_t kAccent = lv_color_hex(0xE8A33D);
const lv_color_t kText = lv_color_hex(0xF2F2F4);
const lv_color_t kMuted = lv_color_hex(0x8C8C94);
const lv_color_t kPanel = lv_color_hex(0x0E0E10);

const lv_font_t* font_or(const lv_font_t* f, const lv_font_t* fallback) { return f ? f : fallback; }

/// "2026:11:20 11:29:23" -> "20 Nov  11:29"
std::string short_date(const std::string& exif) {
    static const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                   "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    if (exif.size() < 16) return {};
    const int month = std::atoi(exif.substr(5, 2).c_str());
    if (month < 1 || month > 12) return {};
    return std::to_string(std::atoi(exif.substr(8, 2).c_str())) + " " + months[month - 1] + "  " + exif.substr(11, 5);
}

} // namespace

GalleryScreen::GalleryScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets,
                             capture::CameraController& camera)
    : BaseScreen(view_model, assets), camera_(camera) {
    init();
}

lv_obj_t* GalleryScreen::make_label(lv_obj_t* parent, const lv_font_t* font, lv_color_t color, int x, int y) {
    auto* label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    lv_label_set_text(label, "");
    lv_obj_set_pos(label, x, y);
    return label;
}

void GalleryScreen::build_content(lv_obj_t* root) {
    auto& a = assets();
    const lv_font_t* f10 = font_or(a.load_standard_font(10, app::StandardFontWeight::Regular), &lv_font_montserrat_10);
    const lv_font_t* f10b = font_or(a.load_standard_font(10), &lv_font_montserrat_10);
    const lv_font_t* f12 = font_or(a.load_standard_font(12, app::StandardFontWeight::Regular), &lv_font_montserrat_12);
    const lv_font_t* f13b = font_or(a.load_standard_font(13), &lv_font_montserrat_14);
    const lv_font_t* f14 = font_or(a.load_standard_font(14), &lv_font_montserrat_14);

    image_ = lv_image_create(root);
    lv_obj_set_pos(image_, 0, 0);
    lv_obj_set_size(image_, kViewW, kScreenH);
    lv_image_set_inner_align(image_, LV_IMAGE_ALIGN_CENTER);

    empty_ = make_label(root, f12, kMuted, 0, 0);
    lv_obj_set_width(empty_, kViewW);
    lv_obj_set_style_text_align(empty_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(empty_, "No photos yet");
    lv_obj_align(empty_, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_add_flag(empty_, LV_OBJ_FLAG_HIDDEN);

    confirm_ = lv_label_create(root);
    lv_obj_set_style_text_font(confirm_, f14, 0);
    lv_obj_set_style_text_color(confirm_, kText, 0);
    lv_obj_set_style_bg_color(confirm_, lv_color_hex(0xB3261E), 0);
    lv_obj_set_style_bg_opa(confirm_, LV_OPA_90, 0);
    lv_obj_set_style_radius(confirm_, 10, 0);
    lv_obj_set_style_pad_hor(confirm_, 10, 0);
    lv_obj_set_style_pad_ver(confirm_, 4, 0);
    lv_label_set_text(confirm_, "DEL again to delete");
    lv_obj_update_layout(confirm_);
    lv_obj_align(confirm_, LV_ALIGN_LEFT_MID, (kViewW - lv_obj_get_width(confirm_)) / 2, 0);
    lv_obj_add_flag(confirm_, LV_OBJ_FLAG_HIDDEN);

    // Details column
    auto* panel = lv_obj_create(root);
    lv_obj_remove_style_all(panel);
    lv_obj_set_pos(panel, kViewW, 0);
    lv_obj_set_size(panel, kPanelW, kScreenH);
    lv_obj_set_style_bg_color(panel, kPanel, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    clock_ = make_label(panel, f12, kMuted, kPad, 3);
    battery_ = make_label(panel, f12, kMuted, 0, 3);

    auto caption = [&](const char* text, int y) {
        auto* l = make_label(panel, f10, kAccent, kPad, y);
        lv_label_set_text(l, text);
        lv_obj_set_style_text_letter_space(l, 1, 0);
        return l;
    };
    caption("PHOTO", 22);
    counter_ = make_label(panel, f10, kMuted, 0, 22);  // right-aligned in show()
    const lv_font_t* f11b = font_or(a.load_standard_font(11), &lv_font_montserrat_12);
    name_ = make_label(panel, f11b, kText, kPad, 36);
    lv_obj_set_size(name_, kPanelW - kPad - 2, 18);
    lv_label_set_long_mode(name_, LV_LABEL_LONG_DOT);

    caption("LOOK", 56);
    look_ = make_label(panel, f13b, kText, kPad, 68);
    lv_obj_set_width(look_, kPanelW - kPad - 4);
    lv_label_set_long_mode(look_, LV_LABEL_LONG_WRAP);

    exposure_ = make_label(panel, f10, kMuted, kPad, 103);
    lv_obj_set_width(exposure_, kPanelW - kPad - 2);
    lv_label_set_long_mode(exposure_, LV_LABEL_LONG_WRAP);
    date_ = make_label(panel, f10, kMuted, kPad, 117);

    auto key = [&](const char* k, const char* action, int y) {
        lv_label_set_text(make_label(panel, f10b, kAccent, kPad, y), k);
        lv_label_set_text(make_label(panel, f10, kMuted, kPad + 26, y), action);
    };
    key("DEL", "delete", 143);
    key("TAB", "camera", 155);

    scan();
    show(0);
    refresh_clock();
}

void GalleryScreen::refresh_clock() {
    std::time_t now = std::time(nullptr);
    std::tm tm_now{};
    localtime_r(&now, &tm_now);
    char buf[16];
    std::strftime(buf, sizeof(buf), "%H:%M", &tm_now);
    lv_label_set_text(clock_, buf);
    const auto status = platform::read_device_status();
    if (status.battery_present && status.battery_percent >= 0) {
        std::snprintf(buf, sizeof(buf), "%s%d%%", status.battery_charging ? "+" : "",
                      static_cast<int>(status.battery_percent));
        lv_label_set_text(battery_, buf);
    } else {
        lv_label_set_text(battery_, "");
    }
    lv_obj_align(battery_, LV_ALIGN_TOP_RIGHT, -kPad + 2, 3);
}

void GalleryScreen::scan() {
    photos_.clear();
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(camera_.photo_dir(), ec)) {
        const auto& p = entry.path();
        if (entry.is_regular_file(ec) && p.extension() == ".jpg") photos_.push_back(p.string());
    }
    // Newest first. Names (20nov26_3.jpg) don't sort by time, so use the file times.
    std::vector<std::pair<fs::file_time_type, std::string>> dated;
    for (auto& p : photos_) dated.emplace_back(fs::last_write_time(p, ec), std::move(p));
    std::sort(dated.begin(), dated.end(), [](const auto& a, const auto& b) {
        return a.first != b.first ? a.first > b.first : a.second > b.second;
    });
    photos_.clear();
    for (auto& d : dated) photos_.push_back(std::move(d.second));
}

void GalleryScreen::show(size_t index) {
    if (photos_.empty()) {
        lv_obj_remove_flag(empty_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(image_, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(counter_, "0 / 0");
        lv_obj_align(counter_, LV_ALIGN_TOP_RIGHT, -kPad + 2, 22);
        lv_label_set_text(name_, "");
        lv_label_set_text(look_, "");
        lv_label_set_text(exposure_, "");
        lv_label_set_text(date_, "");
        return;
    }
    index_ = std::min(index, photos_.size() - 1);
    lv_obj_add_flag(empty_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(image_, LV_OBJ_FLAG_HIDDEN);

    const std::string& path = photos_[index_];
    lv_label_set_text_fmt(counter_, "%zu / %zu", index_ + 1, photos_.size());
    lv_obj_align(counter_, LV_ALIGN_TOP_RIGHT, -kPad + 2, 22);
    lv_label_set_text(name_, fs::path(path).stem().string().c_str());

    // Details from the photo's own Exif.
    photo::ExifMetadata meta;
    service::camera_backend::read_jpeg_exif_metadata(path, meta);
    const std::string look = photo::look_of(meta);
    lv_label_set_text(look_, look.empty() ? "-" : look.c_str());
    std::string exposure;
    if (meta.exposure_time_us && *meta.exposure_time_us > 0) {
        const double t = *meta.exposure_time_us / 1e6;
        char buf[24];
        if (t < 0.3) std::snprintf(buf, sizeof(buf), "1/%ds", static_cast<int>(std::lround(1.0 / t)));
        else std::snprintf(buf, sizeof(buf), "%.1fs", t);
        exposure = buf;
    }
    if (meta.iso_speed && *meta.iso_speed > 0) {
        exposure += (exposure.empty() ? "" : "  ") + std::string("ISO ") + std::to_string(*meta.iso_speed);
    }
    lv_label_set_text(exposure_, exposure.c_str());
    lv_label_set_text(date_, short_date(meta.date_time_original).c_str());

    photo::RgbImage decoded;
    if (!photo::decode_jpeg_scaled(path, kViewW, kScreenH, decoded) || !decoded.valid()) {
        lv_label_set_text(look_, "Cannot open");
        lv_obj_add_flag(image_, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    // Fit inside the left area, keep the aspect.
    int w = kViewW, h = decoded.height * kViewW / decoded.width;
    if (h > kScreenH) {
        h = kScreenH;
        w = decoded.width * kScreenH / decoded.height;
    }
    photo::RgbImage fitted;
    photo::resize_box(decoded, fitted, std::max(1, w), std::max(1, h));
    pixels_.resize(static_cast<size_t>(fitted.width) * fitted.height);
    for (int y = 0; y < fitted.height; ++y) {
        const uint8_t* p = fitted.row(y);
        for (int x = 0; x < fitted.width; ++x, p += 3) {
            pixels_[static_cast<size_t>(y) * fitted.width + x] =
                static_cast<uint16_t>(((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3));
        }
    }
    dsc_.header.magic = LV_IMAGE_HEADER_MAGIC;
    dsc_.header.cf = LV_COLOR_FORMAT_RGB565;
    dsc_.header.flags = 0;
    dsc_.header.w = static_cast<uint32_t>(fitted.width);
    dsc_.header.h = static_cast<uint32_t>(fitted.height);
    dsc_.header.stride = static_cast<uint32_t>(fitted.width * 2);
    dsc_.data_size = static_cast<uint32_t>(pixels_.size() * 2);
    dsc_.data = reinterpret_cast<const uint8_t*>(pixels_.data());
    lv_image_set_src(image_, &dsc_);
    lv_obj_invalidate(image_);
}

void GalleryScreen::delete_current() {
    if (photos_.empty()) return;
    std::error_code ec;
    fs::remove(photos_[index_], ec);
    if (ec) {
        LOG_WARN("delete failed: {}: {}", photos_[index_], ec.message());
        lv_label_set_text(look_, "Delete failed");
        return;
    }
    LOG_INFO("deleted {}", photos_[index_]);
    photos_.erase(photos_.begin() + static_cast<long>(index_));
    show(index_);
}

bool GalleryScreen::on_key(uint32_t key, bool long_pressed) {
    if (long_pressed) return false;
    const bool confirming = confirm_until_ != 0;
    if (confirming && key != LV_KEY_DEL && key != LV_KEY_BACKSPACE) {
        lv_obj_add_flag(confirm_, LV_OBJ_FLAG_HIDDEN);
        confirm_until_ = 0;
    }
    switch (key) {
        case LV_KEY_LEFT:
        case LV_KEY_UP:
        case 'z':
        case 'f':
            if (!photos_.empty() && index_ > 0) show(index_ - 1);
            return true;
        case LV_KEY_RIGHT:
        case LV_KEY_DOWN:
        case 'c':
        case 'x':
            if (!photos_.empty() && index_ + 1 < photos_.size()) show(index_ + 1);
            return true;
        case LV_KEY_DEL:
        case LV_KEY_BACKSPACE:
            if (photos_.empty()) return true;
            if (confirming) {
                lv_obj_add_flag(confirm_, LV_OBJ_FLAG_HIDDEN);
                confirm_until_ = 0;
                delete_current();
            } else {
                lv_obj_remove_flag(confirm_, LV_OBJ_FLAG_HIDDEN);
                lv_obj_move_foreground(confirm_);
                confirm_until_ = lv_tick_get() + 2500;
            }
            return true;
        case '\t':
        case 'g':
        case LV_KEY_ENTER:
        case ' ':
            view_model().show_camera_page();
            return true;
        default:
            return false;
    }
}

void GalleryScreen::tick() {
    const uint32_t now = lv_tick_get();
    if (confirm_until_ && now >= confirm_until_) {
        lv_obj_add_flag(confirm_, LV_OBJ_FLAG_HIDDEN);
        confirm_until_ = 0;
    }
    if (now - last_status_ >= 5000) {
        last_status_ = now;
        refresh_clock();
    }
}

} // namespace screen
