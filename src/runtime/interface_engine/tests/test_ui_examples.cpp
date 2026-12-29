// Checks that the Luau UI examples draw with fixture sources.
#include "runtime/interface_engine/ui_vm.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

namespace {
class ExampleBackend final : public caliper_ui::UiBackend {
public:
    void text(std::string_view, bool, bool) override {}
    bool button(std::string_view, float, float) override { return false; }
    std::pair<double, bool> slider(std::string_view, double v, double, double) override { return {v, false}; }
    std::pair<bool, bool> checkbox(std::string_view, bool v) override { return {v, false}; }
    bool plot_begin(std::string_view, const caliper_ui::UiPlotOptions&) override { return true; }
    void plot_line(std::string_view, const double*, const double*, std::size_t) override {}
    void plot_finish() override {}
};
}  // namespace

TEST_CASE("the UI examples draw with fixture sources") {
    namespace fs = std::filesystem;
    caliper_ui::UiFrameInput input;
    input.width = 640;
    input.height = 480;
    input.step = 1;
    input.states["ema_alpha"] = 0.25;
    input.series["loss"] = {{0, 1}, {1, 0.5}};
    auto& probs = input.tensors["probs"];
    probs.shape = {10};
    probs.dtype = "f32";
    probs.values.assign(10, 0.1);
    const float values[] = {0, 1, 0, 1, 1, 0, 1, 0};
    for (const std::string slot : {"conv_map", "probe", "manifold"}) {
        auto& source = input.raw_sources[slot];
        source.source_id = slot;
        source.data = reinterpret_cast<const std::uint8_t*>(values);
        source.shape = {2, slot == "manifold" ? 4 : 2};
        source.byte_len = source.shape[0] * source.shape[1] * sizeof(float);
    }
    input.key_spaces.try_emplace("probe");

    bool submitted = false;
    const auto folder = fs::path(CALIPER_TEST_SOURCE_ROOT) / "examples/luau";
    for (const auto& entry : fs::recursive_directory_iterator(folder)) {
        if (entry.path().extension() != ".luau") continue;
        CAPTURE(entry.path());
        std::ifstream file(entry.path());
        REQUIRE(file);
        const std::string source(std::istreambuf_iterator<char>{file}, {});
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(source), vm.diagnostic().message);
        ExampleBackend backend;
        input.panel_id = entry.path().stem().string();
        input.frame = 1;
        const auto first = vm.frame(input, backend);
        REQUIRE_MESSAGE(first.ok(), first.error.message);
        CHECK(first.missing_sources.empty());
        for (const auto& request : first.commands) {
            REQUIRE(request.name == "run.eval");
            CHECK_FALSE(submitted);
            submitted = true;
            const auto shape = nlohmann::json::array({1, 1, 28, 28});
            CHECK(request.args.at("shape") == shape);
            CHECK(request.args.at("values").size() == 28 * 28);
        }
        input.frame = 2;
        const auto next = vm.frame(input, backend);
        REQUIRE_MESSAGE(next.ok(), next.error.message);
        CHECK(next.commands.empty());
    }
    CHECK(submitted);
}
