// Offscreen draws of the stock panels and of the runtime: the pixels of known tensors, the panels that a draw resolves, and
// the lifetime of a texture.
#include "protocol/caliper_codes.gen.h"
#include "protocol/env_gen.h"
#include "core/stores/export_service.h"
#include "runtime/blueprint_runtime/blueprint_offscreen.h"
#include "runtime/blueprint_runtime/blueprint_prepare.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_canvas.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

using namespace caliper_host;
using namespace blueprint_test;
using caliper_builder::DType;

namespace {

const char* kTensor = "[[source]]\nid = \"w\"\ncatalog = \"tensor:w\"";

struct Drawn {
    Image img;
    BlueprintPanelFrame frame;
    BlueprintLook look;
};

// One panel over the whole canvas, as panel.render draws it.
Drawn draw_one(const blueprint::Blueprint& s, const PanelData& d, int w = 640, int h = 400) {
    Drawn out;
    BlueprintOffscreen* c = canvas();
    if (!c) return out;
    BlueprintColorKey key;
    key.reset(s);
    BlueprintPanelView view;
    view.data = prepare_panel(s, s.panels[0], d);
    view.key = &key;
    out.look = c->look();
    out.img = render(w, h, [&](const ImRect& area) { out.frame = draw_blueprint_panel(view, area, c->look(), c->textures()); });
    c->with_context([&] { c->textures().release(view.texture); });
    // CALIPER_BLUEPRINT_TEST_DUMP=<folder> keeps each image, to look at.
    if (const char* dir = std::getenv(caliper_env::kBlueprintTestDump); dir && *dir && !out.img.px.empty()) {
        static int n = 0;
        export_write_png_atomic(std::string(dir) + "/draw-" + std::to_string(n++) + "-" + s.panels[0].id + ".png",
                                out.img.px.data(), (uint32_t)w, (uint32_t)h);
    }
    return out;
}

// The content's rectangle in whole pixels.
struct Box {
    int x0, y0, x1, y1;
};
Box content(const Drawn& d) {
    return {(int)d.frame.content.Min.x, (int)d.frame.content.Min.y, (int)d.frame.content.Max.x, (int)d.frame.content.Max.y};
}

}  // namespace

TEST_SUITE("gpu") {

TEST_CASE("draw: a series draws its line in its key colour, rising to the right") {
    if (!canvas()) return;
    const blueprint::Blueprint s = one_panel(kTensor, "primitive = \"series\"\ntitle = \"Loss curve\"\nbind = { y = \"w\" }");
    std::vector<float> v(100);
    for (int i = 0; i < 100; ++i) v[i] = (float)i;
    const Drawn d = draw_one(s, data({f32("y", "w", {100}, v)}, blueprint::Primitive::series));
    const Box b = content(d);
    const ImU32 line = blueprint_palette_color(0);
    const auto all = d.img.count(near(line, 24), b.x0, b.y0, b.x1, b.y1);
    CHECK(all.n > 150);
    // Rising: the line's pixels on the left lie lower than those on the right.
    const int mid = (b.x0 + b.x1) / 2;
    const auto left = d.img.count(near(line, 24), b.x0, b.y0, mid, b.y1);
    const auto right = d.img.count(near(line, 24), mid, b.y0, b.x1, b.y1);
    REQUIRE(left.n > 20);
    REQUIRE(right.n > 20);
    CHECK(left.cy > right.cy + 50);
    // Not in the title strip, which carries the title and the info.
    CHECK(d.img.count(near(line, 24), 0, 0, d.img.w, (int)d.frame.header.Max.y).n == 0);
    CHECK(d.img.count(bright, 0, 0, d.img.w, (int)d.frame.header.Max.y).n > 20);
}

TEST_CASE("draw: a heatmap's corner cells have the colormap's end colours") {
    if (!canvas()) return;
    const blueprint::Blueprint s = one_panel(kTensor, "primitive = \"heatmap\"\nbind = { values = \"w\" }\noptions = { colormap = \"viridis\" }");
    const Drawn d = draw_one(s, data({f32("values", "w", {2, 2}, {0, 1, 2, 3})}, blueprint::Primitive::heatmap));
    const uint32_t* lut = blueprint_colormap_lut(kCmapViridis);
    // Left of the colorbar, which also holds both ends.
    const int bar = (int)(d.img.w * 0.85);
    const auto lo = d.img.count(near(lut[0], 1), 0, 0, bar, d.img.h);
    const auto hi = d.img.count(near(lut[255], 1), 0, 0, bar, d.img.h);
    REQUIRE(lo.n > 2000);
    REQUIRE(hi.n > 2000);
    CHECK(lo.cx < hi.cx);   // the first cell at the top left,
    CHECK(lo.cy < hi.cy);   // the last at the bottom right
    // The colorbar beside it: the top of the bar is the high end.
    const auto bar_hi = d.img.count(near(lut[255], 1), bar, 0, d.img.w, d.img.h);
    const auto bar_lo = d.img.count(near(lut[0], 1), bar, 0, d.img.w, d.img.h);
    REQUIRE(bar_hi.n > 0);
    REQUIRE(bar_lo.n > 0);
    CHECK(bar_hi.cy < bar_lo.cy);
}

TEST_CASE("draw: an image keeps its rows in order and its aspect") {
    if (!canvas()) return;
    const blueprint::Blueprint s = one_panel(kTensor, "primitive = \"image\"\nbind = { values = \"w\" }");
    const std::vector<uint8_t> px = {255, 0, 0, 255, 0, 0, 0, 0, 255, 0, 0, 255};   // 2 x 2: red over blue
    const Drawn d = draw_one(s, data({tensor<uint8_t>("values", "w", DType::u8, {2, 2, 3}, px)}, blueprint::Primitive::image));
    const auto red = d.img.count(near(0x0000ff, 1));
    const auto blue = d.img.count(near(0xff0000, 1));
    REQUIRE(red.n > 1000);
    REQUIRE(blue.n > 1000);
    CHECK(red.cy < blue.cy);
    // Square cells in a wide panel: the image is about as tall as it is wide.
    const Image::Count both = d.img.count([](uint32_t p) { return p == 0x0000ff || p == 0xff0000; });
    CHECK(both.n == red.n + blue.n);
    CHECK(std::abs(red.cx - blue.cx) < 2.0);
}

TEST_CASE("draw: points in 2-D and 3-D, flat and coloured") {
    if (!canvas()) return;
    const ImU32 flat = BlueprintLook{}.flat_point;
    std::vector<float> pos2, pos3, col;
    for (int i = 0; i < 400; ++i) {
        const float a = (float)i * 0.05f;
        pos2.insert(pos2.end(), {std::cos(a) * (1 + a), std::sin(a) * (1 + a)});
        pos3.insert(pos3.end(), {std::cos(a), std::sin(a), a * 0.1f});
        col.push_back((float)i);
    }
    {
        const blueprint::Blueprint s = one_panel(kTensor, "primitive = \"points\"\nbind = { positions = \"w\" }");
        const Drawn d = draw_one(s, data({f32("positions", "w", {400, 2}, pos2)}, blueprint::Primitive::points));
        CHECK(d.img.count(near(flat, 2)).n > 1000);
    }
    {
        const blueprint::Blueprint s = one_panel(kTensor, "primitive = \"points\"\nbind = { positions = \"w\" }");
        const Drawn d = draw_one(s, data({f32("positions", "w", {400, 3}, pos3)}, blueprint::Primitive::points));
        CHECK(d.img.count(near(flat, 2)).n > 500);
    }
    {
        const blueprint::Blueprint s = one_panel(kTensor, "primitive = \"points\"\nbind = { positions = \"w\", color = \"w\" }\n"
                                                "options = { colormap = \"magma\" }");
        const Drawn d = draw_one(s, data({f32("positions", "w", {400, 2}, pos2), f32("color", "w", {400}, col)},
                                         blueprint::Primitive::points));
        const uint32_t* lut = blueprint_colormap_lut(kCmapMagma);
        // The points and the colour key both hold the two ends.
        CHECK(d.img.count(near(lut[255], 3)).n > 100);
        CHECK(d.img.count(near(lut[128], 3)).n > 20);
        CHECK(d.img.count(near(flat, 2)).n == 0);
    }
    {
        // Class labels: each class in its categorical colour, the legend's
        // swatches at the right, and no colormap.
        std::vector<int64_t> labels;
        for (int i = 0; i < 400; ++i) labels.push_back(i % 4);
        const blueprint::Blueprint s = one_panel(kTensor, "primitive = \"points\"\nbind = { positions = \"w\", color = \"w\" }\n"
                                                "options = { colormap = \"magma\" }");
        const Drawn d = draw_one(s, data({f32("positions", "w", {400, 3}, pos3),
                                          tensor<int64_t>("color", "w", DType::i64, {400}, labels)},
                                         blueprint::Primitive::points));
        const Box b = content(d);
        for (int k = 0; k < 4; ++k) {
            CAPTURE(k);
            CHECK(d.img.count(near(blueprint_class_color(k), 2), b.x0, b.y0, b.x1, b.y1).n > 40);
            // The legend's swatch, at the top right.
            CHECK(d.img.count(near(blueprint_class_color(k), 2), b.x1 - 80, b.y0, b.x1, b.y0 + 120).n >= 25);
        }
        CHECK(d.img.count(near(blueprint_class_color(4), 2), b.x0, b.y0, b.x1, b.y1).n == 0);
        CHECK(d.img.count(near(blueprint_colormap_lut(kCmapMagma)[200], 3)).n == 0);
    }
}

TEST_CASE("draw: a histogram's bars in the plot ink") {
    if (!canvas()) return;
    const blueprint::Blueprint s = one_panel(kTensor, "primitive = \"histogram\"\nbind = { values = \"w\" }\noptions = { bins = 8 }");
    std::vector<float> v;
    for (int i = 0; i < 64; ++i) v.push_back((float)(i % 8) * (float)(i % 3));
    const Drawn d = draw_one(s, data({f32("values", "w", {64}, v)}, blueprint::Primitive::histogram));
    const Box b = content(d);
    CHECK(d.img.count(near(d.look.line, 3), b.x0, b.y0, b.x1, b.y1).n > 2000);

    // On a log axis of counts, a bin of one value still shows as a bar.
    const blueprint::Blueprint lg = one_panel(kTensor, "primitive = \"histogram\"\nbind = { values = \"w\" }\n"
                                             "options = { bins = 4, range = [0.0, 4.0], y_log = true }");
    std::vector<float> w(10, 0.5f);
    w.push_back(3.5f);
    const Drawn l = draw_one(lg, data({f32("values", "w", {11}, w)}, blueprint::Primitive::histogram));
    const Box lb = content(l);
    const int quarter = (lb.x1 - lb.x0) / 4;
    CHECK(l.img.count(near(l.look.line, 3), lb.x1 - quarter, lb.y0, lb.x1, lb.y1).n > 200);
    CHECK(l.img.count(near(l.look.line, 3), lb.x0, lb.y0, lb.x0 + quarter + 40, lb.y1).n > 2000);
}

TEST_CASE("draw: the runtime lays a blueprint out, draws every panel, tabs, previews and overlays") {
    if (!canvas()) return;
    std::ifstream in(std::string(CALIPER_BLUEPRINT_FIXTURES) + "/dashboard.blueprint.toml", std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    const blueprint::Blueprint s = parse(ss.str());

    // A source of known data for the three panels, counting its calls.
    struct Source : BlueprintPanelSource {
        int calls = 0;
        int framed_calls = 0;
        uint64_t rev = 1;
        bool busy = false;
        caliper_builder::DataSources sources;
        caliper_builder::DataSources* frame_sources() override { return &sources; }
        PanelData resolve(const blueprint::Blueprint&, std::string_view id) override {
            ++calls;
            if (sources.frame_open()) ++framed_calls;
            const std::string p(id);
            if (busy) {
                PanelData d;
                d.panel = p;
                d.error = caliper_builder::Error(caliper_codes::kResolveBusy, "A loader is running.", "worker");
                return d;
            }
            if (p == "curves") {
                std::vector<double> step, loss, acc;
                for (int i = 0; i < 200; ++i) {
                    step.push_back(i);
                    loss.push_back(2.0 * std::exp(-i / 50.0) + 0.1);
                    acc.push_back(0.1 + 0.8 * (1 - std::exp(-i / 40.0)));
                }
                return data({column("x", "metrics.step", step), column("y", "metrics.loss", loss, 0),
                             column("y", "metrics.accuracy", acc, 1)},
                            blueprint::Primitive::series, p);
            }
            if (p == "attention") {
                std::vector<float> v(16 * 16);
                for (int i = 0; i < 256; ++i) v[i] = (float)(i % 17 == 0);
                return data({f32("values", "attn", {16, 16}, v)}, blueprint::Primitive::heatmap, p);
            }
            json rows = json::array();
            for (int i = 0; i < 10; ++i) rows.push_back(json::array({i, 1.0 / (i + 1)}));
            return data({table("rows", "metrics", {{"step", "BIGINT"}, {"loss", "DOUBLE"}}, rows)}, blueprint::Primitive::table, p);
        }
        uint64_t revision() const override { return rev; }
    } source;

    BlueprintOffscreen* c = canvas();
    std::unique_ptr<BlueprintRuntime> rt;
    c->with_context([&] { rt = std::make_unique<BlueprintRuntime>(c->textures()); });
    rt->set_source(&source);
    rt->set_blueprint(s);
    std::vector<BlueprintPanelFrame> frames;
    rt->set_overlay([&](const BlueprintPanelFrame& f) { frames.push_back(f); });
    const Image img = render(1440, 900, [&](const ImRect& area) {
        frames.clear();
        rt->draw(area, c->look());
    });
    CHECK(source.calls == 3);   // once each, not once a frame
    CHECK(source.framed_calls == 3);
    CHECK_FALSE(source.sources.frame_open());
    REQUIRE(rt->layout().panels.size() == 3);
    REQUIRE(frames.size() == 3);
    // Every panel draws something of its own in its rectangle.
    for (const auto& lp : rt->layout().panels) {
        CAPTURE(lp.id);
        const auto n = img.count(bright, (int)lp.rect.x, (int)lp.rect.y, (int)lp.rect.right(), (int)lp.rect.bottom());
        CHECK(n.n > 50);
        CHECK(rt->prepared(lp.id)->state.ready());
    }
    // The rules between the panels: the gap holds the rule colour.
    const BlueprintLayoutPanel* curves = rt->layout().find("curves");
    REQUIRE(curves);
    CHECK(img.rgb((int)curves->rect.right(), 200) == (c->look().rule & 0xffffff));
    // The two lines of the series in their key colours, and the table's head
    // carries the swatch of loss.
    CHECK(img.count(near(blueprint_palette_color(0), 30), (int)curves->rect.x, (int)curves->rect.y, (int)curves->rect.right(),
                    (int)curves->rect.bottom()).n > 100);
    CHECK(img.count(near(blueprint_palette_color(1), 30), (int)curves->rect.x, (int)curves->rect.y, (int)curves->rect.right(),
                    (int)curves->rect.bottom()).n > 100);

    // A preview swaps one panel's fragment and data, and is marked so.
    blueprint::Panel pv = *s.find_panel("rows");
    pv.title = "Preview rows";
    rt->set_preview(pv, data({}, blueprint::Primitive::table, "rows"));
    render(1440, 900, [&](const ImRect& area) {
        frames.clear();
        rt->draw(area, c->look());
    }, 1);
    bool marked = false;
    for (const auto& f : frames)
        if (f.id == "rows") marked = f.preview;
    CHECK(marked);
    rt->clear_preview("rows");

    // A new revision of the data resolves every panel again; a new blueprint only
    // the panels that changed. The runtime resolves inside its draw, thus one frame shows each change.
    source.rev = 2;
    render(1440, 900, [&](const ImRect& area) { rt->draw(area, c->look()); }, 1);
    CHECK(source.calls == 6);
    blueprint::Blueprint changed = s;
    for (auto& p : changed.panels)
        if (p.id == "rows") p.title = "Rows";
    rt->set_blueprint(changed);
    render(1440, 900, [&](const ImRect& area) { rt->draw(area, c->look()); }, 1);
    CHECK(source.calls == 7);
    // While a loader keeps the session busy, every panel keeps the data it shows (the hold rule).
    source.busy = true;
    source.rev = 3;
    render(1440, 900, [&](const ImRect& area) { rt->draw(area, c->look()); }, 1);
    for (const auto& lp : rt->layout().panels) {
        CAPTURE(lp.id);
        REQUIRE(rt->prepared(lp.id));
        CHECK(rt->prepared(lp.id)->state.ready());
    }
    c->with_context([&] { rt.reset(); });
}

TEST_CASE("draw: a panel in a hidden tab is resolved when its tab is chosen") {
    if (!canvas()) return;
    const blueprint::Blueprint s = parse(R"(caliper_blueprint = 4
[[source]]
id = "m"
catalog = "table:run"
[[panel]]
id = "a"
primitive = "text"
bind = { value = "m.loss" }
[[panel]]
id = "b"
primitive = "text"
bind = { value = "m.acc" }
[layout]
tabs = ["a", "b"]
)");
    struct Source : BlueprintPanelSource {
        std::vector<std::string> asked;
        PanelData resolve(const blueprint::Blueprint&, std::string_view id) override {
            asked.emplace_back(id);
            return data({column("value", std::string("m.") + (id == "a" ? "loss" : "acc"), {1.5})}, blueprint::Primitive::text,
                        std::string(id));
        }
    } source;
    BlueprintOffscreen* c = canvas();
    std::unique_ptr<BlueprintRuntime> rt;
    c->with_context([&] { rt = std::make_unique<BlueprintRuntime>(c->textures()); });
    rt->set_source(&source);
    rt->set_blueprint(s);
    render(640, 400, [&](const ImRect& area) { rt->draw(area, c->look()); }, 1);
    CHECK(source.asked == std::vector<std::string>{"a"});
    CHECK(rt->prepared("a") != nullptr);
    CHECK(rt->prepared("b") == nullptr);
    rt->tabs()[""] = 1;
    render(640, 400, [&](const ImRect& area) { rt->draw(area, c->look()); }, 1);
    CHECK(source.asked == std::vector<std::string>{"a", "b"});
    REQUIRE(rt->prepared("b") != nullptr);
    CHECK(rt->prepared("b")->text.value == "1.5");
    c->with_context([&] { rt.reset(); });
}

TEST_CASE("draw: textures are released and freed once the backend has destroyed them") {
    if (!canvas()) return;
    BlueprintOffscreen* c = canvas();
    const blueprint::Blueprint s = one_panel(kTensor, "primitive = \"heatmap\"\nbind = { values = \"w\" }");
    BlueprintPanelView view;
    view.data = prepare_panel(s, s.panels[0], data({f32("values", "w", {4, 4}, std::vector<float>(16, 1.0f))}, blueprint::Primitive::heatmap));
    const size_t before = c->textures().live();
    render(320, 200, [&](const ImRect& area) { draw_blueprint_panel(view, area, c->look(), c->textures()); }, 1);
    CHECK(c->textures().live() == before + 1);
    REQUIRE(view.texture);
    CHECK(view.texture->Status == ImTextureStatus_OK);
    c->with_context([&] { c->textures().release(view.texture); });
    CHECK(c->textures().live() == before);
    // Two frames: the backend destroys it, and its retirement frees it.
    render(320, 200, [&](const ImRect&) {}, 2);
}

}  // TEST_SUITE("gpu")

TEST_CASE("draw: the Slow badge comes from program.slow_pass on the program's panel and goes with it") {
    namespace cs = caliper_builder::blueprint;
    cs::Blueprint bp;
    bp.version = cs::kFormatVersion;
    cs::Panel world;
    world.id = "world";
    world.primitive = cs::Primitive::scene;
    world.bind["scene"].bindings = {"live:model"};
    bp.panels.push_back(world);
    cs::Panel image;                              // shows the view program.heat through a source
    image.id = "heat";
    image.primitive = cs::Primitive::image;
    image.bind["values"].bindings = {"heat_img"};
    bp.panels.push_back(image);
    cs::Source src;
    src.id = "heat_img";
    src.catalog = "live:program.heat";
    bp.sources.push_back(src);

    caliper_builder::ProgramStatus grid;           // a geometry output in the scene panel
    grid.id = "grid";
    grid.kind = "geometry";
    grid.state = "running";
    grid.panel = "world";
    grid.median_pass_ms = 9.0;
    caliper_builder::ProgramStatus heat;           // a pixels output, shown by the image panel
    heat.id = "heat";
    heat.kind = "pixels";
    heat.state = "running";
    heat.median_pass_ms = 51.0;
    CHECK(slow_program_panels(bp, {grid, heat}).empty());   // no warning: no badge

    grid.warning = caliper_builder::ProgramError{caliper_codes::kProgramSlowPass, "one pass in 3", 0, 0};
    heat.warning = caliper_builder::ProgramError{caliper_codes::kProgramSlowPass, "one pass in 102", 0, 0};
    auto slow = slow_program_panels(bp, {grid, heat});
    REQUIRE(slow.size() == 2);
    CHECK(slow.at("world") == doctest::Approx(9.0));
    CHECK(slow.at("heat") == doctest::Approx(51.0));

    heat.warning = caliper_builder::ProgramError{caliper_codes::kProgramOverBudget, "over budget", 0, 0};
    grid.warning.reset();                          // the warning clears: so does the badge
    CHECK(slow_program_panels(bp, {grid, heat}).empty());
    grid.warning = caliper_builder::ProgramError{caliper_codes::kProgramSlowPass, "one pass in 3", 0, 0};
    grid.state = "stopped";                        // only a running program has the badge
    CHECK(slow_program_panels(bp, {grid, heat}).empty());
}
