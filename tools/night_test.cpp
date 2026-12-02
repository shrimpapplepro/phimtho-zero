// Merges a burst of raw YUV 4:2:0 frames with Night mode's merge, without the camera.
//   night_test <width> <height> <stride> <out.yuv> <ev> <frame.yuv>...
// macOS, from the repo root:
//   clang++ -std=c++20 -O2 -Isrc/photo tools/night_test.cpp src/photo/night_merge.cpp -o dev/bin/night_test
#include "night_merge.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>

int main(int argc, char** argv) {
    if (argc < 7) return 2;
    std::vector<std::vector<uint8_t>> frames;
    for (int i = 6; i < argc; ++i) {
        std::ifstream in(argv[i], std::ios::binary);
        frames.emplace_back(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    photo::NightStats s;
    const auto out = photo::merge_night(frames, std::atoi(argv[1]), std::atoi(argv[2]), std::atoi(argv[3]), static_cast<float>(std::atof(argv[5])), &s);
    if (out.empty()) return 1;
    std::ofstream(argv[4], std::ios::binary).write(reinterpret_cast<const char*>(out.data()), static_cast<long>(out.size()));
    std::printf("ref %d  max shift %.0f px  frames used %.2f of %zu  lift %.2f stops  %ld ms\n", s.reference, s.max_shift, s.used,
                frames.size(), s.lift, s.ms);
}
