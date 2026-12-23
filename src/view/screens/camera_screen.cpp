#include "camera_screen.h"

#include "asset_manager.h"
#include "device_status.h"
#include "theme.h"

#include <cstdio>
#include <ctime>

namespace screen {
namespace {

constexpr int kScreenW = 320;
constexpr int kScreenH = 170;
constexpr int kViewW = 226;  // the backend's preview: 4:3 at the panel's 170 rows
constexpr int kViewH = 170;
constexpr int kPanelX = kViewW;
constexpr int kPanelW = kScreenW - kViewW;
constexpr int kPad = 8;

const lv_color_t kAccent = lv_color_hex(0xE8A33D);  // warm film-box amber
const lv_color_t kText = lv_color_hex(0xF2F2F4);
const lv_color_t kMuted = lv_color_hex(0x8C8C94);
const lv_color_t kPanel = lv_color_hex(0x0E0E10);
const lv_color_t kSelected = lv_color_hex(0x24221F);

const lv_font_t* font_or(const lv_font_t* f, const lv_font_t* fallback) { return f ? f : fallback; }

// Setting a label redraws it, also when the text is the same.
void set_text(lv_obj_t* label, const std::string& text) {
    if (text != lv_label_get_text(label)) lv_label_set_text(label, text.c_str());
}

std::string ev_text(int thirds) {
    if (thirds == 0) return "0.0";
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%+.1f", thirds / 3.0);
    return buf;
}

// Sections of the settings column: y and height.
constexpr int kSectionY[] = {19, 74, 99, 129};
constexpr int kSectionH[] = {54, 24, 29, 24};

} // namespace

CameraScreen::CameraScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets,
                           capture::CameraController& camera)
    : BaseScreen(view_model, assets), camera_(camera) {
    init();
    camera_.start();
    last_tick_ = lv_tick_get();
}

CameraScreen::~CameraScreen() {
    // The photo view does not need the sensor; stopping it frees the CMA buffers and the CPU.
    camera_.stop();
}

lv_obj_t* CameraScreen::make_label(lv_obj_t* parent, const lv_font_t* font, lv_color_t color) {
    auto* label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    lv_label_set_text(label, "");
    return label;
}

void CameraScreen::build_content(lv_obj_t* root) {
    auto& a = assets();
    const lv_font_t* f10 = font_or(a.load_standard_font(10, app::StandardFontWeight::Regular), &lv_font_montserrat_10);
    const lv_font_t* f10b = font_or(a.load_standard_font(10), &lv_font_montserrat_10);
    const lv_font_t* f12 = font_or(a.load_standard_font(12, app::StandardFontWeight::Regular), &lv_font_montserrat_12);
    const lv_font_t* f13b = font_or(a.load_standard_font(13), &lv_font_montserrat_14);
    const lv_font_t* f16b = font_or(a.load_standard_font(16), &lv_font_montserrat_16);

    // Viewfinder
    viewfinder_ = lv_image_create(root);
    lv_obj_set_pos(viewfinder_, 0, 0);
    lv_obj_set_size(viewfinder_, kViewW, kViewH);

    placeholder_ = make_label(root, f12, kMuted);
    lv_obj_set_width(placeholder_, kViewW - 12);
    lv_obj_set_style_text_align(placeholder_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(placeholder_, LV_LABEL_LONG_WRAP);
    lv_obj_align(placeholder_, LV_ALIGN_LEFT_MID, 6, 0);
    lv_label_set_text(placeholder_, "Starting camera...");

    // Over the viewfinder's corner while Night mode is on.
    night_tag_ = make_label(root, f10b, kAccent);
    lv_obj_set_style_bg_color(night_tag_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(night_tag_, LV_OPA_70, 0);
    lv_obj_set_style_radius(night_tag_, 4, 0);
    lv_obj_set_style_pad_hor(night_tag_, 5, 0);
    lv_obj_set_style_pad_ver(night_tag_, 2, 0);
    lv_obj_set_style_text_letter_space(night_tag_, 1, 0);
    lv_label_set_text(night_tag_, "NIGHT");
    lv_obj_set_pos(night_tag_, 6, 6);

    // White flash when the shutter fires (the sensor switches mode, so the preview pauses).
    shutter_flash_ = lv_obj_create(root);
    lv_obj_remove_style_all(shutter_flash_);
    lv_obj_set_pos(shutter_flash_, 0, 0);
    lv_obj_set_size(shutter_flash_, kViewW, kViewH);
    lv_obj_set_style_bg_color(shutter_flash_, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(shutter_flash_, LV_OPA_70, 0);
    lv_obj_add_flag(shutter_flash_, LV_OBJ_FLAG_HIDDEN);

    // Pill for transient messages over the viewfinder (look name, Developing, Saved).
    pill_ = lv_obj_create(root);
    lv_obj_remove_style_all(pill_);
    lv_obj_set_style_bg_color(pill_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(pill_, LV_OPA_70, 0);
    lv_obj_set_style_radius(pill_, 11, 0);
    lv_obj_set_style_pad_hor(pill_, 10, 0);
    lv_obj_set_style_pad_ver(pill_, 4, 0);
    lv_obj_set_size(pill_, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    pill_label_ = make_label(pill_, f13b, kText);
    lv_obj_add_flag(pill_, LV_OBJ_FLAG_HIDDEN);

    // Settings column
    auto* panel = lv_obj_create(root);
    lv_obj_remove_style_all(panel);
    lv_obj_set_pos(panel, kPanelX, 0);
    lv_obj_set_size(panel, kPanelW, kScreenH);
    lv_obj_set_style_bg_color(panel, kPanel, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    clock_ = make_label(panel, f12, kMuted);
    lv_obj_set_pos(clock_, kPad, 3);
    battery_ = make_label(panel, f12, kMuted);
    lv_obj_align(battery_, LV_ALIGN_TOP_RIGHT, -kPad + 2, 3);
    // How the camera is held, when it is not plain landscape: right end of the EV row.
    orientation_tag_ = make_label(panel, f10b, kAccent);
    lv_obj_align(orientation_tag_, LV_ALIGN_TOP_RIGHT, -kPad + 2, kSectionY[3] + 6);

    const char* captions[] = {"LOOK", "MIX", "FRAME", "EV"};
    for (int i = 0; i < static_cast<int>(Setting::Count); ++i) {
        auto* section = lv_obj_create(panel);
        lv_obj_remove_style_all(section);
        lv_obj_set_pos(section, 2, kSectionY[i]);
        lv_obj_set_size(section, kPanelW - 4, kSectionH[i]);
        lv_obj_set_style_radius(section, 4, 0);
        lv_obj_set_style_bg_color(section, kSelected, 0);
        lv_obj_set_style_border_side(section, LV_BORDER_SIDE_LEFT, 0);
        lv_obj_set_style_border_color(section, kAccent, 0);
        lv_obj_clear_flag(section, LV_OBJ_FLAG_SCROLLABLE);
        sections_[i] = section;

        captions_[i] = make_label(section, f10, kAccent);
        lv_label_set_text(captions_[i], captions[i]);
        lv_obj_set_style_text_letter_space(captions_[i], 1, 0);
        lv_obj_set_pos(captions_[i], kPad - 2, i == 1 || i == 3 ? 5 : 2);
    }

    look_font_ = f16b;
    look_font_small_ = f13b;
    look_name_ = make_label(sections_[0], f16b, kText);
    lv_obj_set_pos(look_name_, kPad - 2, 13);
    lv_obj_set_width(look_name_, kPanelW - kPad - 6);
    lv_label_set_long_mode(look_name_, LV_LABEL_LONG_WRAP);
    look_index_ = make_label(sections_[0], f10, kMuted);
    lv_obj_align(look_index_, LV_ALIGN_TOP_RIGHT, -5, 2);

    frame_value_ = make_label(sections_[2], f13b, kText);
    lv_obj_set_pos(frame_value_, kPad - 2, 11);
    lv_obj_set_size(frame_value_, kPanelW - kPad - 6, 18);
    lv_label_set_long_mode(frame_value_, LV_LABEL_LONG_DOT);

    ev_value_ = make_label(sections_[3], f13b, kText);
    lv_obj_set_pos(ev_value_, kPad + 20, 3);

    strength_value_ = make_label(sections_[1], f13b, kText);
    lv_obj_set_pos(strength_value_, kPad + 24, 3);

    // Keys
    auto* tab = make_label(panel, f10b, kAccent);
    lv_label_set_text(tab, "TAB");
    lv_obj_set_pos(tab, kPad, 155);
    auto* photos = make_label(panel, f10, kMuted);
    lv_label_set_text(photos, "photos");
    lv_obj_set_pos(photos, kPad + 24, 155);

    refresh_settings();
    refresh_clock();
    refresh_orientation(false);
}

void CameraScreen::refresh_orientation(bool announce) {
    const auto now = camera_.orientation();
    if (announce && now == shown_orientation_) return;
    shown_orientation_ = now;
    const char* tag = now == photo::Rotation::Ccw90 || now == photo::Rotation::Cw90 ? "PORT"
                      : now == photo::Rotation::Half                                ? "180"
                                                                                     : "";
    lv_label_set_text(orientation_tag_, tag);
    lv_obj_move_foreground(orientation_tag_);  // above the EV row's highlight when it is selected
    lv_obj_align(orientation_tag_, LV_ALIGN_TOP_RIGHT, -kPad + 2, kSectionY[3] + 6);
    if (announce) {
        flash(now == photo::Rotation::None ? "Landscape" : now == photo::Rotation::Half ? "Upside down" : "Portrait",
              900);
    }
}

void CameraScreen::refresh_settings() {
    // One line fits at 16 px; longer names drop to 13 px, where two do.
    const char* name = camera_.look().name;
    const int max_w = kPanelW - kPad - 6;
    lv_point_t size{};
    lv_text_get_size(&size, name, look_font_, 0, 0, max_w, LV_TEXT_FLAG_NONE);
    bool word_too_wide = false;
    for (const char* w = name; *w;) {
        const char* end = w;
        while (*end && *end != ' ') ++end;
        const std::string word(w, end);
        lv_point_t ws{};
        lv_text_get_size(&ws, word.c_str(), look_font_, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        word_too_wide |= ws.x > max_w;
        w = *end ? end + 1 : end;
    }
    const bool small = word_too_wide || size.y > lv_font_get_line_height(look_font_);
    lv_obj_set_style_text_font(look_name_, small ? look_font_small_ : look_font_, 0);
    lv_label_set_text(look_name_, name);
    char buf[32];
    if (camera_.look_index() == 0) {
        std::snprintf(buf, sizeof(buf), "- / %zu", camera_.look_count() - 1);
    } else {
        std::snprintf(buf, sizeof(buf), "%zu / %zu", camera_.look_index(), camera_.look_count() - 1);
    }
    lv_label_set_text(look_index_, buf);
    lv_obj_align(look_index_, LV_ALIGN_TOP_RIGHT, -5, 2);
    std::snprintf(buf, sizeof(buf), "%d%%", camera_.strength());
    lv_label_set_text(strength_value_, buf);
    // Nothing to mix when no look is chosen.
    lv_obj_set_style_text_color(strength_value_, camera_.look_index() == 0 ? kMuted : kText, 0);
    lv_label_set_text(frame_value_, photo::watermark_name(camera_.watermark()));
    lv_label_set_text(ev_value_, ev_text(camera_.ev_thirds()).c_str());
    if (camera_.night()) lv_obj_remove_flag(night_tag_, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(night_tag_, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < static_cast<int>(Setting::Count); ++i) {
        const bool on = i == selected_;
        lv_obj_set_style_bg_opa(sections_[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(sections_[i], on ? 2 : 0, 0);
        lv_obj_set_style_text_color(captions_[i], on ? kAccent : kMuted, 0);
    }
}

void CameraScreen::refresh_clock() {
    std::time_t now = std::time(nullptr);
    std::tm tm_now{};
    localtime_r(&now, &tm_now);
    char buf[16];
    std::strftime(buf, sizeof(buf), "%H:%M", &tm_now);
    set_text(clock_, buf);

    const auto status = platform::read_device_status();
    if (status.battery_present && status.battery_percent >= 0) {
        std::snprintf(buf, sizeof(buf), "%s%d%%", status.battery_charging ? "+" : "",
                      static_cast<int>(status.battery_percent));
        set_text(battery_, buf);
    } else {
        set_text(battery_, "");
    }
    lv_obj_align(battery_, LV_ALIGN_TOP_RIGHT, -kPad + 2, 3);
}

void CameraScreen::flash(const std::string& text, uint32_t ms) {
    lv_label_set_text(pill_label_, text.c_str());
    lv_obj_remove_flag(pill_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(pill_);
    lv_obj_set_pos(pill_, (kViewW - lv_obj_get_width(pill_)) / 2, kViewH - lv_obj_get_height(pill_) - 10);
    pill_sticky_ = ms == 0;
    pill_until_ = lv_tick_get() + ms;
}

void CameraScreen::shoot() {
    if (camera_.busy()) {
        flash("Still developing...", 900);
    } else if (!camera_.shutter()) {
        flash(camera_.ready() ? "Camera busy" : "Camera not ready", 1200);
    } else {
        // The frame is taken a moment later (the sensor switches to full resolution); the
        // white flash comes when it actually is.
        flash("Hold still", 0);
    }
}

void CameraScreen::change(int delta) {
    switch (static_cast<Setting>(selected_)) {
        case Setting::Look:
            camera_.step_look(delta);
            flash(camera_.look().name, 1000);
            break;
        case Setting::Strength:
            if (camera_.look_index() == 0) {
                flash("Pick a look first", 1000);
                break;
            }
            camera_.step_strength(delta);
            flash("Look strength " + std::to_string(camera_.strength()) + "%", 800);
            break;
        case Setting::Frame:
            camera_.step_watermark(delta);
            flash(std::string("Frame: ") + photo::watermark_name(camera_.watermark()), 1000);
            break;
        case Setting::Exposure:
            camera_.step_ev(delta);
            flash("EV " + ev_text(camera_.ev_thirds()), 800);
            break;
        default:
            break;
    }
    refresh_settings();
}

bool CameraScreen::on_key(uint32_t key, bool long_pressed) {
    if (long_pressed) {
        return false;
    }
    constexpr int n = static_cast<int>(Setting::Count);
    switch (key) {
        case ' ':
        case LV_KEY_ENTER:
            shoot();
            return true;
        case LV_KEY_UP:
        case 'f':
            selected_ = (selected_ + n - 1) % n;
            refresh_settings();
            return true;
        case LV_KEY_DOWN:
        case 'x':
            selected_ = (selected_ + 1) % n;
            refresh_settings();
            return true;
        case LV_KEY_LEFT:
        case 'z':
            change(-1);
            return true;
        case LV_KEY_RIGHT:
        case 'c':
            change(1);
            return true;
        case '0':
            camera_.reset_ev();
            refresh_settings();
            flash("EV 0.0", 800);
            return true;
        case 'n':
            camera_.toggle_night();
            refresh_settings();
            flash(camera_.night() ? "Night on" : "Night off", 1000);
            return true;
        case '\t':
        case 'g':
            if (camera_.busy()) {
                flash("Still developing...", 900);
            } else {
                view_model().show_gallery_page();
            }
            return true;
        default:
            return false;
    }
}

void CameraScreen::tick() {
    const uint32_t now = lv_tick_get();
    camera_.update(now - last_tick_);
    last_tick_ = now;

    int w = 0, h = 0;
    if (camera_.consume_preview(preview_pixels_, w, h)) {
        preview_dsc_.header.magic = LV_IMAGE_HEADER_MAGIC;
        preview_dsc_.header.cf = LV_COLOR_FORMAT_RGB565;
        preview_dsc_.header.flags = 0;
        preview_dsc_.header.w = static_cast<uint32_t>(w);
        preview_dsc_.header.h = static_cast<uint32_t>(h);
        preview_dsc_.header.stride = static_cast<uint32_t>(w * 2);
        preview_dsc_.data_size = static_cast<uint32_t>(preview_pixels_.size() * 2);
        preview_dsc_.data = reinterpret_cast<const uint8_t*>(preview_pixels_.data());
        lv_image_set_src(viewfinder_, &preview_dsc_);
        lv_obj_invalidate(viewfinder_);
        if (!lv_obj_has_flag(placeholder_, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(placeholder_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(viewfinder_, LV_OBJ_FLAG_HIDDEN);
        }
    } else if (camera_.stalled() || !camera_.ready()) {
        if (lv_obj_has_flag(placeholder_, LV_OBJ_FLAG_HIDDEN)) {  // no frozen picture
            lv_obj_add_flag(viewfinder_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(placeholder_, LV_OBJ_FLAG_HIDDEN);
        }
        set_text(placeholder_, camera_.ready() ? "No picture from the camera.\nStarting it again..."
                                               : camera_.status() + "\nTrying again...");
    }

    if (camera_.consume_exposed()) {
        lv_obj_remove_flag(shutter_flash_, LV_OBJ_FLAG_HIDDEN);
        shutter_flash_until_ = now + 120;
        flash("Developing...", 0);
    }
    const auto shot = camera_.consume_shot();
    switch (shot.state) {
        case capture::ShotState::Developing:
            break;  // "Hold still" stays until the frame is captured
        case capture::ShotState::Saved:
            flash(std::string("Saved  \xC2\xB7  ") + camera_.look().name, 1400);
            break;
        case capture::ShotState::Failed:
            flash(camera_.storage_full() ? "Not saved: no space left" : "Capture failed", 2500);
            break;
        default:
            break;
    }

    if (shutter_flash_until_ && now >= shutter_flash_until_) {
        lv_obj_add_flag(shutter_flash_, LV_OBJ_FLAG_HIDDEN);
        shutter_flash_until_ = 0;
    }
    if (!pill_sticky_ && pill_until_ && now >= pill_until_) {
        lv_obj_add_flag(pill_, LV_OBJ_FLAG_HIDDEN);
        pill_until_ = 0;
    }
    refresh_orientation(true);
    if (now - last_status_ >= 5000) {  // clock, battery
        last_status_ = now;
        refresh_clock();
    }
}

} // namespace screen
