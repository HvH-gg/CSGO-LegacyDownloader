#pragma once

#include "patch/patch.h"

#include <memory>

namespace csgopatch {

/// Fix for the decalprecache string-table over-count out-of-bounds write.
///
/// The client keeps a fixed-size decal precache array (512 entries). When the
/// decalprecache string table changes, the engine walks every string index the
/// table reports via GetNumStrings() and writes into that array at the string
/// index — with no cap beyond the table's own count. A malicious server can
/// create the decalprecache table with far more than 512 entries, so an index
/// past 511 writes out of bounds of the fixed client array.
///
/// The fix clamps GetNumStrings() to 512 for the decalprecache table (and only
/// that table) by guarding the CNetworkStringTable accessor, so every consumer
/// sees at most the array's capacity and no index can run past the end. Other
/// tables are returned unchanged. See the .cpp for how the vtable is located.
std::unique_ptr<IPatch> make_decalprecache_count_clamp_patch();

}  // namespace csgopatch
