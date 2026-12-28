// The format must consume the supplied argument with the correct type.
#include "runtime/interface_engine/ui_number_format.h"

#include <doctest/doctest.h>

#include <string_view>

TEST_CASE("numeric and integer formats accept only their own conversion letters") {
    struct Example {
        std::string_view format;
        bool number;
        bool integer;
    };
    const Example cases[] = {
        {"%%", true, true},
        {"%+08.2f%%", true, false},
        {"% .2G", true, false},
        {"%04d", false, true},
        {"%.2i", false, true},
        {"%d%f", false, false},
        {"%*f", false, false},
        {"%n", false, false},
        {std::string_view("x\0%d", 4), false, false},
    };
    for (const auto& example : cases) {
        CAPTURE(example.format);
        CHECK(caliper_ui::validate_ui_numeric_format(example.format) == example.number);
        CHECK(caliper_ui::validate_ui_int_format(example.format) == example.integer);
    }
}
