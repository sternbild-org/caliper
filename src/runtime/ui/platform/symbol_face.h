// The font lookup finds a system font for shortcut symbols.
#pragma once
#include <string>

namespace sternbild {
// Return the host font for shortcut glyphs or an empty path when the
// interface must spell out the keys.
std::string find_symbol_face();
}
