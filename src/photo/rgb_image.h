#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace photo {

/// Packed 8-bit RGB, rows top to bottom, no padding.
struct RgbImage {
    int width{0};
    int height{0};
    std::vector<uint8_t> pixels;

    RgbImage() = default;
    RgbImage(int w, int h) : width(w), height(h), pixels(static_cast<size_t>(w) * h * 3, 0) {}

    bool valid() const {
        return width > 0 && height > 0 && pixels.size() >= static_cast<size_t>(width) * height * 3;
    }
    uint8_t* row(int y) { return pixels.data() + static_cast<size_t>(y) * width * 3; }
    const uint8_t* row(int y) const { return pixels.data() + static_cast<size_t>(y) * width * 3; }
};

struct Rgb {
    uint8_t r, g, b;
};

} // namespace photo
