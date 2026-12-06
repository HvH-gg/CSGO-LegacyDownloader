#pragma once

#include "patch/patch.h"

#include <memory>

namespace csgopatch {

/// Fix for the CELT voice-codec negative version index (svc_VoiceInit).
///
/// A server picks the voice codec and its version with svc_VoiceInit. The CELT
/// codec (vaudio_celt.dll) uses that version as an index into its table of codec
/// modes, but bounds it with a *signed* `version < 4` only. A negative version
/// passes, reads a mode entry from before the table, and the frame size taken from
/// it drives a stack overflow in the client: code execution from a malicious
/// server.
///
/// The fix turns that one signed compare into an unsigned one, so a negative
/// version takes the codec's existing init-failure path. Versions 0..3 are
/// unaffected. vaudio_celt.dll is only mapped when a server asks for voice, so the
/// patch loads and pins it first; see the .cpp.
std::unique_ptr<IPatch> make_celt_version_negative_index_patch();

}  // namespace csgopatch
