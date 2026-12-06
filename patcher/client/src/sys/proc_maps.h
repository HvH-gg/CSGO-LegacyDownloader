#pragma once

#if !defined(_WIN32)

#include <cstdint>
#include <string>
#include <vector>

namespace csgopatch {

/// One line of /proc/self/maps: a mapped virtual-memory region.
struct MapRegion {
    std::uintptr_t start = 0;
    std::uintptr_t end = 0;
    bool readable = false;
    bool writable = false;
    bool executable = false;
    std::string path;  // backing file, empty for anonymous maps
};

/// Parses /proc/self/maps. Returns an empty vector on failure.
[[nodiscard]] std::vector<MapRegion> read_proc_maps();

/// Returns the region that contains `address`, or nullptr if none does.
/// The result points into `regions` and is valid for its lifetime.
[[nodiscard]] const MapRegion* region_of(const std::vector<MapRegion>& regions,
                                         std::uintptr_t address);

}  // namespace csgopatch

#endif  // !_WIN32
