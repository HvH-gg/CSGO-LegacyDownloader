#pragma once

#include "patch/patch.h"

#include <memory>

namespace csgopatch {

/// Fix for the SVCMsg_ClassInfo negative class-index out-of-bounds write.
///
/// When a server sends its class table, the client builds a per-class info
/// array sized to the server-supplied class count. For each entry it reads the
/// server-controlled class id and validates it against that count — but only
/// the upper bound is checked, with a *signed* comparison. A negative class id
/// passes the check and is then used as `classArray + 16 * id`, producing an
/// out-of-bounds write from a malicious server.
///
/// The fix turns the single signed upper-bound comparison into an unsigned one,
/// so a negative id becomes a huge unsigned value, fails the bound, and takes
/// the engine's existing "invalid class index" reject path. In-range ids are
/// completely unaffected. See the .cpp for the exact instruction and builds.
std::unique_ptr<IPatch> make_classinfo_negative_index_patch();

}  // namespace csgopatch
