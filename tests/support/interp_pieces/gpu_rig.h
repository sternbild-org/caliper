// Tensors, frames and exports that the GPU cases of the interpretability pieces share.
#pragma once
#include <doctest/doctest.h>
#include "../../interface/boxes_match/match_rig.h"
#include "../draw_parity/parity_fixture.h"
#include "../gpu_skip.h"
#include "pieces.h"
#include "runtime/draw/draw_host.h"
#include <core/blueprint/format.h>
#include <core/session/page_snapshot.h>
#include <filesystem>
#include <fstream>

namespace interp_gpu {
namespace ip = interp_pieces;
namespace mr = match_rig;
namespace dp = draw_parity;
namespace cd = caliper_draw;
namespace cb = caliper_builder;
namespace cp = caliper_builder::programs;
namespace cs = caliper_builder::blueprint;
namespace wire = caliper_net::wire;
using caliper_net::Json;
using mr::Device;
using mr::HostTensor;
using mr::Published;

inline constexpr unsigned size = 512;
inline const Published& resource(const std::vector<Published>& resources, const std::string& name) {
    for (const auto& r : resources) if (r.id == name) return r;
    throw std::runtime_error("Missing resource: " + name);
}
template<class T> T scalar(const Published& r, unsigned row, unsigned offset, unsigned stride) {
    REQUIRE((row + 1) * stride <= r.bytes.size());
    T value;
    std::memcpy(&value, r.bytes.data() + row * stride + offset, sizeof(value));
    return value;
}
inline HostTensor text_tensor(unsigned rows, const std::string& prefix) {
    std::vector<std::uint32_t> words(rows * 16, 0);
    for (unsigned i = 0; i < rows; ++i) {
        const std::string text = prefix + std::to_string(i);
        std::memcpy(words.data() + 16 * i, text.data(), std::min<std::size_t>(text.size(), 64));
    }
    return HostTensor::of("label_text", "u32", {rows, 16}, words);
}
inline cd::FrameInputs frame(const cs::Piece& piece, const Json& params = Json::object(), unsigned side = size) {
    cd::FrameInputs in;
    in.clip_from_world = in.world_from_clip = in.view_from_world = {1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    in.viewport = {0,0,float(side),float(side)};
    in.pixel_ratio = 1;
    in.cursor_step = in.latest_step = 1;
    in.live = true;
    in.params = caliper_web::pack_params(piece,params);
    return in;
}
inline void set_resources(mr::PieceDraw& draw, const cs::Piece& piece, const std::vector<Published>& data) {
    draw.install(piece,piece.name);
    for (const auto& r : data) draw.set(r.id,r.bytes,r.count,&r);
}
inline std::pair<int,int> pixel(float x, float y) { return {int((x+1)*size*0.5f),int((1-y)*size*0.5f)}; }
inline void check_pick(const mr::PieceDraw& draw, float x, float y, unsigned item) {
    const auto [px,py] = pixel(x,y);
    REQUIRE(px >= 0); REQUIRE(py >= 0); REQUIRE(px < int(size)); REQUIRE(py < int(size));
    CHECK(mr::identity_of(draw.ids,size,px,py) == item+1);
    const auto pick = draw.rt.pick(item);
    REQUIRE(pick);
    CHECK(pick->item == item);
}
inline void write(const std::filesystem::path& path, const void* bytes, std::size_t n) {
    std::ofstream f(path,std::ios::binary);
    f.write(static_cast<const char*>(bytes),std::streamsize(n));
    REQUIRE(f.good());
}

inline void write_page_snapshot(const std::filesystem::path& out, const std::string& id, const cs::Piece& piece,
                         const std::vector<Published>& data, const nlohmann::json& params) {
    const bool hover = id == "graph_selected";
    cs::Blueprint blueprint;
    blueprint.instrument.title = hover ? "Hover Test" : "Layout Test";
    cs::Panel panel;
    panel.id = id;
    panel.primitive = cs::Primitive::scene;
    // The native reference draws only the programs. The panel's default walls add scene bounds
    // and change the program camera from normalized coordinates to a world-space fit.
    panel.options.scene.axes = false;
    panel.options.scene.labels = true;
    panel.options.scene.scale_bar = false;
    if (hover) panel.options.select = cs::StateWrite{"selected_node", "index", std::nullopt};
    blueprint.panels.push_back(std::move(panel));
    blueprint.layout = cs::LayoutNode::of_panel(id);

    cs::Program program;
    program.id = id;
    program.panel = id;
    program.piece = cs::PieceRef{piece.name, piece.version, piece.hash, cs::PieceFrom::library};
    for (const auto& input : piece.inputs) program.bind[input.name] = "live:" + input.name;
    for (auto it = params.begin(); it != params.end(); ++it) program.params[it.key()] = it->get<double>();

    cb::PageFrame frame;
    if (hover) {
        cs::StateVar selected;
        selected.id = "selected_node";
        selected.type = cs::StateType::integer;
        selected.default_value = params.at(selected.id);
        cs::Reference ref;
        ref.target = selected.id;
        program.params[selected.id] = std::move(ref);
        frame.states[selected.id] = selected.default_value;
        blueprint.states.push_back(std::move(selected));
    }
    blueprint.programs.push_back(std::move(program));
    auto resolved = std::make_shared<cb::PanelData>();
    resolved->panel = id;
    resolved->primitive = cs::Primitive::scene;
    frame.panels.push_back(std::move(resolved));

    cb::StepHistory history;
    history.configure(blueprint);
    for (const auto& resource : data) {
        cp::ElementLayout layout;
        for (const auto& desc : piece.resources)
            if (desc.id == resource.id) REQUIRE(cp::element_layout(desc.layout, &layout).ok());
        cb::ResourceVersion version;
        version.step = 1;
        version.count = resource.count;
        version.stride = layout.stride;
        version.bytes = std::make_shared<const std::vector<std::uint8_t>>(resource.bytes);
        history.append_resource(id, resource.id, 0, {}, std::move(version));
    }
    frame.cursor = history.cursor();
    frame.kept_steps = history.kept_steps();
    for (cb::KeptResource& kept : history.kept_resources()) {
        auto version = history.resource_at(kept.key, frame.cursor.latest);
        REQUIRE(version);
        frame.resources.push_back({std::move(kept), std::move(version)});
    }

    cb::PageSnapshot snapshot;
    snapshot.instrument = hover ? "hover-test" : "layout-test";
    snapshot.displayed = true;
    snapshot.blueprint_version = "fixture";
    snapshot.frame_version = "fixture";
    snapshot.blueprint_text = cs::to_snapshot_text(blueprint);
    snapshot.frame = std::move(frame);
    const nlohmann::json answer = {{"id", "fixture"}, {"ok", true}, {"result", cb::page_snapshot_json(snapshot)}};
    const std::string text = answer.dump();
    write(out / (id + ".snapshot.json"), text.data(), text.size());
}

struct Export {
    dp::Plan plan;
    std::vector<std::uint8_t> frames;
    Json expected = Json::object();
    std::filesystem::path out;
    bool page_fixtures;
    explicit Export(unsigned side = size, const std::string& subfolder = "") : page_fixtures(subfolder.empty()) {
        const char* folder = std::getenv("CALIPER_INTERP_PIECES_OUT");
        out = folder ? folder : CALIPER_INTERP_PIECES_DEFAULT_OUT;
        if (!subfolder.empty()) out /= subfolder;
        std::filesystem::create_directories(out / "app");
        plan.size = side; plan.frames = 1; plan.step = 1;
    }
    void add_frame(const wire::Message& message) {
        std::vector<std::uint8_t> bytes;
        std::string why;
        REQUIRE_MESSAGE(wire::encode(message,&bytes,&why),why);
        wire::Message decoded;
        const auto result = wire::decode(bytes.data(), bytes.size(), &decoded);
        REQUIRE_MESSAGE(result.ok(), result.reason, " ", result.message);
        dp::append_frame(&frames,bytes);
    }
    void add(const std::string& id, const cs::Piece& piece, const std::vector<Published>& data,
             const mr::PieceDraw& draw, const Json& values, const Json& picks) {
        wire::Program message;
        std::string why;
        REQUIRE(dp::instance_message(piece,id,id,values,piece.hash,&message,&why));
        if (values.size() == 0) message.params = Json();
        message.bind = Json::object();
        for (const auto& input : piece.inputs) message.bind.set(input.name,"live:"+input.name);
        cs::Piece decoded;
        cd::Instance instance;
        const auto verdict = caliper_web::decode_program(message, &decoded, &instance);
        REQUIRE_MESSAGE(verdict.ok(), verdict.code, " ", verdict.message);
        add_frame(message);
        for (const auto& r : data) {
            auto m = dp::resource_message(id,r.id,r.bytes,1);
            m.count = r.count;
            cp::ElementLayout layout;
            for (const auto& desc : piece.resources) if (desc.id == r.id) REQUIRE(cp::element_layout(desc.layout,&layout).ok());
            m.stride = layout.stride;
            add_frame(m);
        }
        {
            // The browser color and ID checks use these resources for their expected markers.
            nlohmann::json viewer = {{"id", id}, {"title", "Attribution Graph"}, {"state", "ready"}, {"error", nullptr},
                {"piece", {{"name", piece.name}, {"version", piece.version}, {"from", "library"}}},
                {"params", nlohmann::json::parse(values.dump())}, {"resources", nlohmann::json::array()}};
            viewer["instance"] = {{"op", "set"}, {"id", id}, {"panel", id},
                {"piece", nlohmann::json::parse(message.piece.dump())},
                {"manifest", nlohmann::json::parse(message.manifest.dump())},
                {"bind", nlohmann::json::parse(message.bind.dump())}, {"params", viewer["params"]},
                {"segments", nlohmann::json::parse(message.segments.dump())},
                {"common", message.common.value_or("")}, {"derive", message.derive.value_or("")}, {"draw", message.draw.value_or("")}};
            for (const auto& r : data) {
                cp::ElementLayout layout;
                for (const auto& desc : piece.resources)
                    if (desc.id == r.id) REQUIRE(cp::element_layout(desc.layout, &layout).ok());
                viewer["resources"].push_back({{"resource", r.id}, {"step", 1}, {"version", "1"},
                    {"count", r.count}, {"stride", layout.stride}, {"width", 0}, {"height", 0}, {"bytes", r.bytes}});
            }
            const auto json = viewer.dump();
            write(out / (id + ".viewer.json"), json.data(), json.size());
            if (id == "graph_selected") write(out / "hover.json", json.data(), json.size());
            if (page_fixtures && (id == "graph" || id == "graph_selected" || id == "examples_0" || id == "examples_1" || id == "logits"))
                write_page_snapshot(out, id, piece, data, viewer["params"]);
        }
        dp::ProgramPlan pp;
        pp.id = id; pp.pick_id = mr::kPiecePick; pp.inputs = frame(piece,values,plan.size);
        plan.programs.push_back(pp);
        expected.set(id,picks);
        write(out / "app" / (id+".color"),draw.color.data(),draw.color.size());
        write(out / "app" / (id+".id"),draw.ids.data(),draw.ids.size());
        REQUIRE(stbi_write_png((out / "app" / (id+".png")).string().c_str(),plan.size,plan.size,4,draw.color.data(),plan.size*4));
    }
    void finish() {
        const auto json = dp::plan_json(plan), picks = expected.dump();
        write(out/"frames.bin",frames.data(),frames.size());
        write(out/"plan.json",json.data(),json.size());
        write(out/"picks.json",picks.data(),picks.size());
    }
};
inline Export& exporter() { static Export output; return output; }
inline Json pick_at(float x, float y, unsigned item) {
    const auto [px,py] = pixel(x,y);
    Json row=Json::array(); row.push(px); row.push(py); row.push(std::uint64_t(item)); return row;
}
}
