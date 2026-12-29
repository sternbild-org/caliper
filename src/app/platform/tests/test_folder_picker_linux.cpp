#include "app/platform/folder_picker.h"
#include <doctest/doctest.h>

TEST_CASE("a hidden folder request waits for the input driver") {
    const auto choose = caliper_host::native_folder_chooser(nullptr, true);
    REQUIRE(choose);
    bool answered = false;
    choose({"Open", {}, true}, [&](caliper_host::FolderChooser::Result) { answered = true; });
    CHECK_FALSE(answered);
}
