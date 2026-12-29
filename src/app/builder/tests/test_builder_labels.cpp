// Checks that shortened Builder labels preserve whole UTF-8 characters before the ellipsis.
#include "app/builder/node_editor_draw.h"
#include "support/headless_landing_ui.h"

#include <doctest/doctest.h>

#include <cfloat>
#include <string>

TEST_CASE("Builder labels keep whole UTF-8 characters at the ellipsis") {
    struct LabelUi : HeadlessLandingUi {
        ~LabelUi() { sternbild::release_fonts(); }
    } ui;
    ui.frame([] {
        auto* font = ImGui::GetFont();
        const float size = ImGui::GetFontSize();
        const auto width = [=](const std::string& text) {
            return font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x;
        };
        const std::string prefix = u8"A\U00020000";
        const std::string expected = prefix + u8"…";
        // The cut follows a four-byte character and can also precede one.
        for (const auto* suffix : {"XWW", u8"\U00020001WW"}) {
            CAPTURE(suffix);
            const auto label = prefix + suffix;
            REQUIRE(width(label) > width(expected));
            CHECK(caliper_host::fit_builder_label(font, size, label, width(expected)) == expected);
            CHECK(caliper_host::fit_builder_label(font, size, label, width(label)) == label);
        }
    });
}
