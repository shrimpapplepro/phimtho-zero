#pragma once

#include "base_screen.h"
#include "camera_controller.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace screen {

/// Viewfinder on the left (226x170, 4:3 like the photo, the look applied live) and the
/// settings column on the right: up/down picks Look, Frame or EV, left/right changes it.
/// Space shoots, Tab opens the photos.
class CameraScreen : public BaseScreen {
public:
    CameraScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets,
                 capture::CameraController& camera);
    ~CameraScreen() override;

    bool on_key(uint32_t key, bool long_pressed) override;
    void tick() override;

protected:
    void build_content(lv_obj_t* content) override;

private:
    enum class Setting { Look = 0, Strength, Frame, Exposure, Count };

    lv_obj_t* make_label(lv_obj_t* parent, const lv_font_t* font, lv_color_t color);
    void change(int delta);
    void refresh_settings();
    void refresh_clock();
    void refresh_orientation(bool announce);
    void flash(const std::string& text, uint32_t ms);
    void shoot();

    capture::CameraController& camera_;

    lv_obj_t* viewfinder_{nullptr};
    lv_image_dsc_t preview_dsc_{};
    std::vector<uint16_t> preview_pixels_;
    lv_obj_t* placeholder_{nullptr};
    lv_obj_t* pill_{nullptr};
    lv_obj_t* pill_label_{nullptr};
    uint32_t pill_until_{0};
    bool pill_sticky_{false};
    lv_obj_t* shutter_flash_{nullptr};
    uint32_t shutter_flash_until_{0};

    lv_obj_t* clock_{nullptr};
    lv_obj_t* battery_{nullptr};
    lv_obj_t* orientation_tag_{nullptr};
    lv_obj_t* night_tag_{nullptr};
    photo::Rotation shown_orientation_{photo::Rotation::None};
    std::array<lv_obj_t*, static_cast<size_t>(Setting::Count)> sections_{};
    std::array<lv_obj_t*, static_cast<size_t>(Setting::Count)> captions_{};
    lv_obj_t* look_name_{nullptr};
    const lv_font_t* look_font_{nullptr};
    const lv_font_t* look_font_small_{nullptr};
    lv_obj_t* look_index_{nullptr};
    lv_obj_t* frame_value_{nullptr};
    lv_obj_t* ev_value_{nullptr};
    lv_obj_t* strength_value_{nullptr};
    int selected_{0};

    uint32_t last_tick_{0};
    uint32_t last_status_{0};
};

} // namespace screen
