// Drive paths contain a colon. Windows accepts both separators in file names.
#include "core/loaders/interpreter_path.h"

namespace caliper_builder {
char path_list_separator() { return ';'; }
bool has_directory_separator(std::string_view name) {
    return name.find_first_of("/\\") != std::string_view::npos;
}
}
