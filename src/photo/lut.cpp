#include "lut.h"

#include <png.h>

#include <array>
#include <cstdio>
#include <memory>

namespace photo {
namespace {

void set_error(std::string* error, const std::string& message) {
    if (error) {
        *error = message;
    }
}

/// Input 0..255 -> cell index (high bits) and 8-bit fraction (low 8 bits).
struct AxisTable {
    std::array<uint32_t, 256> pos{};
    explicit AxisTable(int n) {
        const uint32_t cells = static_cast<uint32_t>(n - 1);
        for (uint32_t v = 0; v < 256; ++v) {
            // Fixed point with 8 fractional bits, rounded. 255 lands exactly on the
            // last grid point, which split() turns into (cell n-2, fraction 256).
            pos[v] = (v * cells * 256 + 127) / 255;
        }
    }
};

inline void split(uint32_t p, int n, int& i, uint32_t& f) {
    i = static_cast<int>(p >> 8);
    f = p & 0xFF;
    if (i >= n - 1) {  // exactly on the last grid point
        i = n - 2;
        f = 256;
    }
}

/// Divides a 16-bit value scaled by 256 down to 8 bits, rounded: x / (256 * 257).
inline uint8_t to8(uint32_t x) {
    return static_cast<uint8_t>((static_cast<uint64_t>(x) * 65281u + (1ull << 31)) >> 32);
}

inline void tetra(const Lut& lut, const AxisTable& axis, uint8_t& r, uint8_t& g, uint8_t& b) {
    const int n = lut.n;
    int ri, gi, bi;
    uint32_t fr, fg, fb;
    split(axis.pos[r], n, ri, fr);
    split(axis.pos[g], n, gi, fg);
    split(axis.pos[b], n, bi, fb);

    const size_t sr = 3;
    const size_t sg = static_cast<size_t>(n) * 3;
    const size_t sb = static_cast<size_t>(n) * n * 3;
    const uint16_t* base = lut.rgb.data() + bi * sb + gi * sg + ri * sr;
    const uint16_t* c000 = base;
    const uint16_t* c111 = base + sr + sg + sb;

    const uint16_t* ca;
    const uint16_t* cb;
    uint32_t w0, w1, w2, w3;  // weights for c000, ca, cb, c111; sum = 256
    if (fr > fg) {
        if (fg > fb) {         // r > g > b
            ca = base + sr; cb = base + sr + sg;
            w0 = 256 - fr; w1 = fr - fg; w2 = fg - fb; w3 = fb;
        } else if (fr > fb) {  // r > b >= g
            ca = base + sr; cb = base + sr + sb;
            w0 = 256 - fr; w1 = fr - fb; w2 = fb - fg; w3 = fg;
        } else {               // b >= r > g
            ca = base + sb; cb = base + sr + sb;
            w0 = 256 - fb; w1 = fb - fr; w2 = fr - fg; w3 = fg;
        }
    } else {
        if (fb > fg) {         // b > g >= r
            ca = base + sb; cb = base + sg + sb;
            w0 = 256 - fb; w1 = fb - fg; w2 = fg - fr; w3 = fr;
        } else if (fb > fr) {  // g >= b > r
            ca = base + sg; cb = base + sg + sb;
            w0 = 256 - fg; w1 = fg - fb; w2 = fb - fr; w3 = fr;
        } else {               // g >= r >= b
            ca = base + sg; cb = base + sr + sg;
            w0 = 256 - fg; w1 = fg - fr; w2 = fr - fb; w3 = fb;
        }
    }

    r = to8(w0 * c000[0] + w1 * ca[0] + w2 * cb[0] + w3 * c111[0]);
    g = to8(w0 * c000[1] + w1 * ca[1] + w2 * cb[1] + w3 * c111[1]);
    b = to8(w0 * c000[2] + w1 * ca[2] + w2 * cb[2] + w3 * c111[2]);
}

struct PngCloser {
    png_structp png{nullptr};
    png_infop info{nullptr};
    FILE* file{nullptr};
    ~PngCloser() {
        if (png) {
            png_destroy_read_struct(&png, info ? &info : nullptr, nullptr);
        }
        if (file) {
            std::fclose(file);
        }
    }
};

} // namespace

bool load_lut_png(const std::string& path, Lut& lut, std::string* error) {
    PngCloser c;
    c.file = std::fopen(path.c_str(), "rb");
    if (!c.file) {
        set_error(error, "cannot open " + path);
        return false;
    }
    c.png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (!c.png) {
        set_error(error, "libpng init failed");
        return false;
    }
    c.info = png_create_info_struct(c.png);
    if (!c.info) {
        set_error(error, "libpng init failed");
        return false;
    }
    if (setjmp(png_jmpbuf(c.png))) {
        set_error(error, "corrupt PNG: " + path);
        return false;
    }

    png_init_io(c.png, c.file);
    png_read_info(c.png, c.info);
    const png_uint_32 width = png_get_image_width(c.png, c.info);
    const png_uint_32 height = png_get_image_height(c.png, c.info);
    const int color_type = png_get_color_type(c.png, c.info);
    const int bit_depth = png_get_bit_depth(c.png, c.info);

    const int n = static_cast<int>(height);
    if (n < 2 || n > 128 || width != height * height) {
        set_error(error, "not a LUT strip (need width n*n, height n): " + path);
        return false;
    }

    if (color_type == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(c.png);
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA) png_set_gray_to_rgb(c.png);
    if (bit_depth < 8) png_set_packing(c.png);
    if (color_type & PNG_COLOR_MASK_ALPHA) png_set_strip_alpha(c.png);
    if (png_get_valid(c.png, c.info, PNG_INFO_tRNS)) png_set_strip_alpha(c.png);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (bit_depth == 16) png_set_swap(c.png);  // libpng hands 16-bit samples big-endian
#endif
    png_read_update_info(c.png, c.info);

    const size_t row_bytes = png_get_rowbytes(c.png, c.info);
    const bool sixteen = png_get_bit_depth(c.png, c.info) == 16;
    if (png_get_channels(c.png, c.info) != 3 || row_bytes != width * 3 * (sixteen ? 2 : 1)) {
        set_error(error, "unexpected PNG layout: " + path);
        return false;
    }

    std::vector<uint8_t> image(row_bytes * height);
    std::vector<png_bytep> rows(height);
    for (png_uint_32 y = 0; y < height; ++y) {
        rows[y] = image.data() + y * row_bytes;
    }
    png_read_image(c.png, rows.data());

    lut.n = n;
    lut.rgb.assign(static_cast<size_t>(n) * n * n * 3, 0);
    for (int b = 0; b < n; ++b) {
        for (int g = 0; g < n; ++g) {
            for (int r = 0; r < n; ++r) {
                const size_t src = static_cast<size_t>(g) * width + static_cast<size_t>(b) * n + r;
                const size_t dst = ((static_cast<size_t>(b) * n + g) * n + r) * 3;
                for (int ch = 0; ch < 3; ++ch) {
                    uint16_t v;
                    if (sixteen) {
                        v = reinterpret_cast<const uint16_t*>(image.data())[src * 3 + ch];
                    } else {
                        v = static_cast<uint16_t>(image[src * 3 + ch] * 257);
                    }
                    lut.rgb[dst + ch] = v;
                }
            }
        }
    }
    return true;
}

void apply_lut(const Lut& lut, uint8_t* rgb, size_t count) {
    if (!lut.valid()) {
        return;
    }
    const AxisTable axis(lut.n);
    for (size_t i = 0; i < count; ++i, rgb += 3) {
        tetra(lut, axis, rgb[0], rgb[1], rgb[2]);
    }
}

void apply_lut_pixel(const Lut& lut, uint8_t& r, uint8_t& g, uint8_t& b) {
    if (!lut.valid()) {
        return;
    }
    const AxisTable axis(lut.n);
    tetra(lut, axis, r, g, b);
}

Lut blend_lut(const Lut& lut, float strength) {
    Lut out = lut;
    if (!lut.valid()) return out;
    const int n = lut.n;
    size_t i = 0;
    for (int b = 0; b < n; ++b) {
        for (int g = 0; g < n; ++g) {
            for (int r = 0; r < n; ++r) {
                for (const int axis : {r, g, b}) {
                    const float same = 65535.0f * static_cast<float>(axis) / static_cast<float>(n - 1);
                    out.rgb[i] = static_cast<uint16_t>(same + (static_cast<float>(lut.rgb[i]) - same) * strength + 0.5f);
                    ++i;
                }
            }
        }
    }
    return out;
}

void build_rgb565_table(const Lut& lut, std::vector<uint16_t>& table) {
    table.resize(65536);
    if (!lut.valid()) {
        for (uint32_t i = 0; i < 65536; ++i) {
            table[i] = static_cast<uint16_t>(i);
        }
        return;
    }
    const AxisTable axis(lut.n);
    for (uint32_t i = 0; i < 65536; ++i) {
        const uint32_t r5 = (i >> 11) & 0x1F, g6 = (i >> 5) & 0x3F, b5 = i & 0x1F;
        uint8_t r = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
        uint8_t g = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
        uint8_t b = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
        tetra(lut, axis, r, g, b);
        table[i] = static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
    }
}

} // namespace photo
