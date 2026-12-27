// Without the independent reader, the caller tests only the copy path.
// An empty name disables mapped slots. No device or shared state is necessary.
#include <string>

std::string mapped_slot_folder(int ordinal) {
    (void)ordinal;
    return {};
}
