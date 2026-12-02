#include "looks.h"

#include "logger.h"

#include <algorithm>
#include <system_error>

namespace photo {

const std::vector<LookInfo>& all_looks() {
    // Phim Thô's 24 Picks with their brand-free names, in LUTPicks.swift's order (tone/mood:
    // balanced -> warm -> editorial -> cool -> black & white). Ids are the LUT file stems:
    // the look name, lower-case (Phim Thô's own files carry the original source ids).
    static const std::vector<LookInfo> looks = {
        {"", "Original", ""},
        {"p100f", "P100F", "Balanced & vivid"},
        {"nc160", "NC160", "Balanced & vivid"},
        {"serenity", "Serenity", "Balanced & vivid"},
        {"positive", "Positive", "Balanced & vivid"},
        {"vivid", "Vivid", "Balanced & vivid"},
        {"p160", "P160", "Warm & golden"},
        {"c50d", "C50D", "Warm & golden"},
        {"warm", "Warm", "Warm & golden"},
        {"negative", "Negative", "Warm & golden"},
        {"amber", "Amber", "Warm & golden"},
        {"warm-amber", "Warm Amber", "Warm & golden"},
        {"blass", "Blass", "Warm & golden"},
        {"kc64", "KC64", "Warm & golden"},
        {"chrome", "Chrome", "Editorial & cinema"},
        {"chrome-ii", "Chrome II", "Editorial & cinema"},
        {"negative-hc", "Negative HC", "Editorial & cinema"},
        {"cinema", "Cinema", "Editorial & cinema"},
        {"french", "French", "Editorial & cinema"},
        {"bleach", "Bleach", "Editorial & cinema"},
        {"c800t", "C800T", "Cool & night"},
        {"d400", "D400", "Black & white"},
        {"mono", "Mono", "Black & white"},
        {"mono-hc", "Mono HC", "Black & white"},
        {"sepia", "Sepia", "Black & white"},
    };
    return looks;
}

LookLibrary::LookLibrary(std::vector<std::filesystem::path> lut_dirs) : dirs_(std::move(lut_dirs)) {
    for (const auto& look : all_looks()) {
        if (look.id[0] == '\0' || !file_for(look).empty()) {
            looks_.push_back(look);
        } else {
            LOG_WARN("look not installed: {} ({})", look.name, look.id);
        }
    }
    LOG_INFO("looks installed: {} of {}", installed_picks(), all_looks().size() - 1);
}

std::filesystem::path LookLibrary::file_for(const LookInfo& look) const {
    std::error_code ec;
    for (const auto& dir : dirs_) {
        auto path = dir / (std::string(look.id) + ".png");
        if (std::filesystem::is_regular_file(path, ec)) {
            return path;
        }
    }
    return {};
}

size_t LookLibrary::index_of(const std::string& id) const {
    for (size_t i = 0; i < looks_.size(); ++i) {
        if (id == looks_[i].id) {
            return i;
        }
    }
    return 0;
}

std::shared_ptr<const Lut> LookLibrary::lut(size_t index) {
    if (index >= looks_.size() || looks_[index].id[0] == '\0') {
        return nullptr;
    }
    const std::string id = looks_[index].id;
    auto hit = std::find_if(cache_.begin(), cache_.end(), [&](const Cached& c) { return c.id == id; });
    if (hit != cache_.end()) {
        Cached entry = *hit;
        cache_.erase(hit);
        cache_.insert(cache_.begin(), entry);  // most recent first
        return entry.lut;
    }

    auto lut = std::make_shared<Lut>();
    std::string error;
    if (!load_lut_png(file_for(looks_[index]).string(), *lut, &error)) {
        LOG_ERROR("LUT {} failed: {}", id, error);
        return nullptr;
    }
    // A 64^3 LUT is 1.5 MB as 16-bit; keep three (current and its neighbours).
    constexpr size_t kCacheSize = 3;
    cache_.insert(cache_.begin(), Cached{id, lut});
    if (cache_.size() > kCacheSize) {
        cache_.resize(kCacheSize);
    }
    return lut;
}

} // namespace photo
