// Phim Thô Zero: hooks into M5's camera backend, so the backend stays close to upstream.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "services/jpeg_metadata.h"

namespace service::camera_backend {

/// A full-resolution still as the ISP delivered it: upright, full-range YUV 4:2:0.
struct StillFrame {
  const uint8_t* yuv420{nullptr};
  int width{0};
  int height{0};
  int stride{0};
  std::string path;
  ExifMetadata metadata;
  /// Night mode: every frame of the burst, same layout as `yuv420` (which is the first of them).
  const std::vector<std::vector<uint8_t>>* burst{nullptr};
};

/// Night mode: the next stills are bursts of binned (1640x1232) frames instead of one full one.
constexpr unsigned int kNightFrames = 8;
void set_night_mode(bool on);
bool night_mode();

/// Replaces the backend's plain JPEG encode. Runs on the backend's encode thread and
/// returns whether the photo was saved at `path`.
using StillProcessor = std::function<bool(const StillFrame&)>;
void set_still_processor(StillProcessor processor);
bool run_still_processor(const StillFrame& frame, bool* handled);

/// Set by the backend when the still frame has been captured (the sensor is done; developing
/// follows). The UI shows "Hold still" until then.
void mark_still_exposed();
bool consume_still_exposed();

/// Longest still exposure in microseconds; a longer live-view exposure is traded for gain.
constexpr int32_t kMaxStillExposureUs = 16667;  // 1/60 s

/// The same for a Night frame, and how slow the viewfinder may get (15 fps) while Night is on.
/// 1/30 s is enough until the gain runs out.
constexpr int32_t kNightExposureUs    = 33333;
constexpr int32_t kMaxNightExposureUs = 66667;

/// Exposure compensation in EV, applied to preview and still requests.
void set_exposure_value(float ev);
float exposure_value();

}  // namespace service::camera_backend
