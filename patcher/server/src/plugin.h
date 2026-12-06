// Metamod:Source plugin for existing CS:GO legacy dedicated servers. On load it
// applies the server-side runtime security patches from the shared patcher
// registry (PatchRegistry::with_server_patches) in place, so a running server is
// protected without re-downloading or replacing its binaries. See server/README.md.
#pragma once

#include <ISmmPlugin.h>

class VulnPatchPlugin : public ISmmPlugin {
public:
    bool Load(PluginId id, ISmmAPI* ismm, char* error, size_t maxlen, bool late) override;
    bool Unload(char* error, size_t maxlen) override;

    const char* GetAuthor() override      { return "HvH.gg"; }
    const char* GetName() override         { return "CSGO Legacy Vuln Patch"; }
    const char* GetDescription() override  { return "Applies runtime security patches to a CS:GO legacy dedicated server"; }
    const char* GetURL() override          { return "https://hvh.gg"; }
    const char* GetLicense() override      { return "Proprietary"; }
    const char* GetVersion() override      { return "1.3.3"; }
    const char* GetDate() override         { return __DATE__; }
    const char* GetLogTag() override       { return "LEGACYFIX"; }

    // Built against Metamod:Source 1.12 headers (plugin API 16), but reports 15 so
    // Metamod 1.10, which most legacy servers run, loads it too (1.10 refuses API
    // > 15; 1.11/1.12 accept 14..16). 15 -> 16 changed nothing in the ISmmPlugin
    // or ISmmAPI vtables (only FormatIface's length type, unsigned int -> size_t,
    // the same size on x86), and the plugin uses no SourceHook.
    int GetApiVersion() override           { return 15; }
};

extern VulnPatchPlugin g_VulnPatchPlugin;

PLUGIN_GLOBALVARS();
