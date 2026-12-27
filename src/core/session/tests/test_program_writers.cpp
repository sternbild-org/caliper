// Each program passes WGSL validation. Check the writers separately to prove
// which output fails, then check the refusal that reaches the editor.
#include "core/session/tests/helpers.h"
#include "compute/programs/sandbox.h"

#include "compute/wgsl/include/caliper/wgsl.h"
#include <optional>

namespace {

using namespace session_test;
namespace cp = caliper_builder::programs;

enum class Output { metal, vulkan, cuda };

void check_writers(const std::string& source, const char* entry, std::optional<Output> refusal = {},
                   const char* message = "", unsigned line = 0) {
    caliper_wgsl_module* module = nullptr;
    caliper_wgsl_error error{};
    const auto status = caliper_wgsl_module_create(source.data(), source.size(), nullptr, &module, &error);
    caliper_wgsl_error_free(&error);
    REQUIRE(status == CALIPER_WGSL_OK);
    for (auto output : {Output::metal, Output::vulkan, Output::cuda}) {
        caliper_wgsl_buffer bytes{};
        const auto writer = output == Output::metal ? caliper_wgsl_translate_msl : caliper_wgsl_translate_spirv;
        const auto result = output == Output::cuda
                                ? caliper_wgsl_translate_cuda(module, entry, &bytes, &error)
                                : writer(module, entry, CALIPER_WGSL_STAGE_COMPUTE, &bytes, &error);
        if (output == refusal) {
            CHECK(result == CALIPER_WGSL_ERROR_TRANSLATION);
            CHECK(std::string(error.message ? error.message : "") == message);
            if (line) CHECK(error.line == line);
        } else {
            CHECK(result == CALIPER_WGSL_OK);
        }
        caliper_wgsl_buffer_free(&bytes);
        caliper_wgsl_error_free(&error);
    }
    caliper_wgsl_module_destroy(module);
}

void check_edit(const std::string& source, const char* message, unsigned line, unsigned column,
                const char* code = cp::kProgramCompileFailed) {
    auto session = open_session(fresh_dir("program_writer") + "/workspace");
    ok(*session, "blueprint.new");
    // Each entry writes a single pixel and needs no tensor input.
    const json args = {{"id", "image"}, {"wgsl", source}, {"inputs", json::array()},
                       {"output", {{"kind", "pixels"}, {"width", 1}, {"height", 1}}}};
    const auto result = invoke(*session, "program.create", args);
    CHECK_FALSE(result.ok);
    CHECK(result.error.code == code);
    CHECK(result.error.where == "args.wgsl:" + std::to_string(line) + ":" + std::to_string(column));
    CHECK(result.error.message == std::string(message) + " (line " + std::to_string(line) +
                                      ", column " + std::to_string(column) + ")");
    CHECK(session->open_blueprint()->blueprint.programs.empty());
}

constexpr auto pixels = "@group(0) @binding(0) var<storage, read_write> pixels: array<u32>;\n";

TEST_CASE("program.create reports a Metal entry point rename at its declaration") {
    const auto source = std::string(pixels) + "@compute @workgroup_size(1)\nfn paint1() { pixels[0] = 1u; }";
    const auto message = "MSL renamed the entry point paint1 to paint1_";
    check_writers(source, "paint1", Output::metal, message);
    check_edit(source, message, 3, 4);
}

TEST_CASE("program.create reports a Vulkan refusal of an indexed atomic at the entry point") {
    const auto source = "@group(0) @binding(0) var<storage, read_write> pixels: array<atomic<u32>>;\n"
                        "@compute @workgroup_size(1)\n"
                        "fn paint(@builtin(global_invocation_id) id: vec3u) { atomicAdd(&pixels[id.x], 1u); }";
    const auto message = "SPIR-V: unimplemented Atomics out-of-bounds handling";
    check_writers(source, "paint", Output::vulkan, message);
    check_edit(source, message, 3, 4);
}

TEST_CASE("program.create reports the variable that exceeds the CUDA function limit") {
    // One u32 above the WGSL limit of 8192 bytes for the variables of one function.
    const auto source = std::string(pixels) + "@compute @workgroup_size(1)\nfn paint() {\n"
                                              "  var a: array<u32, 2049>;\n  pixels[0] = a[0];\n}";
    const auto message = "CUDA: The variables and array values of a function exceed 8192 bytes.";
    check_writers(source, "paint", Output::cuda, message);
    check_edit(source, message, 4, 3);
}

TEST_CASE("program.create gives the first writer refusal when Metal and CUDA both refuse") {
    // The name needs a Metal rename and the function needs one extra u32.
    const auto source = std::string(pixels) + "// fn paint1 is below\n@compute @workgroup_size(1)\n"
                                              "fn paint1() { var a: array<u32, 2049>; pixels[0] = a[0]; }";
    check_edit(source, "MSL renamed the entry point paint1 to paint1_", 4, 4);
}

TEST_CASE("program.create refuses an undeclared texture or sampler before CUDA translation") {
    // A sampler needs a texture. Declare the sampler first to exercise its
    // own refusal in both the binding check and the CUDA writer.
    for (const auto& resource : {
             "var item: texture_2d<f32>;\n"
             "@compute @workgroup_size(1) fn paint() { pixels[0] = textureDimensions(item).x; }",
             "var item: sampler;\n@group(0) @binding(2) var tex: texture_2d<f32>;\n"
             "@compute @workgroup_size(1) fn paint() {\n"
             "  pixels[0] = u32(textureSampleLevel(tex, item, vec2f(0), 0.0).x);\n}"}) {
        CAPTURE(resource);
        const auto source = std::string(pixels) + "@group(0) @binding(1) " + resource;
        check_writers(source, "paint", Output::cuda, "CUDA: A texture or a sampler has no CUDA form.", 2);
        check_edit(source, "The binding item is not an input, an output array of the declaration, pixels, "
                           "params or caliper; declare it as an input or remove it.",
                   2, 27, cp::kProgramBindingUndeclared);
    }
}

TEST_CASE("program.create reports CUDA refusals of private and workgroup variables") {
    // Each array exceeds the respective limit by the smallest u32 increment.
    const auto body = "@compute @workgroup_size(1) fn paint() { pixels[0] = a[0]; }";
    SUBCASE("private") {
        const auto source = std::string(pixels) + "var<private> a: array<u32, 2049>;\n" + body;
        const auto message = "CUDA: The private variables exceed 8192 bytes.";
        check_writers(source, "paint", Output::cuda, message);
        check_edit(source, message, 2, 1);
    }
    SUBCASE("workgroup") {
        const auto source = std::string(pixels) + "var<workgroup> a: array<u32, 4097>;\n" + body;
        const auto message = "CUDA: The workgroup variables exceed 16384 bytes.";
        check_writers(source, "paint", Output::cuda, message);
        check_edit(source, message, 2, 1);
    }
}

TEST_CASE("program.create reports the CUDA function limit at an array value") {
    SUBCASE("a local index and a copy of an 8192-byte storage array") {
        const auto source = "@group(0) @binding(0) var<storage, read_write> pixels: array<u32, 2048>;\n"
                            "@compute @workgroup_size(1) fn paint() {\nvar i: u32;\nlet a = pixels;\npixels[i] = a[1]; }";
        const auto message = "CUDA: The variables and array values of a function exceed 8192 bytes.";
        check_writers(source, "paint", Output::cuda, message);
        check_edit(source, message, 4, 9);
    }
    SUBCASE("a constant array one u32 over the limit") {
        const auto source = std::string(pixels) +
                            "@compute @workgroup_size(1) fn paint(@builtin(local_invocation_index) i: u32) {\n"
                            "pixels[0] = array<u32, 2049>()[i]; }";
        const auto message = "CUDA: A constant array must not exceed 8192 bytes.";
        check_writers(source, "paint", Output::cuda, message);
        check_edit(source, message, 3, 13);
    }
}

TEST_CASE("Metal and CUDA both accept the last word at each variable limit") {
    // compute/wgsl/include/caliper/wgsl.h specifies the byte limits of caliper_wgsl_translate_cuda.
    // See WGSL, Limits, and WebGPU, Limits (maxComputeWorkgroupStorageSize).
    // A u32 uses four bytes. The refusal cases use one more word in each address space.
    const auto entry = "@compute @workgroup_size(1) fn paint() { ";
    const auto store = "pixels[0] = a[0]; }";
    check_writers(std::string(pixels) + entry + "var a: array<u32, 2048>; " + store, "paint");
    check_writers(std::string(pixels) + "var<private> a: array<u32, 2048>;\n" + entry + store, "paint");
    check_writers(std::string(pixels) + "var<workgroup> a: array<u32, 4096>;\n" + entry + store, "paint");
}

}  // namespace
