#include "pipeline.h"

#include "logger.h"

#include <jpeglib.h>

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <csetjmp>
#include <cstdio>
#include <filesystem>
#include <thread>
#include <vector>

namespace photo {
namespace {

using Clock = std::chrono::steady_clock;

long ms_since(Clock::time_point t) {
    return static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t).count());
}

void set_error(std::string* error, const std::string& message) {
    if (error) *error = message;
}

inline uint8_t clamp8(int v) { return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v)); }

/// Runs fn(begin_row, end_row) on up to 4 threads (the CM0 has four A53 cores).
template <typename Fn>
void parallel_rows(int rows, Fn fn) {
    const unsigned hw = std::max(1u, std::min(4u, std::thread::hardware_concurrency()));
    const int bands = static_cast<int>(std::min<unsigned>(hw, static_cast<unsigned>(std::max(1, rows / 16))));
    if (bands <= 1) {
        fn(0, rows);
        return;
    }
    std::vector<std::thread> workers;
    const int step = (rows + bands - 1) / bands;
    for (int b = 1; b < bands; ++b) {
        const int begin = b * step, end = std::min(rows, begin + step);
        if (begin < end) workers.emplace_back([=] { fn(begin, end); });
    }
    fn(0, std::min(rows, step));
    for (auto& w : workers) w.join();
}

RgbImage make_canvas(const FrameLayout& layout) {
    RgbImage canvas(layout.canvas_width, layout.canvas_height);
    const Rgb p = layout.paper;
    if (p.r || p.g || p.b) {
        uint8_t* d = canvas.pixels.data();
        for (size_t i = 0, n = static_cast<size_t>(canvas.width) * canvas.height; i < n; ++i, d += 3) {
            d[0] = p.r;
            d[1] = p.g;
            d[2] = p.b;
        }
    }
    return canvas;
}

std::string format_shutter(int32_t us) {
    if (us <= 0) return {};
    const double t = us / 1e6;
    char buf[32];
    if (t < 0.3) {
        std::snprintf(buf, sizeof(buf), "1/%ds", static_cast<int>(std::lround(1.0 / t)));
    } else {
        std::snprintf(buf, sizeof(buf), "%.1fs", t);
    }
    return buf;
}

struct JpegErrorManager {
    jpeg_error_mgr pub;
    std::jmp_buf jump;
};

void jpeg_error_exit(j_common_ptr cinfo) {
    auto* err = reinterpret_cast<JpegErrorManager*>(cinfo->err);
    std::longjmp(err->jump, 1);
}

bool write_jpeg(const std::string& path, const RgbImage& img, int quality, const ExifMetadata& meta,
                std::string* error) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    const std::string temp = path + ".part";
    FILE* file = std::fopen(temp.c_str(), "wb");
    if (!file) {
        set_error(error, "cannot write " + temp);
        return false;
    }

    jpeg_compress_struct cinfo{};
    JpegErrorManager jerr{};
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpeg_error_exit;
    if (setjmp(jerr.jump)) {
        jpeg_destroy_compress(&cinfo);
        std::fclose(file);
        fs::remove(temp, ec);
        set_error(error, "JPEG encode failed");
        return false;
    }
    jpeg_create_compress(&cinfo);
    jpeg_stdio_dest(&cinfo, file);
    cinfo.image_width = static_cast<JDIMENSION>(img.width);
    cinfo.image_height = static_cast<JDIMENSION>(img.height);
    cinfo.input_components = 3;
    cinfo.in_color_space = JCS_RGB;
    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, quality, TRUE);
    cinfo.dct_method = JDCT_ISLOW;
    jpeg_start_compress(&cinfo, TRUE);

    ExifMetadata exif = meta;
    exif.width = img.width;
    exif.height = img.height;
    const auto app1 = service::camera_backend::build_exif_app1(exif);
    if (!app1.empty() && app1.size() <= 65533) {
        jpeg_write_marker(&cinfo, JPEG_APP0 + 1, app1.data(), static_cast<unsigned int>(app1.size()));
    }

    while (cinfo.next_scanline < cinfo.image_height) {
        JSAMPROW row = const_cast<JSAMPROW>(img.row(static_cast<int>(cinfo.next_scanline)));
        jpeg_write_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    // On the card before it counts as saved: without the fsync a power cut in the next half
    // minute leaves an empty file.
    bool written = std::fflush(file) == 0 && ::fsync(::fileno(file)) == 0;
    written = std::fclose(file) == 0 && written;
    if (!written) {
        fs::remove(temp, ec);
        set_error(error, "write failed (disk full?)");
        return false;
    }
    fs::rename(temp, path, ec);
    if (ec) {
        set_error(error, "rename failed: " + ec.message());
        std::error_code ignored;
        fs::remove(temp, ignored);
        return false;
    }
    const int dir = ::open(fs::path(path).parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir >= 0) {
        ::fsync(dir);  // and its name
        ::close(dir);
    }
    return true;
}

bool finish(RgbImage& canvas, const FrameLayout& layout, const Recipe& recipe, const ExifMetadata& meta_in,
            const std::string& path, std::string* error, Clock::time_point started) {
    // The look goes first in the Exif user comment, so the photo view can show it later.
    ExifMetadata meta = meta_in;
    meta.user_comment = "look=" + recipe.look_name +
                        (recipe.lut && recipe.strength != 100 ? "\nstrength=" + std::to_string(recipe.strength) : "") + (meta.user_comment.empty() ? "" : "\n" + meta.user_comment);
    const auto t_frame = Clock::now();
    if (!draw_watermark(recipe.watermark, caption_for(meta, recipe.look_name), layout, canvas)) {
        LOG_WARN("watermark text skipped: no font");
    }
    const auto t_encode = Clock::now();
    const long frame_ms = ms_since(t_frame);
    const bool ok = write_jpeg(path, canvas, recipe.jpeg_quality, meta, error);
    LOG_INFO("developed {}x{} look={} frame={} in {} ms (develop {}, frame {}, jpeg {}) -> {}", canvas.width,
             canvas.height, recipe.look_name, watermark_id(recipe.watermark), ms_since(started),
             static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(t_frame - started).count()),
             frame_ms, ms_since(t_encode), ok ? path : std::string("FAILED"));
    return ok;
}

} // namespace

PhotoCaption caption_for(const ExifMetadata& meta, const std::string& look_name) {
    PhotoCaption c;
    c.title = "CardputerZero";
    c.subtitle = look_name == "Original" ? std::string() : look_name;

    // IMX219: 2.85 mm on a 4.6 mm-diagonal (1/4") sensor = 27 mm in 35 mm terms.
    std::vector<std::string> parts;
    if (meta.focal_length_mm_x100) {
        const double eq = *meta.focal_length_mm_x100 / 100.0 * (43.27 / 4.6);
        parts.push_back(std::to_string(static_cast<int>(std::lround(eq))) + "mm");
    }
    if (meta.f_number_x100) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "f/%.1f", *meta.f_number_x100 / 100.0);
        parts.emplace_back(buf);
    }
    if (meta.exposure_time_us) {
        auto s = format_shutter(*meta.exposure_time_us);
        if (!s.empty()) parts.push_back(s);
    }
    if (meta.iso_speed && *meta.iso_speed > 0) parts.push_back("ISO " + std::to_string(*meta.iso_speed));
    for (const auto& p : parts) {
        if (!c.exposure.empty()) c.exposure += "  ";
        c.exposure += p;
    }

    // Exif "yyyy:MM:dd HH:mm:ss" -> "2026.11.20 18:45"
    const std::string& d = meta.date_time_original;
    if (d.size() >= 16) {
        std::string date = d.substr(0, 10);
        std::replace(date.begin(), date.end(), ':', '.');
        c.date = date + " " + d.substr(11, 5);
    }
    return c;
}

bool develop_yuv420(const uint8_t* yuv, int w, int h, int stride, const Recipe& recipe, ExifMetadata meta,
                    const std::string& path, std::string* error) {
    const auto started = Clock::now();
    if (!yuv || w < 2 || h < 2 || stride < w) {
        set_error(error, "bad YUV frame");
        return false;
    }
    // Portrait shots are turned here, pixel by pixel as they are converted, so no second
    // full-size buffer is needed; the frame is then laid out around the upright photo.
    const Rotation rot = recipe.rotation;
    const bool sideways = rot == Rotation::Ccw90 || rot == Rotation::Cw90;
    const int pw = sideways ? h : w, ph = sideways ? w : h;
    const FrameLayout layout = frame_layout(recipe.watermark, pw, ph);
    RgbImage canvas = make_canvas(layout);
    const int fit_w = std::min(pw, canvas.width - layout.photo_x);
    const int fit_h = std::min(ph, canvas.height - layout.photo_y);

    const uint8_t* y_plane = yuv;
    const uint8_t* u_plane = yuv + static_cast<size_t>(stride) * h;
    const int c_stride = stride / 2;
    const uint8_t* v_plane = u_plane + static_cast<size_t>(c_stride) * (h / 2);
    const Lut* lut = recipe.lut && recipe.lut->valid() ? recipe.lut.get() : nullptr;

    // Where source pixel (x, y) lands in the upright photo.
    auto place = [&](int x, int y, int& dx, int& dy) {
        switch (rot) {
            case Rotation::Ccw90: dx = y; dy = w - 1 - x; break;  // the right edge becomes the top
            case Rotation::Cw90: dx = h - 1 - y; dy = x; break;   // the left edge becomes the top
            case Rotation::Half: dx = w - 1 - x; dy = h - 1 - y; break;
            default: dx = x; dy = y; break;
        }
    };
    auto convert = [&](int x, int y) {
        int dx, dy;
        place(x, y, dx, dy);
        if (dx >= fit_w || dy >= fit_h) return;
        uint8_t* out = canvas.row(dy + layout.photo_y) + (layout.photo_x + dx) * 3;
        const int yy = y_plane[static_cast<size_t>(y) * stride + x] << 16;
        const size_t c = static_cast<size_t>(y / 2) * c_stride + (x >> 1);
        const int u = u_plane[c] - 128, v = v_plane[c] - 128;
        // JFIF: R = Y + 1.402 V, G = Y - 0.344136 U - 0.714136 V, B = Y + 1.772 U (16.16 fixed)
        out[0] = clamp8((yy + 91881 * v + 32768) >> 16);
        out[1] = clamp8((yy - 22554 * u - 46802 * v + 32768) >> 16);
        out[2] = clamp8((yy + 116130 * u + 32768) >> 16);
    };
    // Bands of 16 source rows, one band per task. Turned 90 degrees, a source row becomes a
    // destination column, so within a band the walk goes column by column: the 16 pixels of
    // one source column land side by side in one destination row instead of 16 rows apart.
    constexpr int kBand = 16;
    parallel_rows((h + kBand - 1) / kBand, [&](int begin, int end) {
        for (int b = begin; b < end; ++b) {
            const int y0 = b * kBand, y1 = std::min(h, y0 + kBand);
            if (sideways) {
                for (int x = 0; x < w; ++x)
                    for (int y = y0; y < y1; ++y) convert(x, y);
            } else {
                for (int y = y0; y < y1; ++y)
                    for (int x = 0; x < w; ++x) convert(x, y);
            }
        }
    });
    if (lut) {
        parallel_rows(fit_h, [&](int begin, int end) {
            for (int y = begin; y < end; ++y) {
                apply_lut(*lut, canvas.row(y + layout.photo_y) + layout.photo_x * 3, static_cast<size_t>(fit_w));
            }
        });
    }
    return finish(canvas, layout, recipe, meta, path, error, started);
}

RgbImage rotated(const RgbImage& img, Rotation rotation) {
    if (rotation == Rotation::None) return img;
    const bool sideways = rotation == Rotation::Ccw90 || rotation == Rotation::Cw90;
    const int w = img.width, h = img.height;
    RgbImage out(sideways ? h : w, sideways ? w : h);
    for (int y = 0; y < h; ++y) {
        const uint8_t* src = img.row(y);
        for (int x = 0; x < w; ++x, src += 3) {
            int dx, dy;
            switch (rotation) {
                case Rotation::Ccw90: dx = y; dy = w - 1 - x; break;
                case Rotation::Cw90: dx = h - 1 - y; dy = x; break;
                default: dx = w - 1 - x; dy = h - 1 - y; break;
            }
            uint8_t* d = out.row(dy) + dx * 3;
            d[0] = src[0];
            d[1] = src[1];
            d[2] = src[2];
        }
    }
    return out;
}

bool develop_rgb(const RgbImage& photo_in, const Recipe& recipe, ExifMetadata meta, const std::string& path,
                 std::string* error) {
    const auto started = Clock::now();
    const RgbImage turned = recipe.rotation == Rotation::None ? RgbImage() : rotated(photo_in, recipe.rotation);
    const RgbImage& photo = recipe.rotation == Rotation::None ? photo_in : turned;
    if (!photo.valid()) {
        set_error(error, "empty photo");
        return false;
    }
    const FrameLayout layout = frame_layout(recipe.watermark, photo.width, photo.height);
    RgbImage canvas = make_canvas(layout);
    const int out_w = std::min(photo.width, canvas.width - layout.photo_x);
    const int out_h = std::min(photo.height, canvas.height - layout.photo_y);
    const Lut* lut = recipe.lut && recipe.lut->valid() ? recipe.lut.get() : nullptr;
    parallel_rows(out_h, [&](int begin, int end) {
        for (int y = begin; y < end; ++y) {
            uint8_t* out = canvas.row(y + layout.photo_y) + layout.photo_x * 3;
            std::copy_n(photo.row(y), static_cast<size_t>(out_w) * 3, out);
            if (lut) apply_lut(*lut, out, static_cast<size_t>(out_w));
        }
    });
    return finish(canvas, layout, recipe, meta, path, error, started);
}

namespace {

bool decode_impl(const std::string& path, int max_w, int max_h, RgbImage& out) {
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    jpeg_decompress_struct cinfo{};
    JpegErrorManager jerr{};
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpeg_error_exit;
    if (setjmp(jerr.jump)) {
        jpeg_destroy_decompress(&cinfo);
        std::fclose(file);
        return false;
    }
    jpeg_create_decompress(&cinfo);
    jpeg_stdio_src(&cinfo, file);
    jpeg_read_header(&cinfo, TRUE);
    cinfo.out_color_space = JCS_RGB;
    if (max_w > 0 && max_h > 0) {
        // Largest libjpeg scale (1/1..1/8) that still covers the target box.
        unsigned denom = 1;
        while (denom < 8 && cinfo.image_width / (denom * 2) >= static_cast<unsigned>(max_w) &&
               cinfo.image_height / (denom * 2) >= static_cast<unsigned>(max_h)) {
            denom *= 2;
        }
        cinfo.scale_num = 1;
        cinfo.scale_denom = denom;
        cinfo.dct_method = JDCT_IFAST;
        cinfo.do_fancy_upsampling = FALSE;
    }
    jpeg_start_decompress(&cinfo);
    out = RgbImage(static_cast<int>(cinfo.output_width), static_cast<int>(cinfo.output_height));
    while (cinfo.output_scanline < cinfo.output_height) {
        JSAMPROW row = out.row(static_cast<int>(cinfo.output_scanline));
        jpeg_read_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    std::fclose(file);
    return true;
}

} // namespace

std::string look_of(const ExifMetadata& meta) {
    const std::string& c = meta.user_comment;
    if (c.rfind("look=", 0) != 0) return {};
    return c.substr(5, c.find('\n') == std::string::npos ? std::string::npos : c.find('\n') - 5);
}

bool decode_jpeg_scaled(const std::string& path, int max_w, int max_h, RgbImage& out) {
    return decode_impl(path, max_w, max_h, out);
}

bool decode_jpeg(const std::string& path, RgbImage& out) { return decode_impl(path, 0, 0, out); }

void resize_box(const RgbImage& src, RgbImage& dst, int dst_w, int dst_h) {
    dst = RgbImage(dst_w, dst_h);
    if (!src.valid() || dst_w <= 0 || dst_h <= 0) return;
    for (int y = 0; y < dst_h; ++y) {
        const int y0 = y * src.height / dst_h;
        const int y1 = std::max(y0 + 1, (y + 1) * src.height / dst_h);
        uint8_t* out = dst.row(y);
        for (int x = 0; x < dst_w; ++x) {
            const int x0 = x * src.width / dst_w;
            const int x1 = std::max(x0 + 1, (x + 1) * src.width / dst_w);
            uint32_t r = 0, g = 0, b = 0, n = 0;
            for (int sy = y0; sy < y1; ++sy) {
                const uint8_t* p = src.row(sy) + x0 * 3;
                for (int sx = x0; sx < x1; ++sx, p += 3) {
                    r += p[0];
                    g += p[1];
                    b += p[2];
                    ++n;
                }
            }
            out[x * 3] = static_cast<uint8_t>(r / n);
            out[x * 3 + 1] = static_cast<uint8_t>(g / n);
            out[x * 3 + 2] = static_cast<uint8_t>(b / n);
        }
    }
}

} // namespace photo
