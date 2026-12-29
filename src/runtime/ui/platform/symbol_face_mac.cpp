#include "runtime/ui/platform/symbol_face.h"
#include "runtime/ui/sternbild_fonts.h"
#include <filesystem>
#include <iostream>

namespace sternbild {
// The bundled fonts lack Command, Return and Shift. Prefer Apple Symbols.
// Its location depends on the system font set. Menlo also has these glyphs.
std::string find_symbol_face() {
    for (const char* path : {"/System/Library/Fonts/Apple Symbols.ttf",
                             "/System/Library/Fonts/Supplemental/Apple Symbols.ttf",
                             "/System/Library/Fonts/Menlo.ttc"}) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(path, ec)) return path;
    }
    std::cerr << kFontLogPrefix << "neither Apple Symbols nor Menlo found; U+2318, U+23CE"
                 " and U+21E7 will not render" << std::endl;
    return {};
}
}
