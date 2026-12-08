#include "patches/listenevents_mask_count.h"

#include "scan/pattern.h"
#include "sys/memory.h"
#include "sys/module.h"
#include "sys/rtti.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace csgopatch {
namespace {

// ---------------------------------------------------------------------------
//  Target (both platforms)
// ---------------------------------------------------------------------------
//  engine (engine.dll on Windows, the dedicated-server engine .so on Linux).
//  CCLCMsg_ListenEvents carries the client's event subscription as a
//  repeated fixed32 field. Whoever *receives* the message (the server) copies
//  event_mask_size() words into a CBitVec<MAX_EVENT_NUMBER> — 512 bits = 16
//  words — with no clamp on the count, so a crafted message overflows the fixed
//  vector in the server process.
//
//  The message's ReadFromBuffer (the generated protobuf parser) is located in
//  both cases by RTTI (the class name is stable across builds) via vtable slot
//  for ReadFromBuffer. The two platforms then differ in how they neutralise it,
//  for the reasons noted below.
//
//  MAX_EVENT_NUMBER / 32 = 16 words is the only count a legitimate client ever
//  sends.
// ---------------------------------------------------------------------------

constexpr int kMaxEventMaskWords = 512 / 32;  // 16

bool within(const CodeSpan& image, const void* p, std::size_t len) {
    const auto base = reinterpret_cast<std::uintptr_t>(image.data);
    const auto at = reinterpret_cast<std::uintptr_t>(p);
    return at >= base && at + len <= base + image.size;
}

#if defined(_WIN32)

// ---------------------------------------------------------------------------
//  Windows: count-clamp via a message-vtable parser swap.
//
//  MSVC folds identical template instantiations (ICF), so the ReadFromBuffer in
//  engine.dll is a single function shared by many message vtables — it cannot be
//  edited in place without touching every message. Instead the ListenEvents
//  message's own vtable slot is redirected to a guard that runs the real parser
//  and then caps the decoded word count at 16, so the later copy stays inside
//  the 16-word vector.
//
//  Object layout seen through the INetMessage vtable (the `this` the parser
//  receives; the shared parser itself does `add ecx, 4` before parsing):
//      +0x00  INetMessage vptr
//      +0x04  CCLCMsg_ListenEvents (protobuf base) vptr
//      +0x08  _unknown_fields_
//      +0x0C  event_mask_.elements_      (uint32*)
//      +0x10  event_mask_.current_size_  (int)   <- the count we clamp
//      +0x14  event_mask_.total_size_    (int)
//  Confirmed on the 1.38.8.1 (2023) engine.dll: the protobuf base's Clear()
//  zeroes [proto+0x0C] and SerializeWithCachedSizes() loops i < [proto+0x0C]
//  over [[proto+0x08] + i*4]. Clamping +0x0C instead overwrites the elements_
//  pointer with 16 and crashes the server on the first real client connect.
// ---------------------------------------------------------------------------

// MSVC RTTI type-descriptor name of the message's CNetMessagePB base.
constexpr char kVtableTypeName[] =
    ".?AV?$CNetMessagePB@$0M@VCCLCMsg_ListenEvents@@$0A@$00@@";

constexpr std::size_t kReadFromBufferSlot = 4;   // vtable byte offset 16 (MSVC order)
constexpr std::size_t kCountFieldOffset   = 16;  // event_mask_.current_size_ (see layout above)
constexpr std::size_t kTotalSizeOffset    = 20;  // event_mask_.total_size_

// Prologue of the shared protobuf ReadFromBuffer, identical on every shipped
// build; verified in the target slot before the swap.
constexpr std::uint8_t kParserPrologue[] = {
    0x55, 0x8B, 0xEC, 0x51, 0x53, 0x56, 0x8B, 0x75, 0x08, 0x89, 0x4D, 0xFC, 0x8B, 0xCE};

using ReadFromBufferFn = int(__thiscall*)(void* self, void* buffer);
ReadFromBufferFn g_original_parser = nullptr;

int __fastcall read_from_buffer_guard(void* self, void* /*edx*/, void* buffer) {
    const int parsed_ok = g_original_parser(self, buffer);
    if (parsed_ok) {
        auto* base = reinterpret_cast<std::uint8_t*>(self);
        auto* count = reinterpret_cast<std::int32_t*>(base + kCountFieldOffset);
        const auto total = *reinterpret_cast<const std::int32_t*>(base + kTotalSizeOffset);
        // Only touch a field that looks like a RepeatedField size
        // (0 <= current_size <= total_size), so a layout mismatch can never
        // corrupt an unrelated member such as a pointer.
        if (*count > kMaxEventMaskWords && *count <= total) *count = kMaxEventMaskWords;
    }
    return parsed_ok;
}

ApplyResult apply_platform() {
    const CodeSpan engine = engine_module_image();
    if (engine.empty()) return ApplyResult::not_applicable("engine module not loaded");

    std::uint8_t* vtable = find_vtable_by_rtti(engine, kVtableTypeName);
    if (!vtable) return ApplyResult::not_applicable("ListenEvents message vtable not found by RTTI");

    auto** slot = reinterpret_cast<std::uint8_t**>(vtable + kReadFromBufferSlot * sizeof(void*));
    if (!within(engine, slot, sizeof(void*))) return ApplyResult::not_applicable("parser slot outside image");

    std::uint8_t* current = *slot;
    auto* guard = reinterpret_cast<std::uint8_t*>(&read_from_buffer_guard);
    if (current == guard) return ApplyResult::already("parser already redirected to guard");
    if (!within(engine, current, sizeof(kParserPrologue)) ||
        std::memcmp(current, kParserPrologue, sizeof(kParserPrologue)) != 0) {
        return ApplyResult::not_applicable("parser slot not the expected prologue; left untouched");
    }

    g_original_parser = reinterpret_cast<ReadFromBufferFn>(current);
    if (!write_code(slot, &guard, sizeof(guard))) {
        return ApplyResult::failed("failed to rewrite the parser vtable slot");
    }

    char buf[128];
    std::snprintf(buf, sizeof(buf), "ReadFromBuffer redirected; vtable @ %p, parser @ %p, guard @ %p",
                  static_cast<void*>(vtable), static_cast<void*>(current), static_cast<void*>(guard));
    return ApplyResult::applied(buf);
}

#else  // POSIX (Linux dedicated server)

// ---------------------------------------------------------------------------
//  Linux: reject-on-oversize by tightening the parser's existing length check.
//
//  GCC does not fold the template instantiations, so this message's
//  ReadFromBuffer is its own function. Near its top it reads the serialized
//  message length and rejects anything over a generic serialized-size cap:
//      call <read varint length>
//      cmp  eax, <cap>            ; 3D FC FF 0? 00  (cap = 0x000?FFFC)
//      ja   <reject: returns 0>
//  The cap differs by engine variant: the dedicated-server engine.so (the one
//  srcds actually loads) uses 0xFFFFC, while engine_client.so / engine_ds_client.so
//  use 0x3FFFC. Packed 16-word encoding uses 66 bytes. Every encoding of 17 words
//  needs at least 70 bytes, so 66 is a conservative safety bound. It can
//  reject valid unpacked or mixed encodings with at most 16 words. We match the cap family (…FFFC)
//  rather than one fixed value and tighten that immediate to 66, so an oversized
//  event mask takes the parser's own reject path (return 0) and the engine drops
//  the message before it is handled. No field offset is written and no code is
//  added — only this message's length bound changes, because the function is
//  unique to ListenEvents.
// ---------------------------------------------------------------------------

// Itanium RTTI type_info name (the _ZTS... content) of the CNetMessagePB base.
constexpr char kVtableTypeName[] =
    "13CNetMessagePBILi12E20CCLCMsg_ListenEventsLi0ELb1EE";

constexpr std::size_t kReadFromBufferSlot = 5;         // Itanium vtable slot (byte offset 0x14)
constexpr std::size_t kCmpSearchWindow    = 0x40;      // bytes from fn start to find the check
constexpr std::uint32_t kMaxSerializedBytes = kMaxEventMaskWords * 4 + 2;  // tag + len + 16*4 = 66

// cmp eax, 0x000?FFFC — the generic serialized-size cap, in either engine variant
// (…FFFC: 0x3FFFC or 0xFFFFC). Matches the family, not one fixed immediate.
inline bool is_size_cap(const std::uint8_t* p) {
    return p[0] == 0x3D && p[1] == 0xFC && p[2] == 0xFF && p[3] <= 0x0F && p[4] == 0x00;
}

ApplyResult apply_platform() {
    const CodeSpan engine = engine_module_image();
    if (engine.empty()) return ApplyResult::not_applicable("engine module not loaded");

    std::uint8_t* vtable = find_vtable_by_rtti(engine, kVtableTypeName);
    if (!vtable) return ApplyResult::not_applicable("ListenEvents message vtable not found by RTTI");

    auto** slot = reinterpret_cast<std::uint8_t**>(vtable + kReadFromBufferSlot * sizeof(void*));
    if (!within(engine, slot, sizeof(void*))) return ApplyResult::not_applicable("parser slot outside image");

    std::uint8_t* parser = *slot;
    if (!within(engine, parser, kCmpSearchWindow)) {
        return ApplyResult::not_applicable("parser outside image");
    }

    // Find the generic size-cap compare near the top of ReadFromBuffer. Require
    // exactly one so an unexpected layout is left untouched rather than mispatched.
    std::uint8_t* cmp = nullptr;
    bool ambiguous = false;
    for (std::size_t i = 0; i + 5 <= kCmpSearchWindow; ++i) {
        if (is_size_cap(parser + i)) {
            if (cmp) { ambiguous = true; break; }
            cmp = parser + i;
        }
    }
    if (ambiguous) {
        return ApplyResult::not_applicable("multiple size-cap compares; left untouched");
    }
    if (!cmp) {
        // Already tightened?
        for (std::size_t i = 0; i + 5 <= kCmpSearchWindow; ++i) {
            if (parser[i] == 0x3D &&
                *reinterpret_cast<std::uint32_t*>(parser + i + 1) == kMaxSerializedBytes) {
                return ApplyResult::already("length bound already tightened");
            }
        }
        return ApplyResult::not_applicable("length check not found; left untouched");
    }

    auto* imm = reinterpret_cast<std::uint32_t*>(cmp + 1);
    const std::uint32_t tightened = kMaxSerializedBytes;
    if (!write_code(imm, &tightened, sizeof(tightened))) {
        return ApplyResult::failed("failed to rewrite the length-check immediate");
    }

    char buf[128];
    std::snprintf(buf, sizeof(buf), "length bound tightened to %u bytes at %p (parser @ %p)",
                  tightened, static_cast<void*>(imm), static_cast<void*>(parser));
    return ApplyResult::applied(buf);
}

#endif

class ListenEventsMaskCountPatch final : public IPatch {
public:
    std::string_view id() const override { return "listenevents-mask-count"; }

    std::string_view description() const override {
        return "CLC_ListenEvents event-mask word count unclamped vs a fixed 16-word "
               "bit vector -> OOB write in the receiving (server) process";
    }

    ApplyResult apply() override { return apply_platform(); }
};

}  // namespace

std::unique_ptr<IPatch> make_listenevents_mask_count_patch() {
    return std::make_unique<ListenEventsMaskCountPatch>();
}

}  // namespace csgopatch
