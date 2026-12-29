#pragma once
// A scene panel whose program draws the attention arcs, a piece that the blueprint holds inline. The panel keeps the versions
// that a test publishes. ArcPixels finds a pixel of one arc in the frame of a view, for a pick with one answer.
#include "runtime/blueprint_runtime/blueprint_offscreen.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/draw/draw_runtime.h"
#include "runtime/live/live_scene.h"
#include "runtime/scene/pick.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_canvas.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"
#include "runtime/blueprint_runtime/tests/entity_test_scene.h"
#include "../../../../tests/support/gfx/example_draw.h"

#include <compute/programs/pieces.h>
#include <core/session/event.h>
#include <core/session/history.h>
#include <core/session/values.h>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace blueprint_test {

namespace ex = caliper_test_pieces;
namespace cp = caliper_builder::programs;

// The attention arcs piece with its hash, as the blueprint holds it inline.
inline blueprint::Piece hashed_arcs() {
    blueprint::Piece p = ex::ring_arcs();
    p.hash = cp::piece_hash(p);
    return p;
}

template <typename T>
void keep_version(caliper_builder::StepHistory& h, const char* resource, const std::vector<T>& v, std::int64_t step) {
    caliper_builder::ResourceVersion r;
    r.step = step;
    r.count = std::uint32_t(v.size());
    r.stride = std::uint32_t(sizeof(T));
    const auto* b = reinterpret_cast<const std::uint8_t*>(v.data());
    r.bytes = std::make_shared<const std::vector<std::uint8_t>>(b, b + v.size() * sizeof(T));
    h.append_resource("tower_arcs", resource, 4, {}, std::move(r));
}

// A program ID at the pointer does not exclude a nearer entity in the pick window
// (Pieces, Selection and Picking). Use the frame's IDs to find an arc free of other geometry.
struct ArcPixels {
    using Id = std::array<std::uint32_t, 2>;   // RG32Uint holds the program and item, top row first
    std::uint32_t width, height, program;
    std::vector<std::uint8_t> ids, depth;

    explicit ArcPixels(caliper_live_views::SceneView& view)
        : width(view.width()), height(view.height()) {
        const auto draws = view.draw_runtimes();
        REQUIRE(draws.size() == 1);   // tower_arcs is the only program in these panels
        program = draws.front()->pick_id();
        REQUIRE(program != 0);   // zero is the clear ID
        auto& gfx = view.backend();
        auto read = [&](caliper_gfx::Texture target, std::vector<std::uint8_t>& bytes, size_t stride) {
            const auto rb = gfx.read_texture(target, 0, 0, width, height);
            REQUIRE(rb);
            REQUIRE(gfx.wait(gfx.last_use(target)));   // the copy must finish before take_readback
            REQUIRE(gfx.take_readback(rb, &bytes));
            REQUIRE(bytes.size() == size_t(width) * height * stride);
        };
        read(view.id_target(), ids, sizeof(Id));
        read(view.depth_target(), depth, sizeof(float));   // Depth32Float breaks ties at whole points
    }

    Id texel(std::uint32_t x, std::uint32_t y) const {
        Id id;
        std::memcpy(id.data(), ids.data() + (size_t(y) * width + x) * sizeof(id), sizeof(id));
        return id;
    }

    std::optional<std::uint32_t> item(float x, float y) const {
        // A panel coordinate at the far edge can round to the target extent.
        if (x >= float(width) || y >= float(height)) return {};
        const Id id = texel(std::uint32_t(x), std::uint32_t(y));
        if (id[0] != program) return {};
        const auto w = caliper_scene::pick_window(x, y, caliper_scene::PickWindow{}.radius, width, height);
        const auto r = caliper_scene::window_region(w, width, height);
        for (auto j = r.y; j < r.y + r.height; ++j)
            for (auto i = r.x; i < r.x + r.width; ++i) {
                const auto other = texel(i, j)[0];
                if (other != 0 && other != program) return {};
            }

        // ImGui floors mouse positions. At a pixel boundary equally close texels can
        // name different arcs. Require the window to resolve to the exact target item.
        auto region = [&](const std::vector<std::uint8_t>& bytes, size_t stride) {
            std::vector<std::uint8_t> out(size_t(r.width) * r.height * stride);
            for (std::uint32_t j = 0; j < r.height; ++j)
                std::memcpy(out.data() + size_t(j) * r.width * stride,
                            bytes.data() + (size_t(r.y + j) * width + r.x) * stride, r.width * stride);
            return out;
        };
        const auto z = region(depth, sizeof(float));
        const auto hit = caliper_scene::decode_frame_pick(region(ids, sizeof(Id)), &z, w, r,
                                                         [&](std::uint32_t p) { return p == program; });
        if (!hit || hit->item != id[1]) return {};
        return id[1];
    }
};

// A normalized pick addresses the center of the texel.
inline bool arc_pixel(caliper_live_views::SceneView& view, float* u, float* v, std::uint32_t* item) {
    const ArcPixels pixels(view);
    for (std::uint32_t y = 0; y < pixels.height; ++y)
        for (std::uint32_t x = 0; x < pixels.width; ++x)
            if (const auto arc = pixels.item(float(x) + 0.5f, float(y) + 0.5f)) {
                *u = (float(x) + 0.5f) / float(pixels.width);
                *v = (float(y) + 0.5f) / float(pixels.height);
                *item = *arc;
                return true;
            }
    return false;
}

// A source of no data: a scene panel of programs alone reads none.
struct NoData : caliper_host::BlueprintPanelSource {
    PanelData resolve(const blueprint::Blueprint&, std::string_view) override { return PanelData{}; }
    uint64_t revision() const override { return 1; }
    uint64_t generation(const blueprint::Blueprint&, std::string_view) override { return 1; }
};

// One scene panel `world` whose program tower_arcs draws the inline attention arcs: on the live
// scene `model` when `live`, else in the panel's own scene.
inline blueprint::Blueprint arcs_blueprint(bool live) {
    std::string text = "caliper_blueprint = 4\n[[panel]]\nid = \"world\"\nprimitive = \"scene\"\n";
    if (live) text += "bind = { scene = \"live:model\" }\n";
    blueprint::Blueprint s = parse(text);
    const blueprint::Piece piece = hashed_arcs();
    s.pieces.push_back(piece);
    blueprint::Program prog;
    prog.id = "tower_arcs";
    blueprint::PieceRef pin;
    pin.name = piece.name;
    pin.version = piece.version;
    pin.hash = piece.hash;
    pin.from = blueprint::PieceFrom::inline_piece;
    prog.piece = pin;
    prog.panel = "world";
    prog.bind = {{"attn0", "live:blocks.0.attn.weights"}, {"attn1", "live:blocks.1.attn.weights"}};
    s.programs.push_back(prog);
    return s;
}

// The runtime of an arcs blueprint on the canvas, with its history of the arcs at step 0.
struct ArcsPanel {
    caliper_host::BlueprintOffscreen* c;
    NoData source;
    Events events;
    caliper_builder::StepHistory history;
    caliper_builder::ValueStore values;
    std::unique_ptr<caliper_host::BlueprintRuntime> rt;
    ex::ArcResources res = ex::arc_resources();
    ArcsPanel(caliper_host::BlueprintOffscreen* canvas, const blueprint::Blueprint& s,
              caliper_host::BlueprintRuntime::SceneLayer layer)
        : c(canvas) {
        history.configure(s);
        values.reset(s);
        publish_step(res.arcs, 0);
        c->with_context([&] { rt = std::make_unique<caliper_host::BlueprintRuntime>(c->textures()); });
        rt->set_scene_layer(std::move(layer));
        rt->set_source(&source);
        rt->set_instruments(&events, nullptr);
        rt->set_instrument_state(&values, &history);
        rt->set_blueprint(s);
    }
    ~ArcsPanel() {
        c->with_context([&] { rt.reset(); });
    }
    void publish_step(const std::vector<ex::Arc>& arcs, std::int64_t step) {
        keep_version(history, "heads", res.heads, step);
        keep_version(history, "arcs", arcs, step);
        keep_version(history, "labels", res.labels, step);
    }
    void draw(int frames = 1) {
        render(1200, 520, [&](const ImRect& area) { rt->draw(area, c->look()); }, frames);
    }
    // Draws until the view of the panel runs its program; that view, or null.
    caliper_live_views::SceneView* running() {
        for (;;) {
            draw();
            caliper_live_views::SceneView* v = rt->scene_view_of("world");
            if (!v || v->draw_runtimes().empty()) continue;
            const auto& status = v->draw_runtimes()[0]->status();
            if (!status.error.ok()) return nullptr;
            if (status.state == caliper_draw::DrawState::running) return v;
        }
    }
    const caliper_builder::Event* pick_event() const {
        for (const caliper_builder::Event& e : events.got)
            if (e.kind == caliper_builder::EventKind::pick) return &e;
        return nullptr;
    }
    // Asks for a pick at an arc's pixel of the view, as a click does, and draws until the pick
    // event. The event must identify that exact item.
    nlohmann::json pick(caliper_live_views::SceneView& view, int frames_before_answer = 0,
                        const std::function<void()>& meanwhile = nullptr) {
        float u = 0, v = 0;
        std::uint32_t expected = 0;
        REQUIRE(arc_pixel(view, &u, &v, &expected));
        events.got.clear();
        REQUIRE(rt->pick_scene("world", u, v));
        for (int k = 0; k < frames_before_answer; ++k) draw();
        if (meanwhile) meanwhile();
        while (!pick_event()) draw();
        REQUIRE(pick_event() != nullptr);
        CAPTURE(pick_event()->fields.dump());
        CHECK(pick_event()->fields.at("item") == expected);
        return pick_event()->fields;
    }
};

// The camera in the words of drawn_camera_text(), without the size of the target.
inline std::string camera_now(const caliper_live_views::SceneView& v) {
    const std::string t = v.camera_text();
    return t.substr(0, t.find(" target_px"));
}

}  // namespace blueprint_test
