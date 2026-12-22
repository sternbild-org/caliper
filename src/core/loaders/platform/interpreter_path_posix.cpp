// PATH uses colons. A backslash is a literal character in a POSIX file name.
#include "core/loaders/interpreter_path.h"

namespace caliper_builder {
char path_list_separator() { return ':'; }
bool has_directory_separator(std::string_view name) {
    return name.find('/') != std::string_view::npos;
}
}
