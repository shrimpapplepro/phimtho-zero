#pragma once

#include "lut.h"
#include "rgb_image.h"
#include "watermark.h"

#include "services/jpeg_metadata.h"

#include <cstdint>
#include <memory>
#include <string>

namespace photo {

/// How the camera was held, as the turn that makes the photo upright.
enum class Rotation {
    None = 0,   // landscape, keyboard down
    Ccw90 = 1,  // portrait, left edge down: turn the image 90 degrees counter-clockwise
    Half = 2,   // upside down
    Cw90 = 3,   // portrait, right edge down: turn the image 90 degrees clockwise
};

/// What a shot is developed with, fixed when the shutter is pressed.
struct Recipe {
    std::shared_ptr<const Lut> lut;  // null = Original
    std::string look_name{"Original"};
    int strength{100};  // percent, already blended into `lut`; noted in the Exif comment
    WatermarkStyle watermark{WatermarkStyle::Off};
    int jpeg_quality{92};
    Rotation rotation{Rotation::None};
};

/// `img` turned by `rotation` (a new image; the original is left alone).
RgbImage rotated(const RgbImage& img, Rotation rotation);

using service::camera_backend::ExifMetadata;

/// The caption Phim Thô would print for this frame.
PhotoCaption caption_for(const ExifMetadata& meta, const std::string& look_name);

/// Full-range BT.601 (JFIF) YUV 4:2:0, as libcamera's still stream delivers it, developed
/// through the LUT and the frame into a JPEG at `path` (written to a temp file, then renamed).
bool develop_yuv420(const uint8_t* yuv, int width, int height, int stride, const Recipe& recipe,
                    ExifMetadata meta, const std::string& path, std::string* error = nullptr);

/// The same from an RGB photo (desktop simulator, tests).
bool develop_rgb(const RgbImage& photo, const Recipe& recipe, ExifMetadata meta, const std::string& path,
                 std::string* error = nullptr);

/// The look a photo was developed with ("" when unknown), from its Exif user comment.
std::string look_of(const ExifMetadata& meta);

/// Decodes a JPEG scaled down by libjpeg to roughly fit max_w x max_h (for the gallery).
bool decode_jpeg_scaled(const std::string& path, int max_w, int max_h, RgbImage& out);

/// Decodes a full JPEG (desktop sample photo).
bool decode_jpeg(const std::string& path, RgbImage& out);

/// Box-filters `src` into exactly dst_w x dst_h.
void resize_box(const RgbImage& src, RgbImage& dst, int dst_w, int dst_h);

} // namespace photo
