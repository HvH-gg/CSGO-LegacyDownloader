#include "patches/decalprecache_count_clamp.h"

#include "scan/pattern.h"
#include "sys/memory.h"
#include "sys/module.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string.h>  // _stricmp
#include <vector>

namespace csgopatch {
namespace {

// ---------------------------------------------------------------------------
//  Target
// ---------------------------------------------------------------------------
//  engine.dll, CNetworkStringTable. The client stores decals from the
//  "decalprecache" string table into a fixed array of 512 entries. The install
//  path bounds the string index only by the table's own GetNumStrings(), e.g.:
//
//      if ( table && index >= 0 && index < table->GetNumStrings() )
//          client->decals[index] = ...        // array is sized 512, fixed
//
//  A malicious server can create the decalprecache table with more than 512
//  entries, so an index in [512, count) writes past the fixed client array:
//  an out-of-bounds write from the server.
//
//  Rather than chase every consumer, we cap the count at its source: the
//  CNetworkStringTable::GetNumStrings() accessor is guarded so that, for the
//  decalprecache table only, it never reports more than 512. Every index then
//  stays inside the array. All other tables are returned verbatim.
//
//  Object layout (identical across all shipped builds, verified from the two
//  trivial accessor stubs in the vtable):
//      [this+4] const char*  table name   (GetTableName: 8B 41 04 C3)
//      [this+8] int          num strings  (GetNumStrings: 8B 41 08 C3)
// ---------------------------------------------------------------------------

// CNetworkStringTable constructor, where the vtable pointer is stored:
//      mov eax,[ebp+0x18]
//      mov dword ptr [esi], offset CNetworkStringTable_vtable   ; C7 06 <imm32>
//      mov dword ptr [esi+0x4x], 0                              ; C7 46 ..
// The imm32 right after `C7 06` is the (relocated, absolute) vtable address.
// Matches exactly once in every shipped build (2016 / 2018 / 2019 / 2020).
constexpr std::string_view kCtorSignature = "8B 45 18 C7 06 ?? ?? ?? ?? C7 46";
constexpr std::size_t kVtablePtrImmOffset = 5;  // imm32 (vtable VA) after C7 06

// GetNumStrings is vtable slot 1 (byte offset +4). We verify it still points at
// the known `mov eax,[ecx+8]; ret` stub before swapping, so a changed build or
// an already-patched table is left untouched.
constexpr std::size_t kGetNumStringsSlotOffset = 4;
constexpr std::uint8_t kGetNumStringsStub[4] = {0x8B, 0x41, 0x08, 0xC3};

constexpr std::size_t kTableNameFieldOffset = 4;  // [this+4] -> const char*
constexpr std::size_t kNumStringsFieldOffset = 8;  // [this+8] -> int
constexpr int         kMaxDecalPrecache = 512;     // fixed client decal array size

using GetNumStringsFn = int(__thiscall*)(void* self);
GetNumStringsFn g_original_getnumstrings = nullptr;

// __thiscall (self in ECX) emulated via __fastcall; EDX is unused by the callee.
int __fastcall getnumstrings_guard(void* self, void* /*edx*/) {
    const int count = g_original_getnumstrings(self);
    if (count <= kMaxDecalPrecache) return count;
    const auto* object = reinterpret_cast<const std::uint8_t*>(self);
    const char* name = *reinterpret_cast<const char* const*>(object + kTableNameFieldOffset);
    if (name && _stricmp(name, "decalprecache") == 0) {
        return kMaxDecalPrecache;  // cap the one table whose array is fixed at 512
    }
    return count;
}

// Confirms [lo, lo+size) wholly contains [p, p+len) — vtable/slot sanity.
bool within(const CodeSpan& span, const void* p, std::size_t len) {
    const auto base = reinterpret_cast<std::uintptr_t>(span.data);
    const auto at = reinterpret_cast<std::uintptr_t>(p);
    return at >= base && at + len <= base + span.size;
}

class DecalPrecacheCountClampPatch final : public IPatch {
public:
    std::string_view id() const override { return "decalprecache-count-clamp"; }

    std::string_view description() const override {
        return "decalprecache string-table count unbounded vs a fixed 512-entry "
               "client array -> server -> client OOB write; count capped at 512";
    }

    ApplyResult apply() override {
        const CodeSpan engine = module_image(L"engine.dll");
        if (engine.empty()) return ApplyResult::not_applicable("engine.dll not loaded");

        const auto pattern = Pattern::compile(kCtorSignature);
        if (!pattern) return ApplyResult::failed("internal: signature failed to compile");

        const std::vector<std::uint8_t*> hits = pattern->find_all(engine);
        if (hits.size() != 1) {
            char buf[112];
            std::snprintf(buf, sizeof(buf),
                          "string-table constructor signature matched %zu times (expected 1)",
                          hits.size());
            return ApplyResult::not_applicable(buf);
        }

        // Read the relocated vtable address out of the constructor's mov imm32.
        auto* vtable = *reinterpret_cast<std::uint8_t**>(hits.front() + kVtablePtrImmOffset);
        if (!within(engine, vtable, kGetNumStringsSlotOffset + sizeof(void*))) {
            return ApplyResult::not_applicable("vtable address outside engine image");
        }

        std::uint8_t** slot =
            reinterpret_cast<std::uint8_t**>(vtable + kGetNumStringsSlotOffset);
        std::uint8_t* current = *slot;
        auto* guard = reinterpret_cast<std::uint8_t*>(&getnumstrings_guard);

        if (current == guard) {
            return ApplyResult::already("GetNumStrings already redirected to guard");
        }
        // Verify the slot still holds the known accessor stub before swapping.
        if (!within(engine, current, sizeof(kGetNumStringsStub)) ||
            std::memcmp(current, kGetNumStringsStub, sizeof(kGetNumStringsStub)) != 0) {
            return ApplyResult::not_applicable("GetNumStrings slot not the expected stub; left untouched");
        }

        g_original_getnumstrings = reinterpret_cast<GetNumStringsFn>(current);
        if (!write_code(slot, &guard, sizeof(guard))) {
            return ApplyResult::failed("failed to rewrite GetNumStrings vtable slot");
        }

        char buf[128];
        std::snprintf(buf, sizeof(buf),
                      "GetNumStrings redirected; vtable @ %p, original @ %p, guard @ %p",
                      static_cast<void*>(vtable), static_cast<void*>(current),
                      static_cast<void*>(guard));
        return ApplyResult::applied(buf);
    }
};

}  // namespace

std::unique_ptr<IPatch> make_decalprecache_count_clamp_patch() {
    return std::make_unique<DecalPrecacheCountClampPatch>();
}

}  // namespace csgopatch
