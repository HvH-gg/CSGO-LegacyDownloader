#pragma once

#include "scan/pattern.h"

#include <cstdint>

namespace csgopatch {

/// Locates a C++ polymorphic class's primary vtable inside a loaded module by
/// its RTTI type name, without needing symbols. Used to pin a specific message
/// class's vtable (e.g. the ListenEvents parser slot) across builds where only
/// the RTTI name is stable.
///
/// `image` is the module span. `type_name` is the compiler's RTTI name for the
/// class:
///   - Windows (MSVC): the decorated type-descriptor name, e.g.
///     ".?AV?$CNetMessagePB@$0M@VCCLCMsg_ListenEvents@@$0A@$00@@".
///   - Linux (Itanium): the mangled type_info name, e.g.
///     "13CNetMessagePB..." (no leading "_ZTS").
///
/// Returns the address of the vtable's first method slot (what a `this` pointer's
/// hidden vptr points at), or nullptr if the class is not found or is ambiguous.
/// Only the complete-object vtable (RTTI offset 0) is returned.
[[nodiscard]] std::uint8_t* find_vtable_by_rtti(const CodeSpan& image,
                                                const char* type_name);

}  // namespace csgopatch
