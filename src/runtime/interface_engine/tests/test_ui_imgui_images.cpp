// Both image buttons record the displayed bounds even without a source texture.
#include "runtime/interface_engine/ui_imgui_images.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_imgui_internal.h"
#include "runtime/interface_engine/ui_raw_source.h"
#include "../../../../tests/support/interface_engine/imgui_frame.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <cstdint>
#include <vector>

TEST_CASE("image buttons retain their own size and pick space without a texture pool") {
    using namespace caliper_ui;
    test::ImGuiFrame frame;
    const UiLookColors look;
    std::vector<UiWidgetRect> widgets;
    ImGuiUiBackend ui(look, {}, ImGui::GetIO().DisplaySize, widgets);
    UiImageOptions opts;
    opts.key = UiPickKey::from_int(4);
    const std::uint32_t pixel = IM_COL32_WHITE;
    const auto color = ui.image_ex("", 1, 1, &pixel, 12, 6, opts);
    const std::uint8_t values[3][7] = {};
    UiSourceImageRequest source;
    source.source.source_id = "weights";
    source.source.shape = {3, 7};
    source.source.dtype = UiRawDType::u8;
    source.source.data = &values[0][0];
    source.source.byte_len = sizeof(values);
    const auto tensor = ui.image_source("matrix", source, 0, 0);

    REQUIRE(widgets.size() == 2);
    CHECK(widgets[0].label == "##image");
    CHECK(widgets[0].rect[2] == 12);
    CHECK(widgets[0].rect[3] == 6);
    CHECK(color.space == "default");
    CHECK(widgets[1].label == "matrix");
    CHECK(widgets[1].rect[2] == 7);
    CHECK(widgets[1].rect[3] == 3);
    CHECK(tensor.space == "weights");
}
