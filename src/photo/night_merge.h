#pragma once

#include <cstdint>
#include <vector>

namespace photo {

/// What the merge did, for the log and the tests.
struct NightStats {
    int reference{0};              // index of the sharpest frame, which the others are aligned to
    float max_shift{0};            // largest displacement found, in pixels
    float used{0};                 // frames averaged per pixel, mean over the photo
    float lift{0};                 // how much the merge brightened, in stops
    long ms{0};
};

/// Night mode's brightening, for what the sensor could not reach: up to 1.5 stops at EV 0, more or
/// less with EV, and none when the scene is already as bright as the EV setting asks for.
/// `mean_linear` is the mean brightness in linear light, 0..1.
float night_lift_stops(float mean_linear, float ev);
/// The brightening curve on a gamma-encoded value 0..1. Black and white stay put.
float night_lift(float v, float stops);
float srgb_to_linear(float v);

/// Night mode: several frames of the same scene, taken in a row with the same exposure, aligned
/// to the sharpest one and averaged. Places that moved between frames keep fewer frames (down to
/// the reference alone), so they are noisier but not doubled.
///
/// Each frame is contiguous YUV 4:2:0 (stride, then stride/2 chroma rows). The result has the same
/// layout. Returns an empty vector if the frames do not fit the dimensions.
std::vector<uint8_t> merge_night(const std::vector<std::vector<uint8_t>>& frames, int width, int height, int stride,
                                 float ev, NightStats* stats = nullptr);

} // namespace photo
