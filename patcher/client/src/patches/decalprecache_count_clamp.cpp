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
//  INetworkStringTable virtual order on x86 MSVC: slots 0/1 are the
//  destructor, slot 2 is GetTableName, slot 3 is GetTableId, and slot 4 is
//  GetNumStrings. The first object dword after the vptr is the table id.
// ---------------------------------------------------------------------------

// CNetworkStringTable constructor, where the vtable pointer is stored:
//      mov eax,[ebp+0x18]
//      mov dword ptr [esi], offset CNetworkStringTable_vtable   ; C7 06 <imm32>
//      mov dword ptr [esi+0x4x], 0                              ; C7 46 ..
// The imm32 right after `C7 06` is the (relocated, absolute) vtable address.
// Matches exactly once in every shipped build (2016 / 2018 / 2019 / 2020).
constexpr std::string_view kCtorSignature = "8B 45 18 C7 06 ?? ?? ?? ?? C7 46";
constexpr std::size_t kVtablePtrImmOffset = 5;  // imm32 (vtable VA) after C7 06

constexpr std::size_t kGetTableNameSlot = 2;
constexpr std::size_t kGetTableIdSlot = 3;
constexpr std::size_t kGetNumStringsSlot = 4;
constexpr std::uint8_t kGetTableIdStub[4] = {0x8B, 0x41, 0x04, 0xC3};
constexpr int         kMaxDecalPrecache = 512;     // fixed client decal array size

using GetNumStringsFn = int(__thiscall*)(void* self);
using GetTableNameFn = const char*(__thiscall*)(void* self);
GetNumStringsFn g_original_getnumstrings = nullptr;
GetTableNameFn g_original_gettablename = nullptr;

// __thiscall (self in ECX) emulated via __fastcall; EDX is unused by the callee.
int __fastcall getnumstrings_guard(void* self, void* /*edx*/) {
    const int count = g_original_getnumstrings(self);
    if (count <= kMaxDecalPrecache) return count;
    const char* name = g_original_gettablename(self);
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
        if (!within(engine, vtable, (kGetNumStringsSlot + 1) * sizeof(void*))) {
            return ApplyResult::not_applicable("vtable address outside engine image");
        }

        auto** methods = reinterpret_cast<std::uint8_t**>(vtable);
        std::uint8_t** slot = methods + kGetNumStringsSlot;
        std::uint8_t* current = *slot;
        auto* guard = reinterpret_cast<std::uint8_t*>(&getnumstrings_guard);

        if (current == guard) {
            return ApplyResult::already("GetNumStrings already redirected to guard");
        }
        // The known GetTableId stub anchors the interface layout. Both target
        // methods must be code in this engine image before we redirect a slot.
        if (!within(engine, methods[kGetTableIdSlot], sizeof(kGetTableIdStub)) ||
            std::memcmp(methods[kGetTableIdSlot], kGetTableIdStub, sizeof(kGetTableIdStub)) != 0 ||
            !within(engine, methods[kGetTableNameSlot], 1) ||
            !within(engine, current, 1) || current == methods[kGetTableNameSlot]) {
            return ApplyResult::not_applicable("string-table vtable layout not recognised");
        }

        g_original_getnumstrings = reinterpret_cast<GetNumStringsFn>(current);
        g_original_gettablename = reinterpret_cast<GetTableNameFn>(methods[kGetTableNameSlot]);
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
