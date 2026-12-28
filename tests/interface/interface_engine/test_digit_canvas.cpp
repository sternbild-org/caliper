// The Digit Canvas panel shows the strokes of each window in order, and its pad keeps its size and place.
#include "runtime/interface_engine/ui_vm.h"
#include "../../support/interface_engine/mnist_panels.h"
#include "../../support/interface_engine/recording_backend.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

using caliper_ui::test::pen_props;
using caliper_ui::test::read_text_file;
using caliper_ui::test::RecordingBackend;
using caliper_ui::test::set_evaluation_id;

namespace {

// The rasters of a stroke.edit: the ink, and the ink without each group of open strokes.
std::vector<std::vector<float>> edit_rasters(const caliper_ui::UiCommandCall& edit) {
    const auto& bytes = *edit.buffers.at("raw");
    REQUIRE(bytes.size() == (std::size_t(1) << edit.args.at("strokes").size()) * 784 * sizeof(float));
    std::vector<std::vector<float>> rasters(bytes.size() / (784 * sizeof(float)), std::vector<float>(784));
    for (std::size_t i = 0; i < rasters.size(); ++i)
        std::memcpy(rasters[i].data(), bytes.data() + i * 784 * sizeof(float), 784 * sizeof(float));
    return rasters;
}

// Takes the edit as the controller does.
void accept_edit(nlohmann::json& pen, const caliper_ui::UiCommandCall& edit) {
    auto rasters = edit_rasters(edit);
    pen["pixels"] = rasters.front();
    rasters.erase(rasters.begin());
    pen["rasters"] = rasters;
    pen["strokes"] = nlohmann::json::array();
    pen["gesture"] = 0;
    for (const auto& stroke : edit.args.at("strokes")) {
        pen["strokes"].push_back(stroke);
        if (stroke.at("window") == "") pen["gesture"] = stroke.at("gesture");
    }
    pen["serial"] = edit.args.at("serial");
    pen["revision"] = edit.args.at("revision");
}

}  // namespace

TEST_CASE("ui_piece: live pad repeats unconfirmed ink and submits the clamped release endpoint") {
    const auto path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT)
        / "examples/mnist/pieces/digit_draw_pad/10/ui.luau";
    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(read_text_file(path)), vm.diagnostic().message);
    struct Pad final : RecordingBackend {
        bool current = false, escape = false;
        caliper_ui::UiCanvasInput pointer;
        caliper_ui::UiCanvasInput canvas_begin(std::string_view name, float, float) override {
            current = name == "digit_pad";
            return canvas_input();
        }
        caliper_ui::UiCanvasInput canvas_input() const override {
            return current ? pointer : caliper_ui::UiCanvasInput{};
        }
        caliper_ui::UiCanvasLocalPointer canvas_local_pointer() const override {
            caliper_ui::UiCanvasLocalPointer p;
            p.x = pointer.x;
            p.y = pointer.y;
            p.hovered = pointer.hovered;
            p.active = pointer.active;
            return p;
        }
        bool escape_pressed() const override { return escape; }
    } pad;
    caliper_ui::UiFrameInput input;
    input.width = 480;
    input.height = 620;
    input.cursor.live = true;
    auto& pen = input.props["stroke"];
    pen = pen_props(nlohmann::json::object());
    auto frame = [&]() {
        ++input.frame;
        auto out = vm.frame(input, pad);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        return out;
    };
    pad.pointer.hovered = pad.pointer.active = true;
    pad.pointer.x = pad.pointer.y = 60;
    pad.pointer.pressed.left = pad.pointer.down.left = true;
    auto first = frame();
    REQUIRE(first.commands.size() == 2);
    const auto& edit = first.commands.front();
    REQUIRE(edit.name == "stroke.edit");
    REQUIRE(edit.buffers.size() == 1);
    REQUIRE(edit.args.at("strokes").size() == 1);
    CHECK(edit.args.at("replaced") == false);
    CHECK(edit_rasters(edit).back() == std::vector<float>(784));
    const auto& request = first.commands.back();
    REQUIRE(request.name == "run.eval");
    CHECK(request.args.at("reply") == "full");
    CHECK(request.args.at("expand").at("occlude").at("size") == 3);
    CHECK(request.args.at("tag") == 1);
    CHECK(request.parent_evaluation.empty());
    CHECK_FALSE(request.args.contains("key"));
    pad.pointer.pressed.left = false;
    const auto retry = frame();
    REQUIRE_FALSE(retry.commands.empty());
    CHECK(retry.commands.front().args == edit.args);
    CHECK(*retry.commands.front().buffers.at("raw") == *edit.buffers.at("raw"));
    const auto pixels = [](const auto& command) { return edit_rasters(command).front(); };
    accept_edit(pen, edit);
    CHECK(frame().commands.empty());
    SUBCASE("Release beyond the right edge") {
        pad.pointer.hovered = pad.pointer.active = pad.pointer.down.left = false;
        pad.pointer.released.left = true;
        pad.pointer.x = 800;
        auto last = frame();
        REQUIRE(last.commands.size() == 2);
        CHECK(last.commands.front().args.at("strokes").empty());
        CHECK(last.commands.front().args.at("replaced") == false);
        const auto data = pixels(last.commands.front());
        bool right_edge = false;
        for (int y = 0; y < 28; ++y) right_edge |= data[28 * y + 27] > 0;
        CHECK(right_edge);
        CHECK(*last.commands.back().buffers.at("values") != *request.buffers.at("values"));
    }
    SUBCASE("A new held press starts a gesture after a scrub") {
        input.cursor.live = false;
        pen["epoch"] = 2;
        pen["gesture"] = 0;
        pen["strokes"] = pen["rasters"] = nlohmann::json::array();
        pad.pointer.x = 135;
        pad.pointer.pressed.left = true;
        const auto held = frame();
        REQUIRE(held.commands.size() == 1);
        CHECK(held.commands.front().name == "stroke.edit");
        CHECK(held.commands.front().args.at("strokes").size() == 1);
        CHECK(edit_rasters(held.commands.front()).back() == pixels(edit));
        REQUIRE(held.cursor_writes.size() == 1);
        CHECK(held.cursor_writes.front().live == true);
    }
    SUBCASE("Escape restores the blank ink without a command to the model") {
        pad.escape = true;
        const auto cancelled = frame();
        REQUIRE(cancelled.commands.size() == 1);
        CHECK(cancelled.commands.front().args.at("replaced") == true);
        CHECK(cancelled.commands.front().args.at("strokes").empty());
        CHECK(pixels(cancelled.commands.front()) == std::vector<float>(784));
    }
}

namespace {

// One window with the pad: a pointer, the buttons, and the cells that it draws.
struct PadWindow final : RecordingBackend {
    explicit PadWindow(const nlohmann::json& changes) {
        const auto path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT) / "examples/mnist/pieces/digit_draw_pad/10/ui.luau";
        REQUIRE_MESSAGE(vm.load(read_text_file(path)), vm.diagnostic().message);
        input.width = 480;
        input.height = 620;
        input.cursor.live = true;
        input.props["stroke"] = pen_props(changes);
    }
    std::pair<float, float> avail_size() override { return {480, height}; }
    void set_cursor_pos(float x, float y) override { place = {x, y}; }
    caliper_ui::UiCanvasInput canvas_begin(std::string_view name, float w, float) override {
        on_pad = name == "digit_pad";
        if (on_pad) size = w, pad_place = place;
        return canvas_input();
    }
    caliper_ui::UiCanvasInput canvas_input() const override { return on_pad ? pointer : caliper_ui::UiCanvasInput{}; }
    caliper_ui::UiCanvasLocalPointer canvas_local_pointer() const override {
        caliper_ui::UiCanvasLocalPointer p;
        p.x = pointer.x;
        p.y = pointer.y;
        p.hovered = pointer.hovered;
        p.active = pointer.active;
        return p;
    }
    bool escape_pressed() const override { return escape; }
    bool button(std::string_view label, float, float) override { return label == press; }
    bool small_button(std::string_view label) override { return label == press; }
    void canvas_rect_filled(float x, float y, float w, float, std::uint32_t color) override {
        if (on_pad && w < size) cells[{x, y}] = color;
    }
    caliper_ui::UiFrameResult draw() {
        cells.clear();
        ++input.frame;
        auto out = vm.frame(input, *this);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        return out;
    }
    // The pointer at a cell, with the edges of the left button.
    void point(double x, double y, bool pressed, bool down, bool released) {
        pointer.hovered = pointer.active = true;
        pointer.x = static_cast<float>(x * size / 28);
        pointer.y = static_cast<float>(y * size / 28);
        pointer.pressed.left = pressed;
        pointer.down.left = down;
        pointer.released.left = released;
    }
    // The cell of the pointer, as the pad gives it: in 1/100.
    std::array<double, 2> cell() const {
        const auto rounded = [&](float v) { return std::floor(v * (28.0 / size) * 100 + 0.5) / 100; };
        return {rounded(pointer.x), rounded(pointer.y)};
    }
    nlohmann::json& pen() { return input.props["stroke"]; }
    caliper_ui::UiVm vm;
    caliper_ui::UiFrameInput input;
    caliper_ui::UiCanvasInput pointer;
    std::map<std::pair<float, float>, std::uint32_t> cells;
    std::string press;
    std::pair<float, float> place, pad_place;
    float size = 324, height = 620;
    bool on_pad = false, escape = false;
};

nlohmann::json pen_input(const char* window, int gesture, const char* action) {
    return {{"serial", 0}, {"window", window}, {"gesture", gesture}, {"action", action}, {"begins", false},
            {"erase", false}, {"radius", 1.95}, {"digit", 0}, {"points", nlohmann::json::array()}};
}

}  // namespace

TEST_CASE("ui_piece: the ink of two windows is that of their strokes in order, without the canceled ones") {
    // The app window has its own pointer, and a page sends pen.input. Each seed gives another order of their strokes and
    // buttons. A second pad paints the same order again without each canceled stroke, and its ink is the reference.
    using nlohmann::json;
    for (const unsigned seed : {1u, 2u, 3u, 5u, 8u, 13u, 21u, 34u}) {
        CAPTURE(seed);
        std::mt19937 random(seed);   // the same numbers on each platform, unlike the distributions
        const auto below = [&](unsigned n) { return random() % n; };
        const auto somewhere = [&] { return below(2801) / 100.0; };
        PadWindow app(json::object());
        app.input.can_evaluate = true;
        json log = json::array(), waiting = json::array();
        std::set<std::pair<std::string, int>> canceled;
        int own = 0, remote = 0, serial = 0;
        bool own_down = false, remote_down = false;
        double radius = 0;
        bool erase = false;
        int checks = 0, together = 0;
        const auto reference = [&] {
            json order = json::array();
            for (auto item : log) {
                if (canceled.count({item.at("window").get<std::string>(), item.at("gesture").get<int>()})) continue;
                item["serial"] = order.size() + 1;
                order.push_back(std::move(item));
            }
            PadWindow again({{"input", order}});
            again.input.can_evaluate = true;
            const auto out = again.draw();
            if (order.empty()) return std::vector<float>(784);
            REQUIRE_FALSE(out.commands.empty());
            return edit_rasters(out.commands.front()).front();
        };
        for (int step = 0; step < 70; ++step) {
            CAPTURE(step);
            const bool last = step == 69;
            const std::size_t canceled_before = canceled.size();
            // The app window first, as the pad paints it.
            app.press.clear();
            app.escape = false;
            app.pointer = {};
            if (!own_down && !last && below(3) == 0) {
                own_down = true;
                ++own;
                app.point(somewhere(), somewhere(), true, true, false);
            } else if (own_down && (last || below(6) == 0)) {
                own_down = false;
                app.point(somewhere(), somewhere(), false, false, true);
            } else if (own_down && below(8) == 0) {
                own_down = false;
                app.point(somewhere(), somewhere(), false, true, false);
                app.escape = true;
            } else if (own_down) {
                app.point(somewhere(), somewhere(), false, true, false);
            } else if (!last && below(8) == 0) {
                app.press = std::array{"Clear", "Center", "7"}[below(3)];
            }
            if (app.escape) {
                log.push_back(pen_input("app", own, "cancel"));
                canceled.insert({"app", own});
            } else if (app.pointer.active) {
                const auto at = app.cell();
                auto ink = pen_input("app", own, "ink");
                ink["begins"] = app.pointer.pressed.left;
                ink["points"] = at;
                log.push_back(std::move(ink));
                if (app.pointer.released.left) log.push_back(pen_input("app", own, "release"));
            } else if (!app.press.empty()) {
                log.push_back(pen_input("app", ++own, app.press == "Clear" ? "clear" : app.press == "Center" ? "center" : "stamp"));
                log.back()["digit"] = 7;
            }
            // Then what arrived from the page.
            const auto send = [&](json item) {
                item["serial"] = ++serial;
                waiting.push_back(item);
                log.push_back(std::move(item));
            };
            for (unsigned n = last ? 1 : below(3); n; --n) {
                if (!remote_down && !last && below(2) == 0) {
                    remote_down = true;
                    ++remote;
                    radius = 1.1 + below(210) / 100.0;
                    erase = below(4) == 0;
                } else if (remote_down && (last || below(5) == 0)) {
                    remote_down = false;
                    const bool cancel = below(2) == 0;
                    if (cancel) canceled.insert({"page", remote});
                    send(pen_input("page", remote, cancel ? "cancel" : "release"));
                    continue;
                } else if (!remote_down) {
                    if (!last && below(4) == 0) {
                        send(pen_input("page", ++remote, std::array{"clear", "center", "stamp"}[below(3)]));
                        waiting.back()["digit"] = log.back()["digit"] = 3;
                    }
                    continue;
                }
                auto ink = pen_input("page", remote, "ink");
                ink["begins"] = log.empty() || std::none_of(log.begin(), log.end(), [&](const json& item) {
                    return item.at("window") == "page" && item.at("gesture") == remote;
                });
                ink["radius"] = radius;
                ink["erase"] = erase;
                for (unsigned points = 1 + below(3); points; --points) {
                    ink["points"].push_back(somewhere());
                    ink["points"].push_back(somewhere());
                }
                send(std::move(ink));
            }
            app.pen()["input"] = waiting;
            const auto out = app.draw();
            // The host can take the edit some frames later. The pad then keeps its strokes and paints on.
            if (!last && canceled.size() == canceled_before && below(4) == 0) continue;
            const auto edit = std::find_if(out.commands.begin(), out.commands.end(),
                                           [](const auto& command) { return command.name == "stroke.edit"; });
            if (edit == out.commands.end()) continue;
            together += edit->args.at("strokes").size() == 2;
            accept_edit(app.pen(), *edit);
            waiting = json::array();
            if (canceled.size() == canceled_before && !last) continue;
            ++checks;
            CHECK(edit_rasters(*edit).front() == reference());
        }
        CHECK(app.pen().at("strokes").empty());
        CHECK(app.pen().at("serial") == serial);
        CHECK(checks > 1);
        CHECK(together > 0);
    }
}

TEST_CASE("ui_piece: the pad keeps its size and its place while a stroke is open") {
    // A review card above the status bar takes its height from the panel, and the pointer does not move.
    constexpr float kFull = 620, kWithCard = 480;
    PadWindow pad(nlohmann::json::object());
    pad.input.can_evaluate = true;
    const auto draw = [&] {
        const auto out = pad.draw();
        for (const auto& command : out.commands)
            if (command.name == "stroke.edit") accept_edit(pad.pen(), command);
        return out.commands.size();
    };
    pad.point(6, 20, true, true, false);
    CHECK(draw() > 0);
    const auto size = pad.size;
    const auto place = pad.pad_place;
    const auto same = [&] { return pad.size == size && pad.pad_place == place; };
    pad.pointer.pressed.left = false;
    for (const float height : {kWithCard, kFull, kWithCard}) {
        pad.height = height;
        CHECK(draw() == 0);
        CHECK(same());
    }
    pad.point(12, 20, false, true, false);
    CHECK(draw() > 0);
    CHECK(same());

    SUBCASE("The release ends the hold, and the ink is that of a panel without a card") {
        pad.point(12, 20, false, false, true);
        CHECK(draw() > 0);
        CHECK(same());
        PadWindow plain(nlohmann::json::object());
        plain.input.can_evaluate = true;
        for (const auto& [x, pressed, down] : {std::tuple{6, true, true}, std::tuple{12, false, true}, std::tuple{12, false, false}}) {
            plain.point(x, 20, pressed, down, !down);
            const auto out = plain.draw();
            REQUIRE_FALSE(out.commands.empty());
            accept_edit(plain.pen(), out.commands.front());
        }
        CHECK((pad.pen().at("pixels") == plain.pen().at("pixels")));  // A failure does not print the pixels.
    }
    SUBCASE("Escape ends the hold") {
        pad.escape = true;
        CHECK(draw() > 0);
        CHECK(same());
        pad.escape = false;
    }
    SUBCASE("A pad that loses the model during the stroke ends the hold with the release") {
        pad.input.can_evaluate = false;
        draw();
        CHECK(same());
        pad.point(12, 20, false, false, true);
        draw();
    }
    pad.pointer = {};
    draw();
    CHECK(pad.size < size);
    CHECK(pad.pad_place.first > place.first);
}

TEST_CASE("ui_piece: the pad of a browser page sends its input and shows it over the ink of the app window") {
    using nlohmann::json;
    // A page gets no evaluation of its own. Its host gives the ink and the input that the ink does not have.
    PadWindow page({{"remote", true}, {"writable", true}, {"window", "page-1"}, {"last_gesture", 4}});
    page.input.viewer_only = true;
    page.input.page_command = "stroke.edit";
    page.input.app_evaluates = true;
    page.point(10, 12, true, true, false);
    auto out = page.draw();
    REQUIRE(out.commands.size() == 1);
    CHECK(out.cursor_writes.empty());
    const auto edit = out.commands.front();
    CHECK(edit.name == "stroke.edit");
    CHECK(edit.buffers.empty());
    REQUIRE(edit.args.at("input").size() == 1);
    auto ink = edit.args.at("input").front();
    CHECK(ink.at("window") == "page-1");
    CHECK(ink.at("gesture") == 5);
    CHECK(ink.at("action") == "ink");
    CHECK(ink.at("begins") == true);
    CHECK(ink.at("points") == json(page.cell()));
    const auto shown = page.cells;
    CHECK_FALSE(shown.empty());

    // The input waits: the page paints it over the ink that does not have it.
    page.pointer = {};
    ink["serial"] = 1;
    page.pen().update({{"revision", 1}, {"gesture", 5}, {"input", json::array({ink})}});
    page.point(10, 12, false, true, false);
    CHECK(page.draw().commands.empty());
    CHECK(page.cells == shown);

    // The app window paints the same input, and the page shows the same cells with the ink alone.
    PadWindow app({{"input", json::array({ink})}});
    app.input.can_evaluate = true;
    const auto taken = app.draw();
    REQUIRE_FALSE(taken.commands.empty());
    accept_edit(app.pen(), taken.commands.front());
    CHECK(app.pen().at("strokes").front().at("window") == "page-1");
    page.pen().update({{"input", json::array()}, {"pixels", app.pen().at("pixels")}, {"strokes", app.pen().at("strokes")}});
    CHECK(page.draw().commands.empty());
    CHECK(page.cells == shown);

    SUBCASE("A stamp goes to the app window and not to a state") {
        page.pointer = {};
        page.press = "7";
        out = page.draw();
        CHECK(out.state_writes.empty());
        REQUIRE(out.commands.size() == 1);
        CHECK(out.commands.front().args.at("input").front().at("action") == "stamp");
        CHECK(out.commands.front().args.at("input").front().at("digit") == 7);
    }
    SUBCASE("The drag ends when the app window closed its gesture") {
        page.pen().update({{"epoch", 2}, {"gesture", 0}, {"last_gesture", 5}, {"strokes", json::array()}});
        page.point(20, 20, false, true, false);
        CHECK(page.draw().commands.empty());
        page.point(20, 20, true, true, false);
        out = page.draw();
        REQUIRE(out.commands.size() == 1);
        CHECK(out.commands.front().args.at("input").front().at("gesture") == 6);
    }
    SUBCASE("A pad that takes no ink sends nothing") {
        page.pen()["writable"] = false;
        page.press = "Clear";
        page.point(20, 20, true, true, false);
        CHECK(page.draw().commands.empty());
    }
}

TEST_CASE("ui_piece: Stroke Evidence pad records a held edit and restores the accepted live ink") {
    const auto path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT)
        / "examples/mnist/pieces/digit_draw_pad/10/ui.luau";
    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(read_text_file(path)), vm.diagnostic().message);
    struct PadBackend final : RecordingBackend {
        std::string surface;
        std::vector<std::string> labels;
        int ink_rects = 0;
        bool clear = false;
        bool center = false;
        caliper_ui::UiCanvasInput canvas_begin(std::string_view id, float w, float h) override {
            surface = id;
            return RecordingBackend::canvas_begin(id, w, h);
        }
        bool button(std::string_view label, float, float) override {
            return (clear && label == "Clear") || (center && label == "Center");
        }
        void text(std::string_view t, bool, bool) override { labels.emplace_back(t); }
        void canvas_text(float, float, std::string_view t, std::uint32_t, bool) override { labels.emplace_back(t); }
        void canvas_rect_filled(float, float, float, float, std::uint32_t) override {
            if (surface == "digit_pad") ++ink_rects;
        }
    } backend;
    caliper_ui::UiFrameInput input;
    input.width = 480;
    input.height = 620;
    input.cursor.live = false;
    input.states["stamp_digit"] = 3;
    input.props = {{"stroke", pen_props({{"revision", 4}, {"updating", true}, {"missing", true}})}};
    auto& pen = input.props["stroke"];
    std::vector<double> full(795, -0.1307 / 0.3081);
    full[0] = 10;
    std::fill(full.begin() + 785, full.end(), 0.0);
    full[785 + 7] = 0.75;
    full[785 + 2] = 0.25;
    input.tensors["eval_result"] = {{1, 795}, "f32", full};
    set_evaluation_id(input, "eval_result", std::string(32, 'a'), {}, 10);
    auto frame = [&]() {
        backend.labels.clear();
        backend.ink_rects = 0;
        ++input.frame;
        auto out = vm.frame(input, backend);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        for (const auto& write : out.state_writes) input.states[write.id] = write.value;
        return out;
    };
    auto shows = [&](std::string_view needle) {
        return std::any_of(backend.labels.begin(), backend.labels.end(),
                           [&](const std::string& label) { return label.find(needle) != std::string::npos; });
    };
    const auto held = frame();
    REQUIRE(held.commands.size() == 1);
    CHECK(held.commands.front().name == "stroke.edit");
    CHECK(held.commands.front().args.at("replaced") == true);
    CHECK(held.commands.front().args.at("strokes").empty());
    CHECK(held.commands.front().args.at("revision") == 5);
    REQUIRE(held.cursor_writes.size() == 1);
    CHECK(held.cursor_writes.front().live == std::optional<bool>{true});
    REQUIRE(held.state_writes.size() == 1);
    CHECK(held.state_writes.front().id == "stamp_digit");
    CHECK(held.state_writes.front().value == -1);
    CHECK(shows("75.0%"));
    CHECK(shows("Step 10"));
    CHECK(shows("No result at this step"));
    CHECK(backend.ink_rects > 1);

    std::vector<float> accepted(784);
    const auto& raw = *held.commands.front().buffers.at("raw");
    REQUIRE(raw.size() == accepted.size() * sizeof(float));
    std::memcpy(accepted.data(), raw.data(), raw.size());
    CHECK(*std::max_element(accepted.begin(), accepted.end()) > 0.5f);
    pen["pixels"] = accepted;
    pen["revision"] = 5;
    pen["epoch"] = 2;
    pen["missing"] = false;
    pen["request_full"] = true;
    input.cursor.live = true;
    const auto live = frame();
    REQUIRE(live.commands.size() == 1);
    CHECK(live.commands.front().name == "run.eval");
    CHECK(live.cursor_writes.empty());
    CHECK(live.state_writes.empty());
    CHECK(shows("75.0%"));
    CHECK(backend.ink_rects > 1);

    pen["request_full"] = false;
    CHECK(frame().commands.empty());
    backend.clear = true;
    const auto clear = frame();
    REQUIRE(clear.commands.size() == 1);
    CHECK(clear.commands.front().name == "stroke.edit");
    CHECK(edit_rasters(clear.commands.front()).front() == std::vector<float>(784));
    CHECK(backend.ink_rects == 1);
    CHECK(shows("75.0%"));

    // Center clips the right dot. The full request uses the exact ink left in the pad.
    backend.clear = false;
    backend.center = true;
    std::vector<float> edge(784, 0.0f), centered(784), evaluated(784);
    edge[14 * 28] = 1.0f;
    edge[14 * 28 + 27] = 0.75f;
    // The pen accepts the Clear edit (revision 6), thus the pad takes its ink from the pen again.
    pen["revision"] = 6;
    pen["pixels"] = edge;
    const auto center = frame();
    REQUIRE(center.commands.size() == 2);
    CHECK(center.commands[0].name == "stroke.edit");
    CHECK(center.commands[1].name == "run.eval");
    const auto& center_raw = *center.commands[0].buffers.at("raw");
    const auto& center_input = *center.commands[1].buffers.at("values");
    REQUIRE(center_raw.size() == centered.size() * sizeof(float));
    REQUIRE(center_input.size() == evaluated.size() * sizeof(float));
    std::memcpy(centered.data(), center_raw.data(), center_raw.size());
    std::memcpy(evaluated.data(), center_input.data(), center_input.size());
    CHECK(centered[14 * 28 + 2] == 1.0f);
    for (std::size_t i = 0; i < centered.size(); ++i)
        CHECK(evaluated[i] == static_cast<float>((centered[i] - 0.1307) / 0.3081));
}

TEST_CASE("ui_piece: Digit Canvas names what it waits for") {
    const auto path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT)
        / "examples/mnist/pieces/digit_draw_pad/10/ui.luau";
    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(read_text_file(path)), vm.diagnostic().message);
    struct PadBackend final : RecordingBackend {
        std::vector<std::string> labels;
        int marks = 0;
        float width = 320;
        std::pair<float, float> avail_size() override { return {width, 620.0f}; }
        void same_line(float, float) override { calls.push_back({"same_line"}); }
        void progress_bar(float, std::optional<std::string_view> text) override {
            if (text) labels.emplace_back(*text);
        }
        void canvas_text(float, float, std::string_view t, std::uint32_t, bool) override { labels.emplace_back(t); }
        void canvas_circle_filled(float, float, float, std::uint32_t) override { ++marks; }
    } backend;
    caliper_ui::UiFrameInput input;
    input.width = 480;
    input.height = 620;
    input.can_evaluate = true;
    input.cursor.live = true;
    auto draw = [&](float ink, bool connected) {
        input.props["stroke"] = pen_props({{"revision", ink > 0 ? 1 : 0}, {"square", 6}, {"submitted", 34},
                                           {"pixels", std::vector<float>(784, ink)}, {"connected", connected}});
        backend.labels.clear();
        backend.marks = 0;
        ++input.frame;
        const auto out = vm.frame(input, backend);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        std::vector<std::string> states;
        for (const auto& label : backend.labels)
            if (label.rfind("Draw a digit", 0) == 0 || label.rfind("Waiting for", 0) == 0) states.push_back(label);
        return states;
    };
    using States = std::vector<std::string>;
    // An empty pad waits for the person, thus it has no wait mark.
    CHECK(draw(0, false) == States{"Draw a digit or select a stamp"});
    CHECK(backend.marks == 0);
    CHECK(draw(0, true) == States{"Draw a digit or select a stamp"});
    backend.width = 160;
    CHECK(draw(0, true) == States{"Draw a digit"});
    backend.width = 320;
    CHECK(draw(1, false) == States{"Waiting for a run", "Waiting for probabilities"});
    CHECK(backend.marks == 1);
    CHECK(draw(1, true) == States{"Waiting for a result", "Waiting for probabilities"});
    CHECK(backend.marks == 1);

    // The texts from the title of the probabilities on. A "+" is a text on the line of the text before it.
    const auto probabilities = [&] {
        std::string shown;
        for (std::size_t i = 0; i < backend.calls.size(); ++i) {
            const auto& call = backend.calls[i];
            if (call.kind != "text" || (shown.empty() && call.label != "Probabilities")) continue;
            shown += (shown.empty() ? "" : backend.calls[i - 1].kind == "same_line" ? "+" : "|") + call.label;
        }
        return shown;
    };
    backend.calls.clear();
    (void)draw(1, true);
    CHECK(probabilities() == "Probabilities");

    std::vector<double> result(795, 0.0);
    result[0] = 12;
    result[785 + 7] = 1.0;
    input.tensors["eval_result"] = {{1, 795}, "f32", result};
    set_evaluation_id(input, "eval_result", std::string(32, 'a'), {}, 12);
    for (const float width : {144.0f, 160.0f, 320.0f}) {
        CAPTURE(width);
        backend.width = width;
        backend.calls.clear();
        CHECK(draw(1, true).empty());
        CHECK(probabilities() == (width < 188 ? "Probabilities|Step 12" : "Probabilities+Step 12"));
    }

    // A viewer has no ink, and it shows the same line.
    input.can_evaluate = false;
    input.props.erase("stroke");
    backend.calls.clear();
    ++input.frame;
    REQUIRE(vm.frame(input, backend).ok());
    CHECK(probabilities() == "Probabilities+Step 12");
}

TEST_CASE("ui_piece: Digit Canvas keeps the size of the prediction in a narrow card") {
    const auto path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT)
        / "examples/mnist/pieces/digit_draw_pad/10/ui.luau";
    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(read_text_file(path)), vm.diagnostic().message);
    struct CardBackend final : RecordingBackend {
        struct Text { std::string text; float left, right, top, bottom, size; };
        std::string surface;
        std::vector<Text> texts;
        float width = 320;
        std::pair<float, float> avail_size() override { return {width, 620.0f}; }
        caliper_ui::UiCanvasInput canvas_begin(std::string_view id, float w, float h) override {
            surface = id;
            return RecordingBackend::canvas_begin(id, w, h);
        }
        bool canvas_text_ex(float x, float y, std::string_view text, std::uint32_t,
                            const caliper_ui::UiCanvasTextOptions& opts, bool, std::string*) override {
            if (surface != "pred_banner" || text.empty()) return true;
            const auto [w, h] = canvas_text_size(text, opts);
            const float left = x - w * opts.align_x, top = y - h * opts.align_y;
            texts.push_back({std::string(text), left, left + w, top, top + h, opts.size});
            return true;
        }
    } backend;
    caliper_ui::UiFrameInput input;
    input.width = 480;
    input.height = 620;
    input.can_evaluate = true;
    input.cursor.live = true;
    std::vector<double> result(795, 0.0);
    result[0] = 12;
    result[785 + 7] = 1.0;
    input.tensors["eval_result"] = {{1, 795}, "f32", result};
    set_evaluation_id(input, "eval_result", std::string(32, 'a'), {}, 12);
    for (const bool updating : {false, true})
        // 144 and 153 points: a window of 800 by 600 points, and Build in a window of 1440 by 900 points.
        for (const float width : {120.0f, 144.0f, 153.0f, 200.0f, 230.0f, 260.0f, 320.0f}) {
            CAPTURE(updating);
            CAPTURE(width);
            input.props["stroke"] = pen_props({{"revision", 1}, {"square", 6}, {"submitted", 1},
                                               {"pixels", std::vector<float>(784, 1.0f)}, {"updating", updating}});
            backend.width = width;
            backend.texts.clear();
            ++input.frame;
            const auto out = vm.frame(input, backend);
            REQUIRE_MESSAGE(out.ok(), out.error.message);
            const auto& texts = backend.texts;
            const auto size = [&](const std::string& text) {
                const auto at = std::find_if(texts.begin(), texts.end(), [&](const auto& t) { return t.text == text; });
                return at == texts.end() ? 0.0f : at->size;
            };
            CHECK(size("7") >= (width < 144 ? 24 : 28));
            CHECK(size("100.0%") >= (width < 144 ? 16 : 18));
            if (width == 320) {
                CHECK(size(updating ? "PREDICTION  Updating" : "PREDICTION") > 0);
                CHECK(size("margin +100.0%") > 0);
            }
            for (std::size_t i = 0; i < texts.size(); ++i) {
                CAPTURE(texts[i].text);
                CHECK(texts[i].left >= 0);
                CHECK(texts[i].right <= width);
                for (std::size_t j = 0; j < i; ++j)
                    CHECK((texts[i].left >= texts[j].right || texts[j].left >= texts[i].right ||
                           texts[i].top >= texts[j].bottom || texts[j].top >= texts[i].bottom));
            }
        }
}

TEST_CASE("ui_piece: the read-only notice of a narrow Digit Canvas ends above the pad") {
    // A text wraps at the width of the panel, and the next item starts below it.
    struct ColumnBackend final : RecordingBackend {
        float width = 160, y = 0, notice_end = 0, pad_top = -1;
        std::pair<float, float> avail_size() override { return {width, 620.0f}; }
        std::pair<float, float> cursor_pos() override { return {0, y}; }
        void set_cursor_pos(float, float to) override { y = to; }
        void dummy(float, float h) override { y += h; }
        void text(std::string_view content, bool muted, bool mono) override {
            RecordingBackend::text(content, muted, mono);
            y += text_line_height() * std::ceil(static_cast<float>(content.size()) * 7.0f / width);
            if (content.rfind("Read-only view", 0) == 0) notice_end = y;
        }
        caliper_ui::UiCanvasInput canvas_begin(std::string_view id, float w, float h) override {
            if (id == "digit_pad") pad_top = y;
            y += h;
            return RecordingBackend::canvas_begin(id, w, h);
        }
    } backend;
    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(read_text_file(std::filesystem::path(CALIPER_TEST_SOURCE_ROOT)
        / "examples/mnist/pieces/digit_draw_pad/10/ui.luau")), vm.diagnostic().message);
    caliper_ui::UiFrameInput input;
    input.height = 620;
    input.can_evaluate = false;
    std::vector<double> stored(795, 0.0);
    stored[785 + 3] = 1.0;
    input.tensors["eval_result"] = {{1, 795}, "f32", stored, false, 1};
    set_evaluation_id(input, "eval_result", std::string(32, 'a'), {}, 12);
    for (const float width : {160.0f, 480.0f}) {
        CAPTURE(width);
        input.width = backend.width = width;
        backend.y = 0;
        ++input.frame;
        const auto out = vm.frame(input, backend);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        CHECK(backend.notice_end > 0);
        CHECK(backend.pad_top >= backend.notice_end);
    }
}
