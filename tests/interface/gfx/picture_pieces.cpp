// Replay the inputs at the boundary between the producer and the draw
// runtime. The library supplies the programs. The original renderer supplied
// the independent PNGs. See tests/support/fixtures/pictures/README.md.
#include "picture_capacity.h"

#include "interface/draw_parity/parity_draw.h"
#include "interface/draw_parity/scene_parity.h"
#include "runtime/draw/library_pieces.h"
#include "support/gfx/picture_device.h"

#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {
namespace draw = caliper_draw;
namespace gfx = caliper_gfx;
using picture_test::Bytes;
using picture_test::Rule;
using Json = nlohmann::json;
constexpr int kSize = 256;  // The square target of the seven match suites.

Bytes generate(const std::string& kind, std::uint32_t count) {
    if (kind == "cloud") return picture_test::cloud(count);
    if (kind == "terrain") return picture_test::terrain();
    REQUIRE((kind == "knot" || kind == "sampled knot"));
    return picture_test::knot(kind == "sampled knot");
}

void publish(draw::DrawRuntime& runtime, const Json& input) {
    draw::ResourceVersion version;
    version.resource = input.at("id").get<std::string>();
    version.step = 1;
    version.count = input.at("count");
    version.width = input.value("width", 0u);
    version.height = input.value("height", 0u);
    version.format = input.value("format", "");
    if (input.contains("elements")) version.elements = input.at("elements").get<std::uint32_t>();
    Bytes generated;
    if (input.contains("generate")) {
        generated = generate(input.at("generate"), version.count);
        version.bytes = generated.data();
        version.size = generated.size();
    } else {
        const auto& bytes = input.at("bytes").get_binary();
        version.bytes = bytes.data();
        version.size = bytes.size();
    }
    const auto verdict = runtime.set_resource(version);
    REQUIRE_MESSAGE(verdict.ok(), version.resource, " ", verdict.code, " ", verdict.message);
}

Bytes read(gfx::Backend& backend, gfx::Texture texture) {
    const auto request = backend.read_texture(texture, 0, 0, kSize, kSize);
    REQUIRE_MESSAGE(request, backend.last_error());
    REQUIRE(backend.wait(backend.last_use(texture)));
    Bytes bytes;
    REQUIRE(backend.take_readback(request, &bytes));
    return bytes;
}

void check(gfx::Backend& backend, const std::string& suite, const Json& row) {
    const auto name = row.at("name").get<std::string>();
    const auto file = row.at("file").get<std::string>();
    CAPTURE(name);
    CAPTURE(file);
    const auto* piece = draw::library_piece(suite);
    REQUIRE(piece != nullptr);
    draw_parity::Target target(backend, kSize);
    REQUIRE_MESSAGE(target.ok, backend.last_error());
    gfx::RenderTarget clear;
    clear.color = target.host.color;
    clear.id = target.host.id;
    clear.depth = target.host.depth;
    clear.clear_rgba = draw_parity::kBackground;
    gfx::Frame frame;
    frame.render(gfx::DrawList(clear));
    auto serial = backend.submit(std::move(frame));
    REQUIRE_MESSAGE(serial != 0, backend.last_error());

    // Overlapping programs share one clear. The second draw tests depth.
    std::vector<std::unique_ptr<draw::DrawRuntime>> programs;
    for (const auto& program : row.at("draws")) {
        programs.push_back(std::make_unique<draw::DrawRuntime>(backend, false));
        auto& runtime = *programs.back();
        draw::Instance instance;
        instance.program = suite;
        instance.panel = "scene";
        const auto verdict = runtime.install(*piece, instance, program.at("pick"));
        REQUIRE_MESSAGE(verdict.ok(), verdict.code, " ", verdict.message);
        for (const auto& resource : program.at("resources")) publish(runtime, resource);

        draw::FrameInputs inputs;
        inputs.clip_from_world = program.at("clip").get<std::array<float, 16>>();
        inputs.view_from_world = program.value("view", inputs.view_from_world);
        inputs.eye = program.value("eye", inputs.eye);
        inputs.viewport = {0, 0, kSize, kSize};
        inputs.pixel_ratio = program.at("ratio");
        inputs.cursor_step = inputs.latest_step = 1;
        inputs.live = true;
        inputs.params = program.at("params").get_binary();
        std::vector<gfx::Frame> frames;
        const bool encoded = runtime.encode(&frames, inputs, target.host);
        REQUIRE_MESSAGE((encoded || runtime.status().error.code.empty()), runtime.status().error.message);
        for (auto& next : frames) {
            serial = backend.submit(std::move(next));
            REQUIRE_MESSAGE(serial != 0, backend.last_error());
        }
    }
    REQUIRE(backend.wait(serial));
    const Bytes color = read(backend, target.host.color);
    const Bytes ids = read(backend, target.host.id);
    REQUIRE(ids.size() == kSize * kSize * 8);
    // The empty cases check the full clear. The three nonempty mesh
    // fixtures here have no vertex normals and use the flat-face rule.
    Rule rule = Rule::item;
    if (name == "empty" || name == "one vertex" || name == "strips of length 0" ||
        name == "NaN and transparent" || name == "one row")
        rule = Rule::exact;
    else if (suite == "mesh")
        rule = Rule::flat_mesh;
    else if (suite == "surface")
        rule = Rule::surface;
    picture_test::compare(suite, file, kSize, color, scene_parity::pair_ids(ids, kSize * kSize),
                          rule, rule == Rule::surface ? 1 : 0);
}

void pieces(gfx::Backend& backend, const gfx::ProgramDesc*) {
    for (const std::string suite : {"arrows", "boxes", "lines", "mesh", "path", "points", "surface"}) {
        CAPTURE(suite);
        const auto path = std::filesystem::path(CALIPER_PICTURE_INPUTS) / (suite + ".cbor");
        std::ifstream input(path, std::ios::binary);
        REQUIRE_MESSAGE(bool(input), path.string());
        const auto rows = Json::from_cbor(input);
        REQUIRE_FALSE(rows.empty());
        for (const auto& row : rows) check(backend, suite, row);
    }
}
}  // namespace

TEST_CASE("Library pieces draw the saved pictures from published resources") {
    picture_test::with_device(pieces);
}
