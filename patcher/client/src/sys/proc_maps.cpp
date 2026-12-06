#include "sys/proc_maps.h"

#if !defined(_WIN32)

#include <cstdio>

namespace csgopatch {

std::vector<MapRegion> read_proc_maps() {
    std::vector<MapRegion> regions;

    std::FILE* f = std::fopen("/proc/self/maps", "r");
    if (f == nullptr) return regions;

    // Each line: start-end perms offset dev inode [path]
    // e.g. "f5a00000-f5b2c000 r-xp 00000000 08:01 1234  /path/engine_client.so"
    char line[4096];
    while (std::fgets(line, sizeof(line), f) != nullptr) {
        unsigned long long start = 0, end = 0;
        char perms[8] = {0};
        int path_off = 0;
        if (std::sscanf(line, "%llx-%llx %7s %*x %*x:%*x %*u %n",
                        &start, &end, perms, &path_off) < 3) {
            continue;
        }

        MapRegion region;
        region.start = static_cast<std::uintptr_t>(start);
        region.end = static_cast<std::uintptr_t>(end);
        region.readable = perms[0] == 'r';
        region.writable = perms[1] == 'w';
        region.executable = perms[2] == 'x';

        // Path is whatever follows the matched prefix, trimmed of whitespace.
        const char* p = line + path_off;
        while (*p == ' ' || *p == '\t') ++p;
        std::string path = p;
        while (!path.empty() && (path.back() == '\n' || path.back() == '\r' ||
                                 path.back() == ' ' || path.back() == '\t')) {
            path.pop_back();
        }
        region.path = std::move(path);

        regions.push_back(std::move(region));
    }

    std::fclose(f);
    return regions;
}

const MapRegion* region_of(const std::vector<MapRegion>& regions, std::uintptr_t address) {
    for (const MapRegion& region : regions) {
        if (address >= region.start && address < region.end) return &region;
    }
    return nullptr;
}

}  // namespace csgopatch

#endif  // !_WIN32
