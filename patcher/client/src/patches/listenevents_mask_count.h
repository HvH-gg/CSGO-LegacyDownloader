#pragma once

#include "patch/patch.h"

#include <memory>

namespace csgopatch {

/// Fix for the CLC_ListenEvents event-mask over-count out-of-bounds write.
///
/// A client tells the server which game events it wants via CLC_ListenEvents,
/// whose payload is a packed array of event-mask words. The receiver copies
/// those words into a fixed bit vector sized `MAX_EVENT_NUMBER` (512) bits = 16
/// words, but the incoming word count is not clamped to 16 — a crafted message
/// writes past the fixed vector. Because this is parsed by whoever *receives*
/// the message, the out-of-bounds write lands in the server process.
///
/// The fix guards the message's ReadFromBuffer: after the original parse it caps
/// the decoded word count at 16, so the subsequent copy can never exceed the bit
/// vector. The message vtable is located by RTTI (the class name is stable
/// across builds) and only its parser slot is redirected; the parser prologue is
/// verified before the swap, so a changed build is left untouched.
///
/// The same engine code runs in a listen server (inside the client's engine)
/// and in a dedicated server, so this patch applies in both.
std::unique_ptr<IPatch> make_listenevents_mask_count_patch();

}  // namespace csgopatch
