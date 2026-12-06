#include "sys/memory.h"

#include <cstring>

#if defined(_WIN32)
#include <windows.h>
#else
#include "sys/proc_maps.h"
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace csgopatch {
namespace {

constexpr std::uint8_t kCallRel32 = 0xE8;
constexpr std::size_t  kRel32InsnLen = 5;  // opcode + int32 displacement

#if !defined(_WIN32)

// Page range [aligned_start, aligned_end) covering [address, address+size).
struct PageRange {
    void* start;
    std::size_t length;
};

PageRange page_range(void* address, std::size_t size) {
    const std::uintptr_t page = static_cast<std::uintptr_t>(sysconf(_SC_PAGESIZE));
    const std::uintptr_t at = reinterpret_cast<std::uintptr_t>(address);
    const std::uintptr_t begin = at & ~(page - 1);
    const std::uintptr_t finish = (at + size + page - 1) & ~(page - 1);
    return PageRange{reinterpret_cast<void*>(begin), static_cast<std::size_t>(finish - begin)};
}

int original_prot_of(void* address) {
    const auto at = reinterpret_cast<std::uintptr_t>(address);
    for (const MapRegion& region : read_proc_maps()) {
        if (at >= region.start && at < region.end) {
            int prot = 0;
            if (region.readable)   prot |= PROT_READ;
            if (region.writable)   prot |= PROT_WRITE;
            if (region.executable) prot |= PROT_EXEC;
            return prot;
        }
    }
    return PROT_READ | PROT_EXEC;  // sensible default for a code patch
}

#endif  // !_WIN32

}  // namespace

#if defined(_WIN32)

ScopedUnprotect::ScopedUnprotect(void* address, std::size_t size)
    : address_(address), size_(size) {
    DWORD previous = 0;
    if (VirtualProtect(address_, size_, PAGE_EXECUTE_READWRITE, &previous)) {
        original_protect_ = previous;
        ok_ = true;
    }
}

ScopedUnprotect::~ScopedUnprotect() {
    if (ok_) {
        DWORD ignored = 0;
        VirtualProtect(address_, size_, static_cast<DWORD>(original_protect_), &ignored);
    }
}

bool write_code(void* dst, const void* src, std::size_t size) {
    ScopedUnprotect guard(dst, size);
    if (!guard.ok()) return false;
    std::memcpy(dst, src, size);
    FlushInstructionCache(GetCurrentProcess(), dst, size);
    return true;
}

#else  // POSIX (Linux dedicated server)

ScopedUnprotect::ScopedUnprotect(void* address, std::size_t size)
    : address_(address), size_(size) {
    const PageRange range = page_range(address, size);
    original_protect_ = static_cast<unsigned long>(original_prot_of(address));
    if (mprotect(range.start, range.length, PROT_READ | PROT_WRITE | PROT_EXEC) == 0) {
        ok_ = true;
    }
}

ScopedUnprotect::~ScopedUnprotect() {
    if (ok_) {
        const PageRange range = page_range(address_, size_);
        mprotect(range.start, range.length, static_cast<int>(original_protect_));
    }
}

bool write_code(void* dst, const void* src, std::size_t size) {
    ScopedUnprotect guard(dst, size);
    if (!guard.ok()) return false;
    std::memcpy(dst, src, size);
    auto* begin = reinterpret_cast<char*>(dst);
    __builtin___clear_cache(begin, begin + size);
    return true;
}

#endif

std::optional<void*> decode_rel32_target(const std::uint8_t* instruction,
                                         std::uint8_t expected_opcode) {
    if (instruction == nullptr || *instruction != expected_opcode) return std::nullopt;
    std::int32_t rel = 0;
    std::memcpy(&rel, instruction + 1, sizeof(rel));
    auto* next = const_cast<std::uint8_t*>(instruction) + kRel32InsnLen;
    return static_cast<void*>(next + rel);
}

std::optional<void*> redirect_call(std::uint8_t* call_site, void* new_target) {
    const auto previous = decode_rel32_target(call_site, kCallRel32);
    if (!previous) return std::nullopt;

    const auto displacement =
        static_cast<std::int32_t>(reinterpret_cast<std::uint8_t*>(new_target) -
                                  (call_site + kRel32InsnLen));
    if (!write_code(call_site + 1, &displacement, sizeof(displacement))) return std::nullopt;

    return previous;
}

}  // namespace csgopatch
