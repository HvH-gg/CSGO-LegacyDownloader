#include "patch/registry.h"

#include "patches/listenevents_mask_count.h"
#include "sys/log.h"

// The client-only fixes are not part of the dedicated-server plugin build
// (LEGACYFIX_SERVER_PLUGIN). They target the Windows client; _WIN32 alone can't
// tell the Windows plugin build apart from the Windows client build.
#if !defined(LEGACYFIX_SERVER_PLUGIN)
#include "patches/celt_version_negative_index.h"
#include "patches/challenge_key_overflow.h"
#include "patches/classinfo_negative_index.h"
#include "patches/decalprecache_count_clamp.h"
#include "patches/gc_unsupported_client_logon.h"
#include "patches/mdl_studiohdr2_oob.h"
#include "patches/splitscreen_slot_oob.h"
#endif

namespace csgopatch {

PatchRegistry PatchRegistry::with_builtin_patches() {
    PatchRegistry registry;
#if !defined(LEGACYFIX_SERVER_PLUGIN)
    // Client-side fixes: server -> client (and relayed client -> client) remote
    // code execution. Add new patches here; the apply loop and reporting pick
    // them up automatically. These target the Windows client only.
    registry.add(make_challenge_key_overflow_patch());
    registry.add(make_splitscreen_slot_oob_patch());
    registry.add(make_mdl_studiohdr2_oob_patch());
    registry.add(make_classinfo_negative_index_patch());
    registry.add(make_decalprecache_count_clamp_patch());
    registry.add(make_celt_version_negative_index_patch());
    // Also covers a listen server hosted from inside the client's engine.
    registry.add(make_listenevents_mask_count_patch());
    // Not a security fix: keeps the game open when the game coordinator rejects
    // the legacy client. Last, because it waits for the client dll to load.
    registry.add(make_gc_unsupported_client_logon_patch());
#endif
    return registry;
}

PatchRegistry PatchRegistry::with_server_patches() {
    PatchRegistry registry;
    // Fixes for bugs parsed by the server process (a malicious or relayed client
    // -> server message). Shipped in the dedicated-server plugin.
    registry.add(make_listenevents_mask_count_patch());
    return registry;
}

void PatchRegistry::add(std::unique_ptr<IPatch> patch) {
    if (patch) patches_.push_back(std::move(patch));
}

ApplySummary PatchRegistry::apply_all() {
    ApplySummary summary;
    for (const auto& patch : patches_) {
        ApplyResult result = patch->apply();
        const char* id = patch->id().data();
        const char* detail = result.detail.c_str();
        summary.outcomes.push_back({std::string(patch->id()), result.status});
        switch (result.status) {
            case ApplyStatus::Applied:
                ++summary.applied;
                Log::info("patch '%s' applied: %s", id, detail);
                break;
            case ApplyStatus::AlreadyApplied:
                ++summary.already;
                Log::info("patch '%s' already applied: %s", id, detail);
                break;
            case ApplyStatus::NotApplicable:
                ++summary.not_applicable;
                Log::warn("patch '%s' not applicable: %s", id, detail);
                break;
            case ApplyStatus::Failed:
                ++summary.failed;
                Log::error("patch '%s' FAILED: %s", id, detail);
                break;
        }
    }
    Log::info("apply_all done: %d applied, %d already, %d n/a, %d failed",
              summary.applied, summary.already, summary.not_applicable, summary.failed);
    return summary;
}

}  // namespace csgopatch
