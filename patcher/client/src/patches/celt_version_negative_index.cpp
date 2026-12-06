#include "patches/celt_version_negative_index.h"

#include "scan/pattern.h"
#include "sys/memory.h"
#include "sys/module.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace csgopatch {
namespace {

// ---------------------------------------------------------------------------
//  Target
// ---------------------------------------------------------------------------
//  bin\vaudio_celt.dll, the CELT codec's Init(int version, int* rawFrameSize).
//  The engine calls it with the version the server sent in svc_VoiceInit:
//
//      push ebp ; mov ebp, esp
//      mov  eax, [ebp+8]           ; version (signed, from the server)
//      push esi ; mov esi, ecx
//      cmp  eax, 4
//      jge  fail                   ; <-- only the UPPER bound is enforced
//      mov  [esi+0x10], eax
//      lea  eax, [eax+eax*2]       ; 12-byte mode entries
//      mov  ecx, [eax*4+modeTable] ; frame size from modeTable[version]
//      ...
//
//  A negative version passes the signed compare and indexes before the mode
//  table; the frame size read from there sizes a later copy into a stack buffer
//  (stack overflow, code execution from a malicious server). Community report and
//  byte patch: ivg, kinija, mad, wizardballs.
//
//  The one-byte fix: `jge` (0F 8D) -> unsigned `jae` (0F 83). A negative version
//  becomes a huge unsigned value and takes the existing fail path, the same one a
//  version >= 4 takes. Versions 0..3 behave as before.
//
//  The function is byte-identical in the vaudio_celt.dll of every shipped build
//  (2016 / 2018 / 2019 / 2020 / 2023); only the mode-table address and the fail
//  branch displacement around it are wildcarded.
// ---------------------------------------------------------------------------

//   55 8B EC 8B 45 08 56 8B F1   prologue, eax = version, esi = this
//   83 F8 04                     cmp eax, 4
//   0F 8D ?? ?? ?? ??            jge fail          (the signed compare to fix)
//   89 46 10 8D 04 40 8B 0C 85   mov [esi+10h],eax ; lea ; mov ecx,[eax*4+table]
constexpr std::string_view kSignature =
    "55 8B EC 8B 45 08 56 8B F1 83 F8 04 0F 8D ?? ?? ?? ?? 89 46 10 8D 04 40 8B 0C 85";

constexpr std::size_t  kJccOpcodeOffset = 13;  // the 0x8D in the 0F 8D pair
constexpr std::uint8_t kJgeByte = 0x8D;        // signed  jge  (the bug)
constexpr std::uint8_t kJaeByte = 0x83;        // unsigned jae  (the fix)

constexpr wchar_t kCeltModule[] = L"vaudio_celt.dll";

// The engine maps vaudio_celt.dll only when a server sends svc_VoiceInit, and may
// unload it again. Loading it here from the engine's own bin folder gives the same
// module the engine will get later (same file, same handle), and pinning it keeps
// it mapped, so the in-memory fix cannot be lost to an unload and reload.
HMODULE load_and_pin_celt(std::string& error) {
    HMODULE module = GetModuleHandleW(kCeltModule);
    if (module == nullptr) {
        HMODULE engine = GetModuleHandleW(L"engine.dll");
        if (engine == nullptr) {
            error = "engine.dll not loaded";
            return nullptr;
        }
        wchar_t path[MAX_PATH];
        const DWORD len = GetModuleFileNameW(engine, path, MAX_PATH);
        if (len == 0 || len >= MAX_PATH) {
            error = "engine.dll path unavailable";
            return nullptr;
        }
        std::wstring celt(path, len);
        const std::size_t slash = celt.find_last_of(L"\\/");
        if (slash == std::wstring::npos) {
            error = "engine.dll path has no folder";
            return nullptr;
        }
        celt.resize(slash + 1);
        celt += kCeltModule;
        if (GetFileAttributesW(celt.c_str()) == INVALID_FILE_ATTRIBUTES) {
            error = "bin\\vaudio_celt.dll not present";
            return nullptr;
        }
        module = LoadLibraryExW(celt.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (module == nullptr) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "LoadLibrary failed (error %lu)", GetLastError());
            error = buf;
            return nullptr;
        }
    }
    HMODULE pinned = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, kCeltModule, &pinned)) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "could not pin module (error %lu)", GetLastError());
        error = buf;
        return nullptr;
    }
    return module;
}

class CeltVersionNegativeIndexPatch final : public IPatch {
public:
    std::string_view id() const override { return "celt-version-negative-index"; }

    std::string_view description() const override {
        return "svc_VoiceInit CELT version checked with a signed upper bound only "
               "-> negative mode index -> server -> client stack overflow; bound made unsigned";
    }

    ApplyResult apply() override {
        std::string error;
        if (load_and_pin_celt(error) == nullptr) return ApplyResult::not_applicable(error);

        const CodeSpan celt = module_image(kCeltModule);
        if (celt.empty()) return ApplyResult::not_applicable("vaudio_celt.dll not loaded");

        const auto pattern = Pattern::compile(kSignature);
        if (!pattern) return ApplyResult::failed("internal: signature failed to compile");

        const std::vector<std::uint8_t*> hits = pattern->find_all(celt);
        if (hits.size() != 1) {
            // A file patched on disk (jae already in place) misses the jge byte of
            // the signature, so check for that before calling it unknown.
            if (hits.empty()) {
                std::string patched(kSignature);
                patched.replace(patched.find("0F 8D"), 5, "0F 83");
                if (const auto fixed = Pattern::compile(patched);
                    fixed && fixed->find_all(celt).size() == 1) {
                    return ApplyResult::already("compare already unsigned (jae)");
                }
            }
            char buf[96];
            std::snprintf(buf, sizeof(buf),
                          "celt init signature matched %zu times (expected 1)", hits.size());
            return ApplyResult::not_applicable(buf);
        }

        std::uint8_t* const jcc = hits.front() + kJccOpcodeOffset;
        if (*jcc != kJgeByte) {
            return ApplyResult::not_applicable("unexpected jump opcode at target; left untouched");
        }

        const std::uint8_t fixed = kJaeByte;
        if (!write_code(jcc, &fixed, sizeof(fixed))) {
            return ApplyResult::failed("failed to rewrite the compare opcode");
        }

        char buf[80];
        std::snprintf(buf, sizeof(buf), "jge -> jae at %p (version now unsigned-bounded)",
                      static_cast<void*>(jcc));
        return ApplyResult::applied(buf);
    }
};

}  // namespace

std::unique_ptr<IPatch> make_celt_version_negative_index_patch() {
    return std::make_unique<CeltVersionNegativeIndexPatch>();
}

}  // namespace csgopatch
