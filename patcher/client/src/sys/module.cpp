#include "sys/module.h"

#if defined(_WIN32)

#include <windows.h>
#include <psapi.h>

namespace csgopatch {

CodeSpan module_image(const wchar_t* module_name) {
    const HMODULE module = GetModuleHandleW(module_name);
    if (module == nullptr) return {};

    MODULEINFO info{};
    if (!GetModuleInformation(GetCurrentProcess(), module, &info, sizeof(info))) return {};

    return CodeSpan{reinterpret_cast<std::uint8_t*>(info.lpBaseOfDll), info.SizeOfImage};
}

bool wait_for_module(const wchar_t* module_name, unsigned timeout_ms, unsigned poll_ms) {
    const unsigned steps = poll_ms ? (timeout_ms / poll_ms) + 1 : 1;
    for (unsigned i = 0; i < steps; ++i) {
        if (GetModuleHandleW(module_name) != nullptr) return true;
        Sleep(poll_ms);
    }
    return GetModuleHandleW(module_name) != nullptr;
}

CodeSpan engine_module_image() {
    // Both the client and the Windows dedicated server load the engine as
    // engine.dll.
    return module_image(L"engine.dll");
}

}  // namespace csgopatch

#else  // POSIX (Linux dedicated server)

#include "sys/proc_maps.h"

#include <string>

namespace csgopatch {
namespace {

bool ends_with(const std::string& s, const char* suffix) {
    const std::string suf = suffix;
    return s.size() >= suf.size() && s.compare(s.size() - suf.size(), suf.size(), suf) == 0;
}

// The dedicated-server engine library has carried a few names across depots.
const char* const kEngineNames[] = {
    "/engine.so",
    "/engine_client.so",
    "/engine_ds_client.so",
    "/engine_srv.so",
};

}  // namespace

CodeSpan engine_module_image() {
    const std::vector<MapRegion> regions = read_proc_maps();

    // Pick the first engine library that is mapped, then span all of its regions.
    // The returned span can cover PROT_NONE alignment gaps between segments, so a
    // consumer that scans bytes (e.g. RTTI lookup) must restrict reads to the
    // readable regions inside it rather than walk the whole span blindly.
    for (const char* name : kEngineNames) {
        std::uintptr_t lo = 0;
        std::uintptr_t hi = 0;
        bool found = false;
        for (const MapRegion& region : regions) {
            if (!ends_with(region.path, name)) continue;
            if (!found || region.start < lo) lo = region.start;
            if (!found || region.end > hi) hi = region.end;
            found = true;
        }
        if (found && hi > lo) {
            return CodeSpan{reinterpret_cast<std::uint8_t*>(lo),
                            static_cast<std::size_t>(hi - lo)};
        }
    }
    return {};
}

}  // namespace csgopatch

#endif
