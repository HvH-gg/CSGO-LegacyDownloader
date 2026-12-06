#include "patches/classinfo_negative_index.h"

#include "scan/pattern.h"
#include "sys/memory.h"
#include "sys/module.h"

#include <cstdint>
#include <cstdio>
#include <vector>

namespace csgopatch {
namespace {

// ---------------------------------------------------------------------------
//  Target
// ---------------------------------------------------------------------------
//  engine.dll, CBaseClient::SVCMsg_ClassInfo — the loop that copies the
//  server-supplied class list into the freshly allocated C_ServerClassInfo
//  array. For each class it does, in effect:
//
//      mov edi, [ebx+0x10]        ; edi = classId   (signed, from the server)
//      cmp edi, [esi+0x43xx]      ; esi->client, dword = class count
//      jge  reject                ; <-- only the UPPER bound is enforced
//      ...
//      lea v15, [classArray + 16*edi]   ; base + 16*classId
//      mov [v15+4], ...                 ; out-of-bounds write when edi < 0
//
//  The count is clamped above (allocation) so a too-large id is rejected, but
//  the comparison is signed: a negative classId is < count and slips through,
//  after which `base + 16*classId` points before the array and the two stores
//  at +4 / +8 corrupt memory. Reliable primitive from a malicious server.
//
//  The one-instruction fix: change the signed `jge` (0F 8D) into an unsigned
//  `jae` (0F 83). A negative id reinterpreted as unsigned is far above the
//  count, so it now takes the branch into the engine's existing
//  "SVCMsg_ClassInfo: invalid class index" path (which aborts the parse and
//  returns 0). Legitimate ids in [0, count) are below the count as unsigned
//  too, so their behaviour is identical. Only the jump condition byte changes.
// ---------------------------------------------------------------------------

//   8B 7B 10            mov edi, [ebx+0x10]      ; classId
//   3B BE ?? ?? 00 00   cmp edi, [esi+disp32]    ; count (disp low word varies per build)
//   0F 8D               jge rel32                ; the signed compare to fix
//
// This matches exactly once in every shipped build (2016 / 2018 / 2019 / 2020);
// only the count field displacement differs and is wildcarded.
constexpr std::string_view kSignature = "8B 7B 10 3B BE ?? ?? 00 00 0F 8D";

constexpr std::size_t  kJccOpcodeOffset = 10;  // the 0x8D in the 0F 8D pair
constexpr std::uint8_t kJgeByte = 0x8D;        // signed  jge  (the bug)
constexpr std::uint8_t kJaeByte = 0x83;        // unsigned jae  (the fix)

class ClassInfoNegativeIndexPatch final : public IPatch {
public:
    std::string_view id() const override { return "classinfo-negative-index"; }

    std::string_view description() const override {
        return "SVCMsg_ClassInfo class id checked with a signed upper bound only "
               "-> negative id -> server -> client OOB write; bound made unsigned";
    }

    ApplyResult apply() override {
        const CodeSpan engine = module_image(L"engine.dll");
        if (engine.empty()) return ApplyResult::not_applicable("engine.dll not loaded");

        const auto pattern = Pattern::compile(kSignature);
        if (!pattern) return ApplyResult::failed("internal: signature failed to compile");

        const std::vector<std::uint8_t*> hits = pattern->find_all(engine);
        if (hits.size() != 1) {
            char buf[96];
            std::snprintf(buf, sizeof(buf),
                          "class-info signature matched %zu times (expected 1)", hits.size());
            return ApplyResult::not_applicable(buf);
        }

        std::uint8_t* const jcc = hits.front() + kJccOpcodeOffset;
        if (*jcc == kJaeByte) {
            return ApplyResult::already("compare already unsigned (jae)");
        }
        if (*jcc != kJgeByte) {
            return ApplyResult::not_applicable("unexpected jump opcode at target; left untouched");
        }

        const std::uint8_t fixed = kJaeByte;
        if (!write_code(jcc, &fixed, sizeof(fixed))) {
            return ApplyResult::failed("failed to rewrite the compare opcode");
        }

        char buf[80];
        std::snprintf(buf, sizeof(buf), "jge -> jae at %p (class id now unsigned-bounded)",
                      static_cast<void*>(jcc));
        return ApplyResult::applied(buf);
    }
};

}  // namespace

std::unique_ptr<IPatch> make_classinfo_negative_index_patch() {
    return std::make_unique<ClassInfoNegativeIndexPatch>();
}

}  // namespace csgopatch
