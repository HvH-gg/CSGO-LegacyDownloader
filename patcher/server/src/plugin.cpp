#include "plugin.h"

#include "patch/registry.h"
#include "sys/log.h"

#include <cstdio>

namespace {
bool parser_guard_installed = false;
}

VulnPatchPlugin g_VulnPatchPlugin;
PLUGIN_EXPOSE(VulnPatchPlugin, g_VulnPatchPlugin);

bool VulnPatchPlugin::Load(PluginId id, ISmmAPI* ismm, char* error, size_t maxlen, bool late) {
    PLUGIN_SAVEVARS();

    // The engine is fully mapped by the time a plugin loads, so the patches can
    // locate their targets immediately. Each patch self-validates against the
    // live binary and does nothing on a build it does not recognise, so this is
    // safe to load on any server.
    csgopatch::PatchRegistry registry = csgopatch::PatchRegistry::with_server_patches();
    const csgopatch::ApplySummary summary = registry.apply_all();
#if defined(_WIN32)
    parser_guard_installed = summary.applied > 0 || summary.already > 0;
#endif

    csgopatch::Log::info("server vuln patch: %d applied, %d already, %d n/a, %d failed",
                         summary.applied, summary.already, summary.not_applicable, summary.failed);

    // A patch that does not apply (unknown build) must never stop the server from
    // starting; only a hard write failure is worth shouting about, and even then
    // the server keeps running rather than refusing to load.
    if (!summary.clean()) {
        csgopatch::Log::error("server vuln patch: one or more patches FAILED to apply");
    }

    (void)id;
    (void)late;
    if (error != nullptr && maxlen > 0) error[0] = '\0';
    return true;
}

bool VulnPatchPlugin::Unload(char* error, size_t maxlen) {
#if defined(_WIN32)
    // The engine vtable still points at read_from_buffer_guard in this DLL.
    // Metamod must keep the DLL mapped until the server exits.
    if (parser_guard_installed) {
        if (error != nullptr && maxlen > 0)
            std::snprintf(error, maxlen, "restart the server to remove legacyfix safely");
        return false;
    }
#endif
    if (error != nullptr && maxlen > 0) error[0] = '\0';
    return true;
}
