// Develops a sample photo through every installed look and frame, so the pipeline can be
// checked on a desktop without the camera. Also round-trips the photo through YUV 4:2:0 to
// exercise the path the device uses.
//
//   develop_test <sample.jpg> <luts dir> <out dir> [font.ttf ...]
//
// macOS (Homebrew), from the repo root:
//   B=/opt/homebrew; clang++ -std=c++20 -O2 -DCAMERA_APP_SOFTWARE_VERSION='"test"' -Isrc/photo -Isrc/camera \
//     -Isrc/logger -I$B/include -I$B/include/freetype2 tools/develop_test.cpp src/photo/*.cpp \
//     src/camera/services/jpeg_metadata.cpp src/logger/logger.cpp -L$B/lib -lpng -ljpeg -lfreetype -lfmt \
//     -o dev/bin/develop_test

#include "looks.h"
#include "pipeline.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace photo;

static std::vector<uint8_t> to_yuv420(const RgbImage& img) {
    const int w = img.width & ~1, h = img.height & ~1;
    std::vector<uint8_t> yuv(static_cast<size_t>(w) * h * 3 / 2);
    uint8_t* Y = yuv.data();
    uint8_t* U = Y + static_cast<size_t>(w) * h;
    uint8_t* V = U + static_cast<size_t>(w / 2) * (h / 2);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const uint8_t* p = img.row(y) + x * 3;
            Y[y * w + x] = static_cast<uint8_t>(0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2] + 0.5);
        }
    }
    for (int y = 0; y < h / 2; ++y) {
        for (int x = 0; x < w / 2; ++x) {
            double r = 0, g = 0, b = 0;
            for (int dy = 0; dy < 2; ++dy)
                for (int dx = 0; dx < 2; ++dx) {
                    const uint8_t* p = img.row(2 * y + dy) + (2 * x + dx) * 3;
                    r += p[0]; g += p[1]; b += p[2];
                }
            r /= 4; g /= 4; b /= 4;
            const double u = -0.168736 * r - 0.331264 * g + 0.5 * b + 128;
            const double v = 0.5 * r - 0.418688 * g - 0.081312 * b + 128;
            U[y * (w / 2) + x] = static_cast<uint8_t>(std::min(255.0, std::max(0.0, u + 0.5)));
            V[y * (w / 2) + x] = static_cast<uint8_t>(std::min(255.0, std::max(0.0, v + 0.5)));
        }
    }
    return yuv;
}

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s sample.jpg luts_dir out_dir [fonts...]\n", argv[0]);
        return 2;
    }
    std::vector<std::string> fonts;
    for (int i = 4; i < argc; ++i) fonts.emplace_back(argv[i]);
    set_watermark_fonts(fonts, fonts);

    RgbImage sample;
    if (!decode_jpeg(argv[1], sample)) {
        std::fprintf(stderr, "cannot decode %s\n", argv[1]);
        return 1;
    }
    LookLibrary library({argv[2]});
    const std::string out = argv[3];

    ExifMetadata meta = service::camera_backend::make_default_exif_metadata(sample.width, sample.height);
    meta.date_time_original = "2026:11:20 18:45:12";
    meta.exposure_time_us = 8333;
    meta.iso_speed = 200;
    meta.f_number_x100 = 200;
    meta.focal_length_mm_x100 = 285;

    // Contact sheet: every look, small, no frame.
    RgbImage small;
    resize_box(sample, small, 410, 308);
    for (size_t i = 0; i < library.count(); ++i) {
        Recipe r;
        r.lut = library.lut(i);
        r.look_name = library.info(i).name;
        char name[64];
        std::snprintf(name, sizeof(name), "/look_%02zu.jpg", i);
        develop_rgb(small, r, meta, out + name);
    }

    // Each frame at full size, through the device's YUV path, with P160.
    const auto yuv = to_yuv420(sample);
    const size_t p160 = library.index_of("p160");
    for (int s = 0; s < static_cast<int>(WatermarkStyle::Count); ++s) {
        Recipe r;
        r.lut = library.lut(p160);
        r.look_name = library.info(p160).name;
        r.watermark = static_cast<WatermarkStyle>(s);
        std::string error;
        const auto t = std::chrono::steady_clock::now();
        const bool ok = develop_yuv420(yuv.data(), sample.width & ~1, sample.height & ~1, sample.width & ~1, r,
                                       meta, out + "/frame_" + watermark_id(r.watermark) + ".jpg", &error);
        std::printf("%-10s %s %lld ms %s\n", watermark_id(r.watermark), ok ? "ok" : "FAIL",
                    static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                               std::chrono::steady_clock::now() - t)
                                               .count()),
                    error.c_str());
    }
    // Rotation: the YUV path turns pixels while converting; it must agree with turning the
    // finished unrotated photo. Compared after JPEG, so allow a few levels of noise.
    {
        Recipe r;
        develop_yuv420(yuv.data(), sample.width & ~1, sample.height & ~1, sample.width & ~1, r, meta,
                       out + "/rot_none.jpg");
        RgbImage base;
        decode_jpeg(out + "/rot_none.jpg", base);
        const char* names[] = {"none", "ccw90", "half", "cw90"};
        for (int k = 1; k < 4; ++k) {
            r.rotation = static_cast<Rotation>(k);
            const std::string path = out + "/rot_" + names[k] + ".jpg";
            develop_yuv420(yuv.data(), sample.width & ~1, sample.height & ~1, sample.width & ~1, r, meta, path);
            RgbImage got;
            decode_jpeg(path, got);
            const RgbImage want = rotated(base, r.rotation);
            double diff = 0;
            bool same_size = got.width == want.width && got.height == want.height;
            if (same_size) {
                for (size_t i = 0; i < got.pixels.size(); i += 97) diff += std::abs(got.pixels[i] - want.pixels[i]);
                diff /= static_cast<double>(got.pixels.size() / 97);
            }
            std::printf("rotation %-5s %dx%d %s mean|diff|=%.2f\n", names[k], got.width, got.height,
                        same_size && diff < 4 ? "OK" : "MISMATCH", diff);
        }
        // Portrait with the bar: for a look at the frame layout.
        r.rotation = Rotation::Ccw90;
        r.watermark = WatermarkStyle::LightBar;
        r.look_name = "P160";
        r.lut = library.lut(library.index_of("p160"));
        develop_yuv420(yuv.data(), sample.width & ~1, sample.height & ~1, sample.width & ~1, r, meta,
                       out + "/portrait_lightbar.jpg");
    }
    return 0;
}
