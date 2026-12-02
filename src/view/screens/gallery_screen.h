#pragma once

#include "base_screen.h"
#include "camera_controller.h"

#include <cstdint>
#include <string>
#include <vector>

namespace screen {

/// The developed photos, newest first, in the camera's layout: the photo on the left
/// (226x170), its details in the column on the right.
class GalleryScreen : public BaseScreen {
public:
    GalleryScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets,
                  capture::CameraController& camera);

    bool on_key(uint32_t key, bool long_pressed) override;
    void tick() override;

protected:
    void build_content(lv_obj_t* content) override;

private:
    lv_obj_t* make_label(lv_obj_t* parent, const lv_font_t* font, lv_color_t color, int x, int y);
    void scan();
    void show(size_t index);
    void delete_current();
    void refresh_clock();

    capture::CameraController& camera_;
    std::vector<std::string> photos_;
    size_t index_{0};

    lv_obj_t* image_{nullptr};
    lv_image_dsc_t dsc_{};
    std::vector<uint16_t> pixels_;
    lv_obj_t* empty_{nullptr};
    lv_obj_t* confirm_{nullptr};
    uint32_t confirm_until_{0};

    lv_obj_t* clock_{nullptr};
    lv_obj_t* battery_{nullptr};
    lv_obj_t* counter_{nullptr};
    lv_obj_t* name_{nullptr};
    lv_obj_t* look_{nullptr};
    lv_obj_t* exposure_{nullptr};
    lv_obj_t* date_{nullptr};
    uint32_t last_status_{0};
};

} // namespace screen
