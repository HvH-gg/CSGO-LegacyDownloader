#pragma once

#include "patch/patch.h"

#include <memory>

namespace csgopatch {

/// Keeps the game open when Valve's game coordinator rejects the legacy client.
///
/// Today the CS:GO game coordinator answers a legacy client's logon with
/// CMsgGCCStrike15_v2_ClientLogonFatalError, error code 4 ("unsupported client
/// logon"). The 2023 client knows that code and only shows the "CS:GO Legacy
/// Version" notice. The 2016 / 2018 / 2019 / 2020 clients predate it: an unknown
/// code falls through to the "Account Error: Your game launch configuration doesn't
/// match your account configuration" popup, whose OK button runs `quit`.
///
/// The fix drops a logon fatal error with code 4 before the client stores it, so
/// no popup is shown and the game keeps running without the game coordinator
/// (inventory, loadout and matchmaking stay unavailable, as on the 2023 client).
/// Every other error code is handled as before. client.dll (or
/// client_panorama.dll) is mapped after engine.dll, so the patch waits for it.
std::unique_ptr<IPatch> make_gc_unsupported_client_logon_patch();

}  // namespace csgopatch
