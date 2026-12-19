#include "patches/gc_unsupported_client_logon.h"

#include "scan/pattern.h"
#include "sys/memory.h"
#include "sys/module.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace csgopatch {
namespace {

// ---------------------------------------------------------------------------
//  Target
// ---------------------------------------------------------------------------
//  client.dll / client_panorama.dll, the GC job for
//  k_EMsgGCCStrike15_v2_ClientLogonFatalError. After parsing the message it logs
//  it and copies it into a global that the main menu reads to show the popup,
//  e.g. on 2018 (1.36.2.9):
//
//      push dword ptr [ecx+10h]       ; errorcode (field offset 0Ch on 2016)
//      push offset "ClientLogonFatalError( %u ): %s\n"
//      call DevMsg
//      ...
//      cmp  esi, offset g_LogonFatalError
//      jz   skip
//      mov  eax, g_LogonFatalError    ; vtable
//      mov  ecx, offset g_LogonFatalError
//      call dword ptr [eax+0Ch]       ; g_LogonFatalError.Clear()
//      push esi                       ; parsed message (edi on 2016)
//      mov  ecx, offset g_LogonFatalError
//      call MergeFrom                 ; rel32, rewritten below
//    skip:
//
//  MergeFrom is __thiscall with one argument (ret 4). The guard below skips it for
//  error code 4, so the global stays cleared and the menu has no error to show.
//  The 2023 client handles code 4 itself ("UnsupportedClientLogon"); there the
//  patch is not applicable.
//
//  Verified on the 2016 / 2018 / 2019 / 2020 client.dll and the 2019 / 2020
//  client_panorama.dll: the DevMsg format string has exactly one reference, the
//  errorcode push sits right before it, and the Clear + MergeFrom sequence follows
//  within 0x30 bytes.
// ---------------------------------------------------------------------------

constexpr char kLogFormat[] = "ClientLogonFatalError( %u ): %s\n";
constexpr char kKnowsUnsupportedLogon[] = "UnsupportedClientLogon";

constexpr wchar_t kClientModules[][24] = {L"client_panorama.dll", L"client.dll"};
constexpr unsigned kClientWaitMs = 120'000;
constexpr unsigned kClientPollMs = 10;

// push dword ptr [ecx+disp8], right before the format-string push.
constexpr std::uint8_t kPushEcxDisp8[] = {0xFF, 0x71};
constexpr std::uint8_t kMaxErrorCodeOffset = 0x40;

// Clear() through the vtable, push the parsed message, ecx = global, call MergeFrom.
constexpr std::string_view kMergeSignature = "FF 50 0C ?? B9 ?? ?? ?? ?? E8";
constexpr std::ptrdiff_t kPushRegOffset = 3;
constexpr std::ptrdiff_t kCallOpcodeOffset = 9;
constexpr std::uint8_t kPushEsi = 0x56;
constexpr std::uint8_t kPushEdi = 0x57;
constexpr std::size_t kMergeSearchWindow = 0x40;

constexpr std::uint8_t kPushImm32 = 0x68;

// Error code the game coordinator sends to legacy clients.
enum : std::uint32_t { kUnsupportedClientLogon = 4 };

// Read by the guard thunk.
void* g_original_merge = nullptr;
std::uint32_t g_error_code_offset = 0;

// ---------------------------------------------------------------------------
//  Guard thunk
// ---------------------------------------------------------------------------
//  Installed in place of MergeFrom at the one call site above. __thiscall frame:
//      ecx = global message    [esp+4] = parsed message
//  Code 4: return without copying (ret 4 pops the argument, as MergeFrom does).
//  Anything else: tail-call the real MergeFrom unchanged.
__declspec(naked) void merge_guard() {
    __asm {
        mov     eax, [esp + 4]
        add     eax, g_error_code_offset
        cmp     dword ptr [eax], kUnsupportedClientLogon
        je      short drop
        mov     eax, g_original_merge
        jmp     eax
    drop:
        ret     4
    }
}

// Every address in the image where `needle` (with its terminating zero) starts.
std::vector<std::uint8_t*> find_bytes(const CodeSpan& span, const void* needle, std::size_t size) {
    std::vector<std::uint8_t*> hits;
    if (span.size < size) return hits;
    const auto* bytes = static_cast<const std::uint8_t*>(needle);
    for (std::size_t i = 0; i + size <= span.size; ++i) {
        if (span.data[i] == bytes[0] && std::memcmp(span.data + i, bytes, size) == 0) {
            hits.push_back(span.data + i);
        }
    }
    return hits;
}

const wchar_t* wait_for_client(CodeSpan& image) {
    for (unsigned waited = 0; waited <= kClientWaitMs; waited += kClientPollMs) {
        for (const wchar_t* name : kClientModules) {
            image = module_image(name);
            if (!image.empty()) return name;
        }
        Sleep(kClientPollMs);
    }
    return nullptr;
}

class GcUnsupportedClientLogonPatch final : public IPatch {
public:
    std::string_view id() const override { return "gc-unsupported-client-logon"; }

    std::string_view description() const override {
        return "GC logon error 4 (unsupported legacy client) unknown to this build -> "
               "\"Account Error\" popup that quits the game; the error is dropped";
    }

    ApplyResult apply() override {
        CodeSpan client;
        const wchar_t* const module = wait_for_client(client);
        if (module == nullptr) return ApplyResult::not_applicable("client dll did not load");

        if (!find_bytes(client, kKnowsUnsupportedLogon, sizeof(kKnowsUnsupportedLogon)).empty()) {
            return ApplyResult::not_applicable("this build handles the unsupported-client error");
        }

        const auto strings = find_bytes(client, kLogFormat, sizeof(kLogFormat));
        if (strings.size() != 1) return ApplyResult::not_applicable("log format string not found");

        std::uint8_t push[5] = {kPushImm32};
        const auto address = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(strings.front()));
        std::memcpy(push + 1, &address, sizeof(address));
        const auto pushes = find_bytes(client, push, sizeof(push));
        if (pushes.size() != 1) return ApplyResult::not_applicable("log format string not referenced once");

        std::uint8_t* const log_push = pushes.front();
        if (log_push - client.data < 3 || log_push[-3] != kPushEcxDisp8[0] ||
            log_push[-2] != kPushEcxDisp8[1] || log_push[-1] >= kMaxErrorCodeOffset) {
            return ApplyResult::not_applicable("errorcode push not found before the log call");
        }
        const std::uint32_t error_code_offset = log_push[-1];

        const auto pattern = Pattern::compile(kMergeSignature);
        if (!pattern) return ApplyResult::failed("internal: merge signature failed to compile");
        const CodeSpan window{log_push, kMergeSearchWindow};
        const std::vector<std::uint8_t*> hits = pattern->find_all(window);
        if (hits.size() != 1) return ApplyResult::not_applicable("merge call not found after the log call");

        std::uint8_t* const site = hits.front();
        if (site[kPushRegOffset] != kPushEsi && site[kPushRegOffset] != kPushEdi) {
            return ApplyResult::not_applicable("unexpected argument push before the merge call");
        }
        std::uint8_t* const call = site + kCallOpcodeOffset;
        const auto target = decode_rel32_target(call, 0xE8);
        if (!target) return ApplyResult::not_applicable("merge call is not a rel32 CALL");
        if (*target == static_cast<void*>(&merge_guard)) {
            return ApplyResult::already("merge call already redirected to guard");
        }

        g_error_code_offset = error_code_offset;
        g_original_merge = *target;
        if (!redirect_call(call, reinterpret_cast<void*>(&merge_guard))) {
            return ApplyResult::failed("failed to rewrite call displacement");
        }

        char buf[160];
        std::snprintf(buf, sizeof(buf), "%ls: merge call at %p redirected (errorcode at +0x%X)",
                      module, static_cast<void*>(call), error_code_offset);
        return ApplyResult::applied(buf);
    }
};

}  // namespace

std::unique_ptr<IPatch> make_gc_unsupported_client_logon_patch() {
    return std::make_unique<GcUnsupportedClientLogonPatch>();
}

}  // namespace csgopatch
