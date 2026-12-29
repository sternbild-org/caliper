// Shared Node Editor Case Fixtures
#pragma once

#include "app/builder/builder_pane.h"
#include "app/builder/builder_port.h"
#include "app/builder/node_editor_layout.h"
#include "app/builder/node_editor_model.h"
#include "app/builder/session_builder_port.h"
#include "app/pages/page_capture.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/interface_engine/luau_checks.h"

#include <core/blueprint/format.h>
#include <core/blueprint/validate.h>
#include <core/commands/command.h>
#include <core/commands/queue.h>
#include <core/commands/registry.h>
#include <core/error.h>
#include <core/session/session.h>
#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <ios>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace caliper_test::node_editor {

namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;
using caliper_host::BlueprintLook;
using caliper_host::BlueprintRuntime;
using caliper_host::BlueprintTextures;
using caliper_host::BuilderPane;
using caliper_host::BuilderPort;
using caliper_host::NodeGraphLayout;
using caliper_host::NodeGraphModel;
using caliper_host::PageCapture;
using caliper_host::SessionBuilderPort;
using nlohmann::json;

inline std::string read_file_text(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE_MESSAGE(in.good(), "cannot open " << path);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

inline blueprint::Blueprint parse_file(const std::string& path) {
    const auto parsed = blueprint::parse_toml(read_file_text(path));
    INFO("file: " << path);
    for (const auto& d : parsed.diagnostics) INFO("diag: " << d.code << " " << d.message << " at " << d.path);
    REQUIRE(parsed.ok());
    return parsed.blueprint;
}

inline std::string mnist_path(const std::string& name) {
    return std::string(CALIPER_MNIST_INSTRUMENTS) + "/" + name + "/" + name + ".blueprint.toml";
}

inline std::string fixture_path(const std::string& file) {
    return std::string(CALIPER_BLUEPRINT_FIXTURES) + "/" + file;
}

inline void check_no_overlaps(const NodeGraphLayout& layout, const std::string& label) {
    INFO("layout check: " << label << " (" << layout.placements.size() << " nodes)");
    for (size_t i = 0; i < layout.placements.size(); ++i) {
        const auto& a = layout.placements[i];
        CHECK(std::isfinite(a.x));
        CHECK(std::isfinite(a.y));
        CHECK(a.width > 0.0f);
        CHECK(a.height > 0.0f);
        for (size_t j = i + 1; j < layout.placements.size(); ++j) {
            const auto& b = layout.placements[j];
            const bool overlap =
                a.x < b.x + b.width && a.x + a.width > b.x && a.y < b.y + b.height && a.y + a.height > b.y;
            INFO("pair: " << a.key << " [" << a.x << "," << a.y << " " << a.width << "x" << a.height << "] vs "
                          << b.key << " [" << b.x << "," << b.y << " " << b.width << "x" << b.height << "]");
            CHECK_FALSE(overlap);
        }
    }
}

inline void check_unique_imnodes_ids(const NodeGraphModel& g) {
    std::set<int> ids;
    for (const auto& n : g.nodes) {
        CHECK(n.imnodes_id > 0);
        CHECK(ids.insert(n.imnodes_id).second);
        CHECK(n.static_attr_id > 0);
        CHECK(ids.insert(n.static_attr_id).second);
        for (const auto& p : n.inputs) {
            CHECK(p.imnodes_id > 0);
            CHECK(ids.insert(p.imnodes_id).second);
        }
        for (const auto& p : n.outputs) {
            CHECK(p.imnodes_id > 0);
            CHECK(ids.insert(p.imnodes_id).second);
        }
    }
    for (const auto& e : g.edges) {
        CHECK(e.imnodes_id > 0);
        CHECK(ids.insert(e.imnodes_id).second);
        CHECK(e.from_pin_id > 0);
        CHECK(e.to_pin_id > 0);
    }
}

// Minimal read-only in-memory BuilderPort for headless BuilderPane tests.
class ReadOnlyMemoryPort : public BuilderPort {
public:
    explicit ReadOnlyMemoryPort(blueprint::Blueprint bp, std::string id = "test") {
        set_blueprint(std::move(bp), std::move(id));
    }

    void set_blueprint(blueprint::Blueprint bp, std::string id) {
        cb::OpenBlueprint ob;
        ob.id = std::move(id);
        ob.blueprint = std::move(bp);
        ob.text = blueprint::to_toml(ob.blueprint);
        ob.dirty = false;
        open_ = std::move(ob);
        ++version_;
    }

    void set_piece_list(json result) {
        piece_list_result_ = std::move(result);
        ++version_;
    }

    std::future<cb::CommandResult> submit_edits(std::vector<cb::CommandInvocation> edits) override {
        return submit(std::move(edits.front()));   // This port refuses all edits.
    }
    std::future<cb::CommandResult> submit(cb::CommandInvocation inv) override {
        std::promise<cb::CommandResult> p;
        cb::CommandResult r;
        if (inv.name == "piece.list") {
            r = cb::CommandResult::success(inv.id, piece_list_result_);
        } else {
            ++mutating_calls;
            r.ok = false;
            r.error = cb::Error("test.readonly", "Read-only port refused submit " + inv.name, "");
        }
        p.set_value(std::move(r));
        return p.get_future();
    }

    std::optional<cb::OpenBlueprint> open_blueprint() const override { return open_; }
    blueprint::SourceResolver resolver() const override { return {}; }
    uint64_t version() const override { return version_; }
    bool can_undo() const override { return false; }
    bool can_redo() const override { return false; }

    int mutating_calls = 0;

private:
    std::optional<cb::OpenBlueprint> open_;
    json piece_list_result_ = {{"pieces", json::array()}};
    uint64_t version_ = 1;
};

// Headless Dear ImGui frame driver (no GPU backend required).
struct HeadlessImGui {
    ImGuiContext* ctx = nullptr;
    ImGuiContext* prev = nullptr;
    BlueprintLook look;
    BlueprintTextures textures;
    std::unique_ptr<BlueprintRuntime> runtime;

    HeadlessImGui(float w = 1440.0f, float h = 900.0f) {
        prev = ImGui::GetCurrentContext();
        ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(w, h);
        io.DeltaTime = 1.0f / 60.0f;
        io.Fonts->AddFontDefault();
        unsigned char* pixels = nullptr;
        int fw = 0, fh = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &fw, &fh);
        look.ui = io.Fonts->Fonts[0];
        look.mono = io.Fonts->Fonts[0];
        runtime = std::make_unique<BlueprintRuntime>(textures);
    }

    ~HeadlessImGui() {
        runtime.reset();
        ImGui::DestroyContext(ctx);
        ImGui::SetCurrentContext(prev);
    }

    void draw_frame(BuilderPane& pane, bool run_keys = false, PageCapture* capture = nullptr) {
        ImGuiIO& io = ImGui::GetIO();
        ImGui::NewFrame();
        if (run_keys) pane.keys(false);
        const ImRect area(ImVec2(0.0f, 0.0f), io.DisplaySize);
        ImGui::SetNextWindowPos(area.Min);
        ImGui::SetNextWindowSize(area.GetSize());
        ImGui::Begin("##headless_builder_pane", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoScrollWithMouse);
        pane.draw(area, *runtime, look, nullptr, capture);
        ImGui::End();
        ImGui::Render();
    }

    void click_point(BuilderPane& pane, float x, float y) {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(x, y);
        draw_frame(pane);
        io.AddMouseButtonEvent(0, true);
        draw_frame(pane);
        io.AddMouseButtonEvent(0, false);
        draw_frame(pane);
    }
};

namespace fs = std::filesystem;

inline std::string fresh_step2_dir(const std::string& name) {
    const fs::path dir = fs::path(CALIPER_NODE_EDITOR_TEST_TMP) / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    return fs::canonical(dir).string();
}

inline void write_test_metrics_csv(const std::string& path, int rows) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "step,loss,accuracy\n";
    for (int i = 0; i < rows; ++i) {
        const double loss = 0.1 + 2.0 * std::exp(-static_cast<double>(i) / 50.0);
        const double acc = 0.1 + 0.8 * (1.0 - std::exp(-static_cast<double>(i) / 40.0));
        out << i << "," << loss << "," << acc << "\n";
    }
    REQUIRE(out.good());
}

inline void write_test_safetensors(const std::string& path, const std::string& name, const std::string& dtype,
                            const std::vector<int64_t>& shape, const void* data, size_t nbytes) {
    fs::create_directories(fs::path(path).parent_path());
    json header;
    header[name] = {{"dtype", dtype}, {"shape", shape}, {"data_offsets", {0, nbytes}}};
    std::string h = header.dump();
    while (h.size() % 8 != 0) h += ' ';
    std::vector<char> bytes(8 + h.size() + nbytes);
    const std::uint64_t n = h.size();
    for (int i = 0; i < 8; ++i) bytes[static_cast<size_t>(i)] = static_cast<char>((n >> (8 * i)) & 0xFF);
    std::memcpy(bytes.data() + 8, h.data(), h.size());
    if (nbytes > 0) std::memcpy(bytes.data() + 8 + h.size(), data, nbytes);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    REQUIRE(out.good());
}

inline void copy_mnist_pieces(const std::string& ws) {
    const fs::path src = fs::path(CALIPER_MNIST_INSTRUMENTS).parent_path() / "pieces";
    const fs::path dst = fs::path(ws) / "pieces";
    std::error_code ec;
    fs::create_directories(dst, ec);
    fs::copy(src, dst, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    REQUIRE_MESSAGE(!ec, "copy_mnist_pieces failed: " << ec.message());
}

struct SessionGraphRig {
    std::string root;
    std::string ws;
    std::string data;
    std::unique_ptr<cb::Session> session;
    std::unique_ptr<BuilderPane> pane;

    size_t undo_steps() const { return session->registry().history_state(200).undo.size(); }
    size_t redo_steps() const { return session->registry().history_state(200).redo.size(); }

    blueprint::Blueprint current_bp() const {
        auto open = pane->open_blueprint();
        REQUIRE(open.has_value());
        return open->blueprint;
    }

    std::string current_toml() const {
        auto open = pane->open_blueprint();
        REQUIRE(open.has_value());
        return blueprint::to_toml(open->blueprint);
    }

    cb::CommandResult invoke(const std::string& name, json args = json::object(),
                             cb::CommandOrigin origin = cb::CommandOrigin::builder) {
        cb::CommandInvocation inv;
        inv.name = name;
        inv.args = std::move(args);
        inv.origin = origin;
        return session->follow_job(session->invoke(std::move(inv)));
    }

    void load_toml(const std::string& toml, const std::string& file_stem = "test_blueprint") {
        const std::string rel = file_stem + ".blueprint.toml";
        const std::string full = ws + "/" + rel;
        {
            std::ofstream out(full, std::ios::binary | std::ios::trunc);
            out.write(toml.data(), static_cast<std::streamsize>(toml.size()));
            REQUIRE(out.good());
        }
        const auto r_open = invoke("blueprint.open", {{"path", rel}});
        REQUIRE_MESSAGE(r_open.ok, r_open.error.code << ": " << r_open.error.message);
        session->queue().drain();
        pane->update();
    }
};

inline SessionGraphRig open_session_rig(const std::string& name, bool with_mnist_pieces = false, bool with_sample_data = false) {
    SessionGraphRig rig;
    rig.root = fresh_step2_dir(name);
    rig.ws = rig.root + "/ws";
    rig.data = rig.root + "/data";
    if (with_mnist_pieces) copy_mnist_pieces(rig.ws);

    cb::SessionOptions opts;
    opts.registry.check_results = true;
    auto opened = cb::Session::open(caliper_ui::luau_checks(), rig.ws, opts);
    REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
    rig.session = std::move(opened.session);

    if (with_sample_data) {
        write_test_metrics_csv(rig.data + "/run42_metrics.csv", 32);
        std::vector<float> weights(2 * 3 * 4 * 4, 0.25f);
        write_test_safetensors(rig.data + "/attn.safetensors", "weights", "F32", {2, 3, 4, 4}, weights.data(),
                               weights.size() * sizeof(float));
        std::vector<int32_t> bad_ids = {1, 2, 3, 4};
        write_test_safetensors(rig.data + "/bad_i32.safetensors", "ids", "I32", {4}, bad_ids.data(),
                               bad_ids.size() * sizeof(int32_t));
        const auto imp = rig.invoke("data.import",
                                    {{"paths",
                                      {rig.data + "/run42_metrics.csv", rig.data + "/attn.safetensors",
                                       rig.data + "/bad_i32.safetensors"}},
                                     {"run", true}});
        REQUIRE_MESSAGE(imp.ok, imp.error.code << ": " << imp.error.message);
        REQUIRE(imp.result()["refused"].empty());
    }

    BuilderPane::Options po;
    po.group_prefix = "ne2";
    po.node_editor = true;
    rig.pane = std::make_unique<BuilderPane>(std::make_unique<SessionBuilderPort>(*rig.session), po);
    rig.pane->set_build_mode(true);
    rig.pane->set_graph_mode(true);
    return rig;
}

}  // namespace caliper_test::node_editor
