// The pen of a browser page (page_pen.h): what the page paints over the ink of the app window.
#include "runtime/blueprint_runtime/page_pen.h"

#include <doctest/doctest.h>

namespace {

using caliper_host::PagePen;
using nlohmann::json;
namespace cb = caliper_builder;

struct Page {
    PagePen pen{"page-a"};
    cb::PageInk ink;

    Page() {
        ink.panel = "draw_pad";
        ink.pixels.assign(784, 0.0f);
        ink.writable = ink.connected = true;
        show();
    }
    void show() { pen.show(std::make_shared<const cb::PageInk>(ink)); }
    // The app window has this part of the page's input.
    void take(std::uint64_t gesture, std::size_t points, bool open) {
        ink.taken["page-a"] = {gesture, points, open};
        show();
    }
    json stroke() const {
        caliper_ui::UiFrameInput input;
        pen.prepare(input);
        CHECK(input.page_command == "stroke.edit");   // each other command of the pad stays in the page
        return input.props.at("stroke");
    }
    std::vector<json> edit(std::vector<json> input) {
        const auto now = stroke();
        return pen.intake({{"revision", now.at("revision").get<int>() + 1}, {"epoch", now.at("epoch")}, {"input", input}});
    }
    static json points(int gesture, std::vector<double> points, double radius = 1.95) {
        return {{"gesture", gesture}, {"action", "ink"}, {"erase", false}, {"radius", radius}, {"points", points}};
    }
    static json end(int gesture, const char* action) { return {{"gesture", gesture}, {"action", action}}; }
};

}  // namespace

TEST_CASE("PagePen sends each input one time and paints it until the ink has it") {
    Page page;
    CHECK(page.pen.on("draw_pad"));
    CHECK_FALSE(page.pen.on("evidence"));
    const auto first = page.edit({Page::points(1, {10, 12})});
    REQUIRE(first.size() == 1);
    CHECK(first[0] == json{{"window", "page-a"}, {"panel", "draw_pad"}, {"gesture", 1}, {"action", "ink"},
                           {"erase", false}, {"radius", 1.95}, {"points", {{10.0, 12.0}}}});
    page.edit({Page::points(1, {10.5, 12, 11, 12}), Page::points(1, {11.5, 12})});
    auto stroke = page.stroke();
    CHECK(stroke.at("gesture") == 1);
    REQUIRE(stroke.at("input").size() == 3);
    CHECK(stroke.at("input")[0].at("begins") == true);
    CHECK(stroke.at("input")[1].at("begins") == false);
    CHECK(stroke.at("strokes").empty());

    // The ink has the first command and one point of the second one. The rest goes on from that point.
    page.take(1, 2, true);
    stroke = page.stroke();
    REQUIRE(stroke.at("input").size() == 2);
    CHECK(stroke.at("input")[0].at("points") == json({11.0, 12.0}));
    CHECK(stroke.at("input")[0].at("begins") == false);
    CHECK(stroke.at("strokes") == json{{{"window", "page-a"}, {"gesture", 1}, {"x", 10.5}, {"y", 12.0}}});
    page.take(1, 4, true);
    CHECK(page.stroke().at("input").empty());

    page.edit({Page::end(1, "release")});
    CHECK(page.stroke().at("gesture") == 0);
    CHECK(page.stroke().at("last_gesture") == 1);
    CHECK(page.stroke().at("input").size() == 1);
    page.take(1, 4, false);
    CHECK(page.stroke().at("input").empty());
    CHECK(page.stroke().at("strokes").empty());
}

TEST_CASE("PagePen gives a button to the pad and paints it until the ink has it") {
    Page page;
    const auto sent = page.edit({{{"gesture", 1}, {"action", "stamp"}, {"digit", 7}}});
    REQUIRE(sent.size() == 1);
    CHECK(sent[0] == json{{"window", "page-a"}, {"panel", "draw_pad"}, {"gesture", 1}, {"action", "stamp"}, {"digit", 7}});
    REQUIRE(page.stroke().at("input").size() == 1);
    CHECK(page.stroke().at("input")[0].at("digit") == 7);
    page.edit({Page::points(2, {3, 4})});
    // The stamp is complete when the ink has a part of the next gesture.
    page.take(2, 1, true);
    CHECK(page.stroke().at("input").empty());
}

TEST_CASE("PagePen removes what the pad did not take") {
    Page page;
    page.edit({Page::points(1, {10, 12}), Page::end(1, "release")});
    page.edit({Page::points(2, {20, 12})});
    const auto epoch = page.stroke().at("epoch").get<int>();
    SUBCASE("A cancel hides the points of its gesture at once") {
        const auto sent = page.edit({Page::end(2, "cancel")});
        REQUIRE(sent.size() == 1);
        CHECK(sent[0].at("action") == "cancel");
        const auto input = page.stroke().at("input");
        REQUIRE(input.size() == 3);
        CHECK(input[0].at("gesture") == 1);
        CHECK(input[2].at("action") == "cancel");
    }
    SUBCASE("A refused command ends only its own gesture") {
        page.pen.refused(1);
        CHECK(page.stroke().at("input").size() == 1);
        CHECK(page.stroke().at("gesture") == 2);
        CHECK(page.stroke().at("epoch") == epoch);
        page.pen.refused(2);
        CHECK(page.stroke().at("input").empty());
        CHECK(page.stroke().at("gesture") == 0);
        CHECK(page.stroke().at("epoch") == epoch + 1);
    }
    SUBCASE("The app window closed the gesture") {
        page.take(2, 1, false);
        CHECK(page.stroke().at("input").empty());
        CHECK(page.stroke().at("gesture") == 0);
        CHECK(page.stroke().at("epoch") == epoch + 1);
        // The pad starts the next gesture after the last one.
        CHECK(page.stroke().at("last_gesture") == 2);
        CHECK(page.edit({Page::points(3, {5, 5})}).size() == 1);
    }
    SUBCASE("The pad takes no ink now") {
        page.ink.writable = false;
        page.show();
        CHECK(page.stroke().at("input").empty());
        CHECK(page.stroke().at("writable") == false);
        CHECK(page.edit({Page::points(3, {5, 5})}).empty());
    }
    SUBCASE("The app window shows no pad") {
        page.pen.show(nullptr);
        CHECK_FALSE(page.pen.on("draw_pad"));
    }
    SUBCASE("An edit that the page drew before the drag ended") {
        page.pen.refused(2);
        const auto now = page.stroke();
        CHECK(page.pen.intake({{"revision", now.at("revision").get<int>() + 1}, {"epoch", epoch},
                               {"input", {Page::points(2, {6, 6})}}}).empty());
    }
}
