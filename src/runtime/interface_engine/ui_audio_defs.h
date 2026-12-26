// The Luau type declarations of the audio functions of a piece. The strict check of
// a piece reads them only when audio is on (compute/live/audio_gate.h), thus a piece
// that calls audio fails its check when audio is off. The text is ui_audio_defs.d.luau,
// and the build writes the definition of the constant from it (luau_text.cmake). The
// text never changes, thus each thread can read it.
#pragma once

#include <string_view>

namespace caliper_ui {

extern const std::string_view kUiAudioDefinitions;

}  // namespace caliper_ui
