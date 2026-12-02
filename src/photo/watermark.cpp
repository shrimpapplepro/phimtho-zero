#include "watermark.h"

#include "logger.h"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cmath>
#include <mutex>

namespace photo {
namespace {

std::mutex font_mutex;
std::vector<std::string> regular_fonts;
std::vector<std::string> medium_fonts;

struct Palette {
    Rgb background, primary, secondary, rule;
};
// Phim Thô's light and dark palettes, as 8-bit sRGB.
constexpr Palette kLight{{255, 255, 255}, {18, 18, 20}, {110, 110, 115}, {209, 209, 214}};
constexpr Palette kDark{{15, 15, 18}, {245, 245, 247}, {158, 158, 166}, {66, 66, 71}};

/// Decodes UTF-8 into code points; bad bytes become U+FFFD.
std::vector<uint32_t> decode_utf8(const std::string& s) {
    std::vector<uint32_t> out;
    for (size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        uint32_t cp = 0xFFFD;
        size_t len = 1;
        if (c < 0x80) {
            cp = c;
        } else if ((c >> 5) == 0x6 && i + 1 < s.size()) {
            cp = ((c & 0x1F) << 6) | (s[i + 1] & 0x3F);
            len = 2;
        } else if ((c >> 4) == 0xE && i + 2 < s.size()) {
            cp = ((c & 0x0F) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F);
            len = 3;
        } else if ((c >> 3) == 0x1E && i + 3 < s.size()) {
            cp = ((c & 0x07) << 18) | ((s[i + 1] & 0x3F) << 12) | ((s[i + 2] & 0x3F) << 6) | (s[i + 3] & 0x3F);
            len = 4;
        }
        out.push_back(cp);
        i += len;
    }
    return out;
}

class Face {
public:
    Face(FT_Library lib, const std::vector<std::string>& candidates) {
        for (const auto& path : candidates) {
            if (FT_New_Face(lib, path.c_str(), 0, &face_) == 0) {
                return;
            }
            face_ = nullptr;
        }
    }
    ~Face() {
        if (face_) FT_Done_Face(face_);
    }
    Face(const Face&) = delete;
    Face& operator=(const Face&) = delete;

    bool ok() const { return face_ != nullptr; }

    int measure(const std::vector<uint32_t>& text, int px) {
        if (!face_ || px < 1) return 0;
        FT_Set_Pixel_Sizes(face_, 0, static_cast<FT_UInt>(px));
        long width = 0;
        for (uint32_t cp : text) {
            if (FT_Load_Char(face_, cp, FT_LOAD_DEFAULT) == 0) {
                width += face_->glyph->advance.x;
            }
        }
        return static_cast<int>(width >> 6);
    }

    void draw(RgbImage& img, int x, int baseline, const std::vector<uint32_t>& text, int px, Rgb color) {
        if (!face_ || px < 1) return;
        FT_Set_Pixel_Sizes(face_, 0, static_cast<FT_UInt>(px));
        long pen = static_cast<long>(x) << 6;
        for (uint32_t cp : text) {
            if (FT_Load_Char(face_, cp, FT_LOAD_RENDER) != 0) continue;
            const FT_GlyphSlot g = face_->glyph;
            const FT_Bitmap& bm = g->bitmap;
            const int gx = static_cast<int>(pen >> 6) + g->bitmap_left;
            const int gy = baseline - g->bitmap_top;
            for (unsigned int row = 0; row < bm.rows; ++row) {
                const int y = gy + static_cast<int>(row);
                if (y < 0 || y >= img.height) continue;
                uint8_t* dst = img.row(y);
                const uint8_t* src = bm.buffer + static_cast<long>(row) * bm.pitch;
                for (unsigned int col = 0; col < bm.width; ++col) {
                    const int xx = gx + static_cast<int>(col);
                    if (xx < 0 || xx >= img.width) continue;
                    const uint32_t a = src[col];
                    if (!a) continue;
                    uint8_t* p = dst + xx * 3;
                    p[0] = static_cast<uint8_t>((color.r * a + p[0] * (255 - a) + 127) / 255);
                    p[1] = static_cast<uint8_t>((color.g * a + p[1] * (255 - a) + 127) / 255);
                    p[2] = static_cast<uint8_t>((color.b * a + p[2] * (255 - a) + 127) / 255);
                }
            }
            pen += g->advance.x;
        }
    }

private:
    FT_Face face_{nullptr};
};

/// A line of text at the size that fits: shrinks by 6% steps down to half size.
struct Line {
    std::vector<uint32_t> text;
    Face* face{nullptr};
    int px{0};
    int width{0};
    Rgb color{};
    bool empty() const { return text.empty(); }
};

Line fitted(Face& face, const std::string& s, double size, Rgb color, double max_width) {
    Line l;
    if (s.empty()) return l;
    l.text = decode_utf8(s);
    l.face = &face;
    l.color = color;
    double px = size;
    l.px = std::max(1, static_cast<int>(std::lround(px)));
    l.width = face.measure(l.text, l.px);
    while (l.width > max_width && px > size * 0.5) {
        px *= 0.94;
        l.px = std::max(1, static_cast<int>(std::lround(px)));
        l.width = face.measure(l.text, l.px);
    }
    return l;
}

void draw(RgbImage& img, const Line& l, double x, double baseline) {
    if (l.empty()) return;
    l.face->draw(img, static_cast<int>(std::lround(x)), static_cast<int>(std::lround(baseline)), l.text, l.px, l.color);
}

void fill(RgbImage& img, int x0, int y0, int w, int h, Rgb c) {
    for (int y = std::max(0, y0); y < std::min(img.height, y0 + h); ++y) {
        uint8_t* p = img.row(y);
        for (int x = std::max(0, x0); x < std::min(img.width, x0 + w); ++x) {
            p[x * 3] = c.r;
            p[x * 3 + 1] = c.g;
            p[x * 3 + 2] = c.b;
        }
    }
}

/// Phim Thô's two-column bar. `top` is the bar's first row; Phim Thô's baselines are measured
/// from the bar's bottom edge (Core Graphics), so each is flipped as top + h - b.
void draw_bar(RgbImage& img, int top, double w, double h, const PhotoCaption& c, const Palette& pal,
              Face& regular, Face& medium) {
    const double pad = h * 0.36;
    const double big = h * 0.25, small = h * 0.17;
    const double top_b = h * 0.53, bottom_b = h * 0.22, mid_b = h * 0.40;
    const double column = (w - 3 * pad) / 2;
    auto y = [&](double b) { return top + h - b; };

    const Line exposure = fitted(medium, c.exposure, big * 0.86, pal.primary, column);
    const Line date = fitted(regular, c.date, small, pal.secondary, column);
    const double right_width = std::max(exposure.empty() ? 0 : exposure.width, date.empty() ? 0 : date.width);
    const bool has_right = !exposure.empty() || !date.empty();
    const double right_x = w - pad - right_width;
    draw(img, exposure, right_x, y(date.empty() ? mid_b : top_b));
    draw(img, date, right_x, y(exposure.empty() ? mid_b : bottom_b));

    const double left_max = has_right ? w - 3 * pad - right_width - h * 0.12 : w - 2 * pad;
    const Line title = fitted(medium, c.title, big, pal.primary, left_max);
    const Line subtitle = fitted(regular, c.subtitle, small, pal.secondary, left_max);
    draw(img, title, pad, y(subtitle.empty() ? mid_b : top_b));
    draw(img, subtitle, pad, y(title.empty() ? mid_b : bottom_b));

    if (has_right && (!title.empty() || !subtitle.empty())) {
        const double x = w - pad - right_width - pad * 0.6;
        const int rule_w = std::max(1, static_cast<int>(std::lround(h * 0.012)));
        fill(img, static_cast<int>(std::lround(x)), static_cast<int>(std::lround(top + h * 0.2)), rule_w,
             static_cast<int>(std::lround(h * 0.6)), pal.rule);
    }
}

} // namespace

const char* watermark_name(WatermarkStyle style) {
    switch (style) {
        case WatermarkStyle::LightBar: return "Light Bar";
        case WatermarkStyle::DarkBar: return "Dark Bar";
        default: return "Off";
    }
}

const char* watermark_id(WatermarkStyle style) {
    switch (style) {
        case WatermarkStyle::LightBar: return "light-bar";
        case WatermarkStyle::DarkBar: return "dark-bar";
        default: return "off";
    }
}

WatermarkStyle watermark_from_id(const std::string& id) {
    if (id == "border") return WatermarkStyle::LightBar;  // 0.1.0 setting
    for (int i = 0; i < static_cast<int>(WatermarkStyle::Count); ++i) {
        const auto style = static_cast<WatermarkStyle>(i);
        if (id == watermark_id(style)) return style;
    }
    return WatermarkStyle::Off;
}

FrameLayout frame_layout(WatermarkStyle style, int w, int h) {
    FrameLayout l;
    switch (style) {
        case WatermarkStyle::LightBar:
        case WatermarkStyle::DarkBar: {
            const int bar = static_cast<int>(std::lround(w * 0.105));
            l.canvas_width = w;
            l.canvas_height = h + bar;
            l.caption_top = h;
            l.paper = style == WatermarkStyle::LightBar ? kLight.background : kDark.background;
            break;
        }
        default:
            l.canvas_width = w;
            l.canvas_height = h;
            break;
    }
    // Even dimensions keep 4:2:0 JPEG chroma blocks whole.
    l.canvas_width &= ~1;
    l.canvas_height &= ~1;
    return l;
}

void set_watermark_fonts(std::vector<std::string> regular, std::vector<std::string> medium) {
    std::lock_guard<std::mutex> lock(font_mutex);
    regular_fonts = std::move(regular);
    medium_fonts = std::move(medium);
}

bool draw_watermark(WatermarkStyle style, const PhotoCaption& caption, const FrameLayout& layout, RgbImage& canvas) {
    if (style == WatermarkStyle::Off) return true;

    std::vector<std::string> regular_paths, medium_paths;
    {
        std::lock_guard<std::mutex> lock(font_mutex);
        regular_paths = regular_fonts;
        medium_paths = medium_fonts;
    }
    FT_Library lib = nullptr;
    if (FT_Init_FreeType(&lib) != 0) return false;
    bool ok = false;
    {
        Face regular(lib, regular_paths);
        Face medium(lib, medium_paths.empty() ? regular_paths : medium_paths);
        Face& med = medium.ok() ? medium : regular;
        if (regular.ok()) {
            ok = true;
            const double w = canvas.width;
            switch (style) {
                case WatermarkStyle::LightBar:
                case WatermarkStyle::DarkBar:
                    draw_bar(canvas, layout.caption_top, w, canvas.height - layout.caption_top, caption,
                             style == WatermarkStyle::LightBar ? kLight : kDark, regular, med);
                    break;
                default:
                    break;
            }
        } else {
            LOG_WARN("watermark: no font could be loaded");
        }
    }
    FT_Done_FreeType(lib);
    return ok;
}

} // namespace photo
