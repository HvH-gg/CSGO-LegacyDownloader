#include "sys/rtti.h"

#if !defined(_WIN32)
#include "sys/proc_maps.h"
#endif

#include <cstring>
#include <vector>

namespace csgopatch {
namespace {

// All byte offsets of a little-endian 4-byte value inside the image.
std::vector<std::uint8_t*> find_dword_refs(const CodeSpan& image, std::uintptr_t value) {
    std::vector<std::uint8_t*> out;
    if (image.size < sizeof(std::uint32_t)) return out;
    const auto v = static_cast<std::uint32_t>(value);
    for (std::size_t i = 0; i + sizeof(std::uint32_t) <= image.size; ++i) {
        if (*reinterpret_cast<std::uint32_t*>(image.data + i) == v) {
            out.push_back(image.data + i);
        }
    }
    return out;
}

// All start addresses of a NUL-terminated ASCII string inside the image.
std::vector<std::uint8_t*> find_strings(const CodeSpan& image, const char* needle) {
    std::vector<std::uint8_t*> out;
    const std::size_t n = std::strlen(needle);
    if (n == 0 || image.size < n + 1) return out;
    for (std::size_t i = 0; i + n + 1 <= image.size; ++i) {
        if (std::memcmp(image.data + i, needle, n) == 0 && image.data[i + n] == '\0') {
            out.push_back(image.data + i);
        }
    }
    return out;
}

bool within(const CodeSpan& image, const void* p, std::size_t len) {
    const auto base = reinterpret_cast<std::uintptr_t>(image.data);
    const auto at = reinterpret_cast<std::uintptr_t>(p);
    return at >= base && at + len <= base + image.size;
}

}  // namespace

#if defined(_WIN32)

// MSVC RTTI (32-bit). Chain:
//   type-descriptor name string  (td = string - 8)
//   -> _RTTICompleteObjectLocator: COL+12 points at td, COL+4 (offset) == 0 for
//      the complete object, COL+0 (signature) == 0 on x86
//   -> vtable: the dword at (vtable - 4) points at the COL.
std::uint8_t* find_vtable_by_rtti(const CodeSpan& image, const char* type_name) {
    std::uint8_t* found = nullptr;

    for (std::uint8_t* name : find_strings(image, type_name)) {
        std::uint8_t* type_descriptor = name - 8;  // name[] sits at TypeDescriptor+8
        if (!within(image, type_descriptor, 8)) continue;

        for (std::uint8_t* td_ref : find_dword_refs(image, reinterpret_cast<std::uintptr_t>(type_descriptor))) {
            std::uint8_t* col = td_ref - 12;  // pTypeDescriptor is COL+12
            if (!within(image, col, 24)) continue;
            if (*reinterpret_cast<std::uint32_t*>(col + 0) != 0) continue;   // signature (x86)
            if (*reinterpret_cast<std::uint32_t*>(col + 4) != 0) continue;   // offset: complete object only

            for (std::uint8_t* col_ref : find_dword_refs(image, reinterpret_cast<std::uintptr_t>(col))) {
                std::uint8_t* vtable = col_ref + 4;  // method slots start right after the COL pointer
                if (!within(image, vtable, sizeof(void*))) continue;
                if (found && found != vtable) return nullptr;  // ambiguous
                found = vtable;
            }
        }
    }
    return found;
}

#else  // POSIX / Itanium RTTI (32-bit ELF, GCC)

// Chain (Itanium C++ ABI, 32-bit):
//   mangled type_info name string  (the _ZTS... content, no leading "_ZTS")
//   -> std::type_info: its __type_name field (at type_info + 4) points at the
//      string, so a stored pointer equal to the string address sits at ti + 4.
//   -> vtable: the type_info pointer is stored at (vtable - 4); the offset-to-top
//      at (vtable - 8) is 0 for the complete-object / primary vtable.
//
// The engine module is mapped as several segments with PROT_NONE alignment gaps
// between them, so reads are confined to the readable regions that fall inside
// the module span rather than walking the whole span.


namespace {

std::vector<CodeSpan> readable_subspans(const CodeSpan& image) {
    std::vector<CodeSpan> spans;
    const auto base = reinterpret_cast<std::uintptr_t>(image.data);
    const std::uintptr_t end = base + image.size;
    for (const MapRegion& region : read_proc_maps()) {
        if (!region.readable) continue;
        const std::uintptr_t lo = region.start < base ? base : region.start;
        const std::uintptr_t hi = region.end > end ? end : region.end;
        if (lo < hi) {
            spans.push_back(CodeSpan{reinterpret_cast<std::uint8_t*>(lo),
                                     static_cast<std::size_t>(hi - lo)});
        }
    }
    return spans;
}

std::vector<std::uint8_t*> scan_strings(const std::vector<CodeSpan>& spans, const char* needle) {
    std::vector<std::uint8_t*> out;
    for (const CodeSpan& span : spans) {
        for (std::uint8_t* hit : find_strings(span, needle)) out.push_back(hit);
    }
    return out;
}

std::vector<std::uint8_t*> scan_dwords(const std::vector<CodeSpan>& spans, std::uintptr_t value) {
    std::vector<std::uint8_t*> out;
    for (const CodeSpan& span : spans) {
        for (std::uint8_t* hit : find_dword_refs(span, value)) out.push_back(hit);
    }
    return out;
}

bool readable(const std::vector<CodeSpan>& spans, const void* p, std::size_t len) {
    const auto at = reinterpret_cast<std::uintptr_t>(p);
    for (const CodeSpan& span : spans) {
        const auto b = reinterpret_cast<std::uintptr_t>(span.data);
        if (at >= b && at + len <= b + span.size) return true;
    }
    return false;
}

}  // namespace

std::uint8_t* find_vtable_by_rtti(const CodeSpan& image, const char* type_name) {
    if (image.empty()) return nullptr;
    const std::vector<CodeSpan> spans = readable_subspans(image);
    if (spans.empty()) return nullptr;

    std::uint8_t* found = nullptr;

    for (std::uint8_t* name : scan_strings(spans, type_name)) {
        for (std::uint8_t* name_ref : scan_dwords(spans, reinterpret_cast<std::uintptr_t>(name))) {
            std::uint8_t* type_info = name_ref - 4;  // __type_name sits at type_info+4
            if (!within(image, type_info, 8)) continue;

            for (std::uint8_t* ti_ref : scan_dwords(spans, reinterpret_cast<std::uintptr_t>(type_info))) {
                std::uint8_t* vtable = ti_ref + 4;  // method slots start right after the type_info ptr
                if (!within(image, vtable, sizeof(void*))) continue;
                if (!readable(spans, vtable - 8, 4)) continue;
                if (*reinterpret_cast<std::uint32_t*>(vtable - 8) != 0) continue;  // offset-to-top: primary only
                if (found && found != vtable) return nullptr;  // ambiguous
                found = vtable;
            }
        }
    }
    return found;
}

#endif

}  // namespace csgopatch
