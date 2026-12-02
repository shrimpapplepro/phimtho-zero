#include "night_merge.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <thread>

namespace photo {
namespace {

constexpr int kBlock = 8;         // motion is judged, and frames are shifted, per 8x8 luma block
constexpr int kTile = 64;         // alignment tiles, in half-resolution pixels
constexpr int kBuckets = 16;      // brightness buckets of the noise estimate
constexpr float kMaxFloor = 14.0f;  // no real noise floor is higher; keeps a badly shaken burst from averaging

template <typename Fn>
void parallel(int count, Fn fn) {
    const int n = std::clamp(static_cast<int>(std::thread::hardware_concurrency()), 1, 4);
    const int step = (count + n - 1) / n;
    std::vector<std::thread> workers;
    for (int t = 1; t < n; ++t) {
        const int begin = t * step, end = std::min(count, begin + step);
        if (begin < end) workers.emplace_back([=, &fn] { fn(begin, end); });
    }
    fn(0, std::min(count, step));
    for (auto& w : workers) w.join();
}

struct Plane {
    int w{0}, h{0};
    std::vector<uint8_t> px;
    const uint8_t* row(int y) const { return px.data() + static_cast<size_t>(y) * w; }
};

Plane halve(const uint8_t* src, int w, int h, int stride) {
    Plane out{w / 2, h / 2, {}};
    out.px.resize(static_cast<size_t>(out.w) * out.h);
    for (int y = 0; y < out.h; ++y) {
        const uint8_t* a = src + static_cast<size_t>(2 * y) * stride;
        const uint8_t* b = a + stride;
        uint8_t* d = out.px.data() + static_cast<size_t>(y) * out.w;
        for (int x = 0; x < out.w; ++x) d[x] = static_cast<uint8_t>((a[2 * x] + a[2 * x + 1] + b[2 * x] + b[2 * x + 1] + 2) >> 2);
    }
    return out;
}

/// Luma at 1/2, 1/4 and 1/8 size.
using Pyramid = std::array<Plane, 3>;

Pyramid make_pyramid(const uint8_t* y, int w, int h, int stride) {
    Pyramid p;
    p[0] = halve(y, w, h, stride);
    p[1] = halve(p[0].px.data(), p[0].w, p[0].h, p[0].w);
    p[2] = halve(p[1].px.data(), p[1].w, p[1].h, p[1].w);
    return p;
}

/// Mean absolute difference of the rectangle against `b` shifted by (dx, dy), over the overlap.
float mad(const Plane& a, const Plane& b, int x0, int y0, int x1, int y1, int dx, int dy) {
    x0 = std::max(x0, -dx), y0 = std::max(y0, -dy);
    x1 = std::min({x1, a.w, b.w - dx}), y1 = std::min({y1, a.h, b.h - dy});
    if (x1 - x0 < 8 || y1 - y0 < 8) return std::numeric_limits<float>::max();
    uint32_t sum = 0;
    for (int y = y0; y < y1; ++y) {
        const uint8_t* p = a.row(y);
        const uint8_t* q = b.row(y + dy) + dx;
        for (int x = x0; x < x1; ++x) sum += static_cast<uint32_t>(std::abs(p[x] - q[x]));
    }
    return static_cast<float>(sum) / (static_cast<float>(x1 - x0) * (y1 - y0));
}

/// dx = x0 + xx * u + xy * v (and dy likewise), with u, v in [-1, 1] across the photo: a shift
/// plus the small turn and zoom a hand adds.
struct Motion {
    float dx[3]{0, 0, 0};
    float dy[3]{0, 0, 0};
    float at_x(float u, float v) const { return dx[0] + dx[1] * u + dx[2] * v; }
    float at_y(float u, float v) const { return dy[0] + dy[1] * u + dy[2] * v; }
};

bool solve3(double m[3][4], float out[3]) {
    for (int c = 0; c < 3; ++c) {
        int p = c;
        for (int r = c + 1; r < 3; ++r)
            if (std::abs(m[r][c]) > std::abs(m[p][c])) p = r;
        if (std::abs(m[p][c]) < 1e-9) return false;
        std::swap_ranges(m[c], m[c] + 4, m[p]);
        for (int r = 0; r < 3; ++r) {
            if (r == c) continue;
            const double f = m[r][c] / m[c][c];
            for (int k = c; k < 4; ++k) m[r][k] -= f * m[c][k];
        }
    }
    for (int i = 0; i < 3; ++i) out[i] = static_cast<float>(m[i][3] / m[i][i]);
    return true;
}

Motion estimate_motion(const Pyramid& ref, const Pyramid& img) {
    // The shift of the whole picture: up to 64 px at 1/8 size, then refined at 1/4 and 1/2.
    int gx = 0, gy = 0;
    for (int level = 2; level >= 0; --level) {
        const int radius = level == 2 ? 8 : 2;
        const int cx = level == 2 ? 0 : gx * 2, cy = level == 2 ? 0 : gy * 2;
        float best = std::numeric_limits<float>::max();
        for (int dy = cy - radius; dy <= cy + radius; ++dy) {
            for (int dx = cx - radius; dx <= cx + radius; ++dx) {
                const float s = mad(ref[level], img[level], 0, 0, ref[level].w, ref[level].h, dx, dy);
                if (s < best) best = s, gx = dx, gy = dy;
            }
        }
    }

    // Tiles at half size around that shift. How sharply a tile's match worsens one step away says
    // how much it can be trusted: flat areas match anywhere.
    struct Tile {
        float u, v, dx, dy, trust;
    };
    std::vector<Tile> tiles;
    const Plane& a = ref[0];
    constexpr int kR = 4;
    for (int ty = 0; ty + kTile <= a.h; ty += kTile) {
        for (int tx = 0; tx + kTile <= a.w; tx += kTile) {
            float s[2 * kR + 1][2 * kR + 1];
            int bx = 0, by = 0;
            for (int j = 0; j <= 2 * kR; ++j)
                for (int i = 0; i <= 2 * kR; ++i) {
                    s[j][i] = mad(a, img[0], tx, ty, tx + kTile, ty + kTile, gx + i - kR, gy + j - kR);
                    if (s[j][i] < s[by][bx]) bx = i, by = j;
                }
            if (bx == 0 || by == 0 || bx == 2 * kR || by == 2 * kR) continue;
            const float m = s[by][bx], l = s[by][bx - 1], r = s[by][bx + 1], t = s[by - 1][bx], b = s[by + 1][bx];
            const float cx = l + r - 2 * m, cy = t + b - 2 * m;
            const float trust = std::min(cx, cy) / (m + 0.5f);
            if (!(trust > 0.05f) || cx > 1e6f || cy > 1e6f) continue;
            const float fx = static_cast<float>(gx + bx - kR) + 0.5f * (l - r) / cx;
            const float fy = static_cast<float>(gy + by - kR) + 0.5f * (t - b) / cy;
            tiles.push_back({2.0f * (tx + kTile / 2) / a.w - 1, 2.0f * (ty + kTile / 2) / a.h - 1, 2 * fx, 2 * fy,
                             std::min(trust, 1.0f)});
        }
    }

    Motion motion;
    motion.dx[0] = 2.0f * gx;
    motion.dy[0] = 2.0f * gy;
    if (tiles.size() < 8) return motion;
    // Least squares, reweighted so that tiles on moving things lose their say.
    for (int pass = 0; pass < 6; ++pass) {
        double mx[3][4] = {}, my[3][4] = {};
        for (const auto& t : tiles) {
            const float ex = t.dx - motion.at_x(t.u, t.v), ey = t.dy - motion.at_y(t.u, t.v);
            const double w = t.trust / (1.0 + (ex * ex + ey * ey) / 2.0);
            const double basis[3] = {1, t.u, t.v};
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) {
                    mx[r][c] += w * basis[r] * basis[c];
                    my[r][c] += w * basis[r] * basis[c];
                }
                mx[r][3] += w * basis[r] * t.dx;
                my[r][3] += w * basis[r] * t.dy;
            }
        }
        // A light pull towards "no turn, no zoom", for when few tiles carry detail.
        for (int r = 1; r < 3; ++r) mx[r][r] += 0.05, my[r][r] += 0.05;
        Motion next;
        if (!solve3(mx, next.dx) || !solve3(my, next.dy)) break;
        motion = next;
    }
    return motion;
}

struct Aligned {
    std::vector<int16_t> dx, dy;     // per block
    std::vector<uint8_t> weight;     // per block, 0..64
};

/// How far each block of `img` (shifted into place) is from the reference, and from that how much
/// of it to use. The noise of two static frames sets the scale, per brightness.
Aligned align_frame(const uint8_t* ref, const uint8_t* img, const Motion& motion, int w, int h, int stride, int bw,
                    int bh, float& max_shift) {
    Aligned out;
    const size_t n = static_cast<size_t>(bw) * bh;
    out.dx.resize(n);
    out.dy.resize(n);
    out.weight.assign(n, 0);
    std::vector<float> diff(n, -1.0f), shift(n, 0.0f);
    std::vector<uint8_t> bucket(n, 0);

    parallel(bh, [&](int begin, int end) {
        for (int by = begin; by < end; ++by) {
            for (int bx = 0; bx < bw; ++bx) {
                const size_t i = static_cast<size_t>(by) * bw + bx;
                const float u = 2.0f * (bx * kBlock + kBlock / 2) / w - 1, v = 2.0f * (by * kBlock + kBlock / 2) / h - 1;
                const int dx = static_cast<int>(std::lround(motion.at_x(u, v)));
                const int dy = static_cast<int>(std::lround(motion.at_y(u, v)));
                out.dx[i] = static_cast<int16_t>(dx);
                out.dy[i] = static_cast<int16_t>(dy);
                const int x0 = bx * kBlock, y0 = by * kBlock;
                const int x1 = std::min(w, x0 + kBlock), y1 = std::min(h, y0 + kBlock);
                if (x0 + dx < 0 || y0 + dy < 0 || x1 + dx > w || y1 + dy > h) continue;  // fell off the edge
                int sum_abs = 0, sum = 0, level = 0;
                for (int y = y0; y < y1; ++y) {
                    const uint8_t* p = ref + static_cast<size_t>(y) * stride;
                    const uint8_t* q = img + static_cast<size_t>(y + dy) * stride + dx;
                    for (int x = x0; x < x1; ++x) {
                        const int d = p[x] - q[x];
                        sum += d;
                        sum_abs += std::abs(d);
                        level += p[x] + q[x];
                    }
                }
                const int count = (x1 - x0) * (y1 - y0);
                diff[i] = static_cast<float>(sum_abs) / count;
                shift[i] = std::abs(static_cast<float>(sum)) / count;
                bucket[i] = static_cast<uint8_t>(std::min(kBuckets - 1, level / (2 * count) * kBuckets / 256));
            }
        }
    });

    std::array<std::vector<float>, kBuckets> samples;
    for (size_t i = 0; i < n; ++i)
        if (diff[i] >= 0) samples[bucket[i]].push_back(diff[i]);
    std::array<float, kBuckets> floor{};
    float last = 2.0f;
    for (int b = 0; b < kBuckets; ++b) {
        auto& s = samples[b];
        if (s.size() >= 50) {
            const auto mid = s.begin() + static_cast<long>(s.size() * 2 / 5);
            std::nth_element(s.begin(), mid, s.end());
            last = std::clamp(*mid, 0.7f, kMaxFloor);
        }
        floor[b] = last;  // too few blocks this bright: borrow the neighbour's
    }

    auto ramp = [](float v, float full, float none) { return std::clamp((none - v) / (none - full), 0.0f, 1.0f); };
    std::vector<float> raw(n, 0.0f);
    for (size_t i = 0; i < n; ++i) {
        if (diff[i] < 0) continue;
        const float f = floor[bucket[i]];
        raw[i] = std::min(ramp(diff[i] / f, 1.6f, 2.4f), ramp(shift[i] / f, 0.7f, 1.4f));
    }
    // A moving thing's smooth inside can pass for static, so each block also looks at its neighbours.
    for (int by = 0; by < bh; ++by) {
        for (int bx = 0; bx < bw; ++bx) {
            const size_t i = static_cast<size_t>(by) * bw + bx;
            float sum = 0;
            int count = 0;
            for (int y = std::max(0, by - 1); y <= std::min(bh - 1, by + 1); ++y)
                for (int x = std::max(0, bx - 1); x <= std::min(bw - 1, bx + 1); ++x, ++count)
                    sum += raw[static_cast<size_t>(y) * bw + x];
            const float around = ramp(1.0f - sum / count, 0.3f, 0.7f);
            out.weight[i] = static_cast<uint8_t>(std::lround(64 * std::min(raw[i], around)));
            max_shift = std::max({max_shift, std::abs(static_cast<float>(out.dx[i])), std::abs(static_cast<float>(out.dy[i]))});
        }
    }
    return out;
}

/// Averages one plane and hands each finished row, in 1/16 levels, to `store`. `cell` is the block size in this plane's pixels, `sub` its subsampling.
template <typename Store>
void merge_plane(const std::vector<const uint8_t*>& src, const std::vector<Aligned>& aligned, int ref, int w, int h,
                 int stride, int cell, int sub, int bw, int bh, Store store) {
    parallel((h + cell - 1) / cell, [&](int begin, int end) {
        std::vector<uint32_t> sum(static_cast<size_t>(w)), total(static_cast<size_t>(w));
        std::vector<uint16_t> row(static_cast<size_t>(w));
        for (int y = begin * cell; y < std::min(h, end * cell); ++y) {
            const uint8_t* r = src[ref] + static_cast<size_t>(y) * stride;
            for (int x = 0; x < w; ++x) sum[x] = static_cast<uint32_t>(r[x]) * 64, total[x] = 64;
            const int by = std::min(bh - 1, y / cell);
            // Weights are interpolated between block centres, so no block edges show.
            const int fy = 2 * (y - by * cell) + 1 - cell;  // -(cell-1) .. cell-1, in half pixels
            const int ny = std::clamp(by + (fy < 0 ? -1 : 1), 0, bh - 1);
            const int wy = std::abs(fy);
            for (size_t f = 0; f < src.size(); ++f) {
                if (static_cast<int>(f) == ref) continue;
                const Aligned& a = aligned[f];
                const uint8_t* wr = a.weight.data() + static_cast<size_t>(by) * bw;
                const uint8_t* wn = a.weight.data() + static_cast<size_t>(ny) * bw;
                auto at = [&](int bx) { return wr[bx] * (2 * cell - wy) + wn[bx] * wy; };
                for (int bx = 0; bx < bw; ++bx) {
                    if (wr[bx] == 0) continue;  // off the edge, or moving: never let a neighbour bring it back
                    const size_t i = static_cast<size_t>(by) * bw + bx;
                    const int dx = a.dx[i] / sub, dy = a.dy[i] / sub;
                    const uint8_t* q = src[f] + static_cast<size_t>(y + dy) * stride + dx;
                    const int here = at(bx), left = at(std::max(0, bx - 1)), right = at(std::min(bw - 1, bx + 1));
                    const int x0 = bx * cell, x1 = std::min(w, x0 + cell);
                    for (int x = x0; x < x1; ++x) {
                        const int fx = 2 * (x - x0) + 1 - cell;
                        const int wx = std::abs(fx);
                        const uint32_t weight =
                            static_cast<uint32_t>(here * (2 * cell - wx) + (fx < 0 ? left : right) * wx) /
                            static_cast<uint32_t>(4 * cell * cell);
                        sum[x] += weight * q[x];
                        total[x] += weight;
                    }
                }
            }
            for (int x = 0; x < w; ++x) row[x] = static_cast<uint16_t>((sum[x] * 16 + total[x] / 2) / total[x]);
            store(y, row.data());
        }
    });
}

float linear_to_srgb(float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f; }

} // namespace

float srgb_to_linear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }

float night_lift_stops(float mean_linear, float ev) {
    const float wanted = std::log2(0.10f * std::exp2(ev) / std::max(mean_linear, 1e-4f));
    return std::clamp(wanted, 0.0f, std::clamp(1.5f + ev, 0.0f, 3.0f));
}

float night_lift(float v, float stops) {
    const float gain = std::exp2(stops), x = srgb_to_linear(v);
    return std::clamp(linear_to_srgb(gain * x / (1 + (gain - 1) * x)), 0.0f, 1.0f);
}

std::vector<uint8_t> merge_night(const std::vector<std::vector<uint8_t>>& frames, int w, int h, int stride,
                                 float ev, NightStats* stats) {
    const auto started = std::chrono::steady_clock::now();
    const size_t y_size = static_cast<size_t>(stride) * h;
    const size_t size = y_size + y_size / 2;
    if (frames.empty() || w < 256 || h < 256 || (w & 1) || (h & 1) || (stride & 1) || stride < w) return {};
    for (const auto& f : frames)
        if (f.size() < size) return {};

    const int count = static_cast<int>(frames.size());
    std::vector<Pyramid> pyramids(frames.size());
    std::vector<double> sharpness(frames.size(), 0);
    parallel(count, [&](int begin, int end) {
        for (int i = begin; i < end; ++i) {
            pyramids[i] = make_pyramid(frames[i].data(), w, h, stride);
            const Plane& p = pyramids[i][0];
            uint64_t s = 0;
            for (int y = 0; y + 2 < p.h; ++y) {
                const uint8_t* a = p.row(y);
                const uint8_t* b = p.row(y + 2);
                for (int x = 0; x + 2 < p.w; ++x) {
                    const int gx = a[x + 2] - a[x], gy = b[x] - a[x];
                    s += static_cast<uint64_t>(gx * gx + gy * gy);
                }
            }
            sharpness[i] = static_cast<double>(s);
        }
    });
    const int ref = static_cast<int>(std::max_element(sharpness.begin(), sharpness.end()) - sharpness.begin());

    // Brightness of the reference, at half size so its noise counts for less.
    double bright = 0;
    {
        std::array<float, 256> linear{};
        for (int i = 0; i < 256; ++i) linear[i] = srgb_to_linear(i / 255.0f);
        for (const uint8_t v : pyramids[ref][0].px) bright += linear[v];
        bright /= static_cast<double>(pyramids[ref][0].px.size());
    }
    const float stops = night_lift_stops(static_cast<float>(bright), ev);
    // Luma in 1/16 levels -> lifted luma; and, by lifted luma, how much the colour must grow with it.
    std::vector<uint8_t> lifted(255 * 16 + 1);
    std::array<float, 256> colour{};
    colour.fill(1.0f);
    if (stops > 0) {
        for (int i = 0; i <= 255 * 16; ++i) {
            const float v = static_cast<float>(i) / (255 * 16), out = night_lift(v, stops);
            lifted[i] = static_cast<uint8_t>(std::lround(255 * out));
            if (i >= 16) colour[lifted[i]] = out / v;
        }
        // Levels the table skips take their darker neighbour's value; near black, colour is mostly noise.
        for (int i = 1; i < 256; ++i)
            if (colour[i] == 1.0f && i < 255) colour[i] = colour[i - 1];
        for (int i = 0; i < 40; ++i) colour[i] = 1 + (colour[40] - 1) * i / 40;
    } else {
        for (int i = 0; i <= 255 * 16; ++i) lifted[i] = static_cast<uint8_t>((i + 8) / 16);
    }

    std::vector<Motion> motions(frames.size());
    parallel(count, [&](int begin, int end) {
        for (int i = begin; i < end; ++i)
            if (i != ref) motions[i] = estimate_motion(pyramids[ref], pyramids[i]);
    });
    pyramids.clear();
    pyramids.shrink_to_fit();

    const int bw = (w + kBlock - 1) / kBlock, bh = (h + kBlock - 1) / kBlock;
    float max_shift = 0;
    std::vector<Aligned> aligned(frames.size());
    for (int i = 0; i < count; ++i)
        if (i != ref)
            aligned[i] = align_frame(frames[ref].data(), frames[i].data(), motions[i], w, h, stride, bw, bh, max_shift);

    std::vector<uint8_t> out(size, 0);
    std::vector<const uint8_t*> planes(frames.size());
    for (int i = 0; i < count; ++i) planes[i] = frames[i].data();
    merge_plane(planes, aligned, ref, w, h, stride, kBlock, 1, bw, bh, [&](int y, const uint16_t* row) {
        uint8_t* d = out.data() + static_cast<size_t>(y) * stride;
        for (int x = 0; x < w; ++x) d[x] = lifted[row[x]];
    });
    for (int c = 0; c < 2; ++c) {
        const size_t offset = y_size + static_cast<size_t>(c) * (y_size / 4);
        for (int i = 0; i < count; ++i) planes[i] = frames[i].data() + offset;
        merge_plane(planes, aligned, ref, w / 2, h / 2, stride / 2, kBlock / 2, 2, bw, bh, [&](int y, const uint16_t* row) {
            uint8_t* d = out.data() + offset + static_cast<size_t>(y) * (stride / 2);
            const uint8_t* luma = out.data() + static_cast<size_t>(2 * y) * stride;
            for (int x = 0; x < w / 2; ++x) {
                const int level = (luma[2 * x] + luma[2 * x + 1] + luma[2 * x + stride] + luma[2 * x + stride + 1] + 2) / 4;
                const float c = 128 + (row[x] / 16.0f - 128) * colour[level];
                d[x] = static_cast<uint8_t>(std::clamp(c + 0.5f, 0.0f, 255.0f));
            }
        });
    }

    if (stats) {
        stats->reference = ref;
        stats->max_shift = max_shift;
        stats->lift = stops;
        double used = 0;
        for (int i = 0; i < count; ++i)
            for (const uint8_t v : aligned[i].weight) used += v / 64.0;
        stats->used = static_cast<float>(1 + used / (static_cast<double>(bw) * bh));
        stats->ms = static_cast<long>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count());
    }
    return out;
}

} // namespace photo
