// The Luau text of each host module, for ui_host_modules.cpp only. The files in
// host_modules/ hold the text, and the build writes the definitions of these
// constants from them (luau_text.cmake). The text never changes, thus each thread
// can read it.
#pragma once

#include <string_view>

namespace caliper_ui {

extern const std::string_view kStateTypedSource;
extern const std::string_view kAxisSource;
extern const std::string_view kColorbarSource;
extern const std::string_view kLegendSource;
extern const std::string_view kClassBarsSource;
extern const std::string_view kTensorViewSource;

}  // namespace caliper_ui
