// The strict checker reports the position of the invalid argument or method.
#include "runtime/interface_engine/ui_piece_check.h"

#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

#include <string>

TEST_CASE("ui_piece: static type-check refuses type errors with exact 1-based line and column") {
    SUBCASE("passing string to ui.slider numeric argument") {
        const std::string src =
            "--!strict\n"
            "return {\n"
            "    draw = function(ctx: UiContext): ()\n"
            "        local _v, _c = ui.slider(\"Gain\", \"bad\", 0, 1)\n"
            "    end,\n"
            "}\n";
        const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(src);
        CHECK_FALSE(res.ok());
        CHECK(res.diagnostic.code == caliper_codes::kPieceUiTypeError);
        CHECK(res.diagnostic.line == 4);
        CHECK(res.diagnostic.column == 42);
        CHECK_FALSE(res.diagnostic.message.empty());
    }

    SUBCASE("calling unknown method ui.nonexistent()") {
        const std::string src =
            "return {\n"
            "    draw = function(ctx: UiContext): ()\n"
            "        ui.nonexistent()\n"
            "    end,\n"
            "}\n";
        const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(src);
        CHECK_FALSE(res.ok());
        CHECK(res.diagnostic.code == caliper_codes::kPieceUiTypeError);
        CHECK(res.diagnostic.line == 3);
        CHECK(res.diagnostic.column == 9);
        CHECK_FALSE(res.diagnostic.message.empty());
    }
}

TEST_CASE("ui_piece: a piece loads only with the scene option values that a draw accepts") {
    // The option stands on line 4.
    const auto script = [](const std::string& option) {
        return "local declared: string = \"orbit\"\n"
               "return { draw = function(_ctx: UiContext): ()\n"
               "    if scene.begin(\"view\", 64, 64, {\n"
               "        " + option + ",\n"
               "    }) then\n"
               "        scene.finish()\n"
               "    end\n"
               "end }\n";
    };
    for (const char* option : {"up = \"y\"", "up = \"z\"", "camera = \"pan_zoom\"", "camera = \"orbit\""}) {
        CAPTURE(option);
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(script(option)), vm.diagnostic().message);
        caliper_ui::test::Backend backend;
        CHECK(vm.frame({}, backend).ok());
    }
    // A wrong value, an empty text and a variable that the script declares as a string.
    for (const std::string value : {"\"+z\"", "\"none\"", "\"\"", "declared"}) {
        for (const std::string key : {"up", "camera"}) {
            const std::string option = key + " = " + value;
            CAPTURE(option);
            caliper_ui::UiVm vm;
            CHECK_FALSE(vm.load(script(option)));
            const caliper_ui::UiDiagnostic& refused = vm.diagnostic();
            CHECK(refused.code == caliper_codes::kPieceUiTypeError);
            CHECK(refused.line == 4);
            for (const char* accepted : {key == "up" ? "\"y\"" : "\"pan_zoom\"", key == "up" ? "\"z\"" : "\"orbit\""})
                CHECK_MESSAGE(refused.message.find(accepted) != std::string::npos, refused.message);
        }
    }
}
