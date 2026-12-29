// The panel copies the outer context's Dear ImGui error callback into the piece context.
#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_imgui.h"

#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <string>

namespace {

void check_unclosed_table(const char* call, bool protected_call) {
    std::string imgui_errors;
    HeadlessLandingUi surface;
    ImGuiIO& io = surface.ctx->IO;
    io.ConfigErrorRecoveryEnableAssert = false;
    io.ConfigErrorRecoveryEnableTooltip = false;
    io.ConfigErrorRecoveryEnableDebugLog = false;
    surface.ctx->ErrorCallbackUserData = &imgui_errors;
    surface.ctx->ErrorCallback = [](ImGuiContext*, void* data, const char* message) {
        static_cast<std::string*>(data)->append(message).append("\n");
    };

    std::string source = R"luau(
return { draw = function(_ctx: UiContext)
    local opened = false
    local function open_table()
        opened = ui.begin_table("values", 1)
    end
    local function invoke()
        )luau";
    source += call;
    source += "\n    end\n";
    source += protected_call ? "    pcall(invoke)\n" : "    invoke()\n";
    source += R"luau(    assert(opened, "fixture could not open its table")
end }
)luau";

    caliper_ui::UiPanelHost host;
    host.set_piece("layout", "callback-table", source);
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);

    caliper_ui::UiPanelDrawOutput out;
    surface.frame([&] {
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("Layout");
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 size = ImGui::GetContentRegionAvail();
        out = host.draw(origin, {origin.x + size.x, origin.y + size.y}, {}, {});
        ImGui::End();
    });

    CAPTURE(out.frames);
    const bool rejected_table = out.error.code == caliper_codes::kProgramUiError &&
                                out.error.message.find("table scope") != std::string::npos;
    CHECK_MESSAGE(rejected_table, "Draw diagnostic: " << out.error.code << " " << out.error.message);
    CHECK(out.error_card);
    CHECK_MESSAGE(imgui_errors.empty(), imgui_errors);
}

void check_callback(const char* call) {
    SUBCASE("direct call") {
        check_unclosed_table(call, false);
    }
    SUBCASE("protected call") {
        check_unclosed_table(call, true);
    }
}

}  // namespace

TEST_CASE("an unclosed table in ui.row fails the panel draw") {
    check_callback("ui.row(open_table)");
}

TEST_CASE("an unclosed table in ui.column fails the panel draw") {
    check_callback("ui.column(open_table)");
}

TEST_CASE("an unclosed table in ui.group fails the panel draw") {
    check_callback("ui.group(open_table)");
}

TEST_CASE("an unclosed table in ui.field_row fails the panel draw") {
    check_callback("ui.field_row('Values', open_table)");
}

TEST_CASE("an unclosed table in ui.indent fails the panel draw") {
    check_callback("ui.indent(12, open_table)");
}

TEST_CASE("an unclosed table in ui.scroll fails the panel draw") {
    check_callback("ui.scroll('values_scroll', 240, 120, open_table)");
}
