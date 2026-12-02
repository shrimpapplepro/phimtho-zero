#pragma once

#include "rgb_image.h"

#include <optional>
#include <string>
#include <vector>

namespace photo {

/// Phim Thô's info bars, same proportions: a bar under
/// the photo with the model and look on the left, exposure and date on the right.
enum class WatermarkStyle {
    Off = 0,
    LightBar,  // white bar
    DarkBar,   // near-black bar
    Count,
};

const char* watermark_name(WatermarkStyle style);
const char* watermark_id(WatermarkStyle style);
WatermarkStyle watermark_from_id(const std::string& id);

/// What the frame prints.
struct PhotoCaption {
    std::string title;     // "CardputerZero"
    std::string subtitle;  // the look's name
    std::string exposure;  // "27mm  f/2.0  1/120s  ISO 200"
    std::string date;      // "2026.11.20 18:45"
};

/// Where the photo goes inside the framed canvas, and the canvas size.
struct FrameLayout {
    int canvas_width{0};
    int canvas_height{0};
    int photo_x{0};
    int photo_y{0};
    int caption_top{0};  // first row of the margin or bar that holds the text
    Rgb paper{255, 255, 255};  // fill colour of everything that is not photo
};

FrameLayout frame_layout(WatermarkStyle style, int photo_width, int photo_height);

/// Draws the frame's text and rules onto `canvas` (which already holds the photo at the
/// layout position over the paper colour). Returns false only when no font could load.
bool draw_watermark(WatermarkStyle style, const PhotoCaption& caption, const FrameLayout& layout,
                    RgbImage& canvas);

/// Fonts tried in order, regular then medium weight. Set once at start-up.
void set_watermark_fonts(std::vector<std::string> regular, std::vector<std::string> medium);

} // namespace photo
