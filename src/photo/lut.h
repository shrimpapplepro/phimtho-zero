#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace photo {

/// A 3D LUT, as Phim Thô's strip PNGs store it: width n*n, height n, and
/// pixel (b*n + r, g) holds the output for input (r, g, b). The LUTs were made
/// for gamma-encoded sRGB, so they are applied to the 8-bit sRGB values directly.
struct Lut {
    int n{0};
    /// 16-bit output values, red fastest, then green, then blue: ((b*n + g)*n + r)*3.
    std::vector<uint16_t> rgb;

    bool valid() const { return n >= 2 && rgb.size() == static_cast<size_t>(n) * n * n * 3; }
};

/// Decodes a strip PNG (8- or 16-bit, any PNG colour type that expands to RGB).
bool load_lut_png(const std::string& path, Lut& lut, std::string* error = nullptr);

/// Tetrahedral interpolation of `count` packed RGB pixels in place.
void apply_lut(const Lut& lut, uint8_t* rgb, size_t count);

/// One output pixel, for callers that walk pixels themselves.
void apply_lut_pixel(const Lut& lut, uint8_t& r, uint8_t& g, uint8_t& b);

/// `lut` at `strength` (0..1): 0 changes nothing, 1 is the LUT itself.
Lut blend_lut(const Lut& lut, float strength);

/// RGB565 -> RGB565 for every possible input, so the viewfinder can show a look
/// with one table read per pixel. `table` gets 65536 entries.
void build_rgb565_table(const Lut& lut, std::vector<uint16_t>& table);

} // namespace photo
