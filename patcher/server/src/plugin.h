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
    const char* GetVersion() override      { return "1.3.1"; }
    const char* GetDate() override         { return __DATE__; }
    const char* GetLogTag() override       { return "LEGACYFIX"; }
};

extern VulnPatchPlugin g_VulnPatchPlugin;

PLUGIN_GLOBALVARS();
