#pragma once

#include "lut.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace photo {

struct LookInfo {
    const char* id;    // LUT file stem in <assets>/luts/, empty for Original
    const char* name;  // shown in the app and printed on the watermark
    const char* group;
};

/// Original first, then Phim Thô's 24 Picks in its order.
const std::vector<LookInfo>& all_looks();

/// The looks whose LUT file is installed, Original always included, and their LUTs on demand.
class LookLibrary {
public:
    explicit LookLibrary(std::vector<std::filesystem::path> lut_dirs);

    size_t count() const { return looks_.size(); }
    const LookInfo& info(size_t index) const { return looks_.at(index); }
    /// Index of the look with this id, or 0 (Original).
    size_t index_of(const std::string& id) const;
    /// Number of picks that are installed (not counting Original).
    size_t installed_picks() const { return looks_.empty() ? 0 : looks_.size() - 1; }

    /// The decoded LUT, or null for Original / a file that failed to load.
    /// Keeps the most recent few decoded.
    std::shared_ptr<const Lut> lut(size_t index);

private:
    std::filesystem::path file_for(const LookInfo& look) const;

    std::vector<std::filesystem::path> dirs_;
    std::vector<LookInfo> looks_;
    struct Cached {
        std::string id;
        std::shared_ptr<const Lut> lut;
    };
    std::vector<Cached> cache_;
};

} // namespace photo
