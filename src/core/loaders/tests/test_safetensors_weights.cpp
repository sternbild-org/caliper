// Model weights from a PyTorch state dictionary through the loader and the catalog.
#include <core/loaders/store.h>
#include <core/loaders/tensor_readers.h>

#include <doctest/doctest.h>

#include "core/loaders/tests/store_fixture.h"
#include "core/loaders/tests/test_formats.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

using namespace caliper_builder;
using namespace loaders_test;

TEST_CASE("the catalog preserves model weights and converts only the bfloat16 buffer") {
    // fixtures/save_weights.py saves parameters and persistent buffers with safetensors.torch.
    const std::string workspace = fresh_dir("model_weights");
    const std::string file = workspace + "/weights.safetensors";
    std::filesystem::copy_file(std::string(CALIPER_TEST_SOURCE_ROOT) + "/src/core/loaders/tests/fixtures/weights.safetensors",
                               file);
    auto store = store_test::open_store(workspace);
    const auto imports = store.writer.import_files({file});
    REQUIRE(imports.size() == 1);
    REQUIRE_MESSAGE(imports.front().error.ok(), imports.front().error.message);
    const auto run = store.writer.run(imports.front().loader_id);
    REQUIRE_MESSAGE(run.error.ok(), run.error.message);
    CHECK(run.warnings.empty());

    struct Expected {
        DType type;
        std::vector<int64_t> shape;
        std::vector<uint8_t> bytes;
    };
    std::map<std::string, Expected> expected = {
        {"0.weight", {DType::f32, {2, 3}, raw<float>({1.25f, -0.0f, 3.5f, -2.0f, 0.125f, 4.0f})}},
        {"0.bias", {DType::f32, {2}, raw<float>({-0.5f, 2.0f})}},
        {"mask", {DType::boolean, {2}, {1, 0}}},
        {"half_scale", {DType::f16, {2}, raw<uint16_t>({0x3c00, 0xc000})}},
        {"scale", {DType::f32, {2}, raw<float>({1.0f, -3.0f})}},
        {"mean", {DType::f64, {}, raw<double>({0.125})}},
        {"i8", {DType::i8, {2}, raw<int8_t>({-2, 1})}},
        {"i16", {DType::i16, {2}, raw<int16_t>({-2, 1})}},
        {"i32", {DType::i32, {2}, raw<int32_t>({-2, 1})}},
        {"i64", {DType::i64, {2}, raw<int64_t>({-2, 1})}},
        {"u8", {DType::u8, {2}, {0, UINT8_MAX}}},
        {"u16", {DType::u16, {2}, raw<uint16_t>({0, UINT16_MAX})}},
        {"u32", {DType::u32, {2}, raw<uint32_t>({0, UINT32_MAX})}},
        {"u64", {DType::u64, {2}, raw<uint64_t>({0, UINT64_MAX})}},
    };
    for (const auto& source : run.sources) {
        CAPTURE(source.tensor);
        auto it = expected.find(source.tensor);
        REQUIRE(it != expected.end());
        CHECK(source.title == source.tensor);
        CHECK(source.derived == (source.tensor == "scale"));
        CHECK(source.warnings.empty() == !source.derived);
        const auto loaded = store->load_tensor(source.id);
        REQUIRE_MESSAGE(loaded.error.ok(), loaded.error.message);
        const auto& data = loaded.tensor;
        CHECK(data.dtype() == it->second.type);
        CHECK(data.shape() == it->second.shape);
        REQUIRE(data.nbytes() == it->second.bytes.size());
        CHECK(std::equal(it->second.bytes.begin(), it->second.bytes.end(), data.data()));
        expected.erase(it);
    }
    CHECK(expected.empty());
}

TEST_CASE("the reader warns for each unsupported safetensors type and retains other weights") {
    // Eight elements occupy one byte for each bit of the element type, also for packed F4 and F6.
    const std::map<std::string, int> bits = {
        {"F4", 4}, {"F6_E2M3", 6}, {"F6_E3M2", 6}, {"F8_E4M3", 8}, {"F8_E5M2", 8},
        {"F8_E8M0", 8}, {"F8_E4M3FNUZ", 8}, {"F8_E5M2FNUZ", 8}, {"C64", 64},
    };
    const std::string dir = fresh_dir("unsupported_weights");
    for (const auto& item : bits) {
        const auto& type = item.first;
        const int size = item.second;
        CAPTURE(type);
        const nlohmann::json header = {
            {"weight", {{"dtype", "U8"}, {"shape", {1}}, {"data_offsets", {0, 1}}}},
            {"other", {{"dtype", type}, {"shape", {8}}, {"data_offsets", {1, size + 1}}}},
        };
        const auto file = dir + "/" + type + ".safetensors";
        write_bytes(file, make_safetensors(header.dump(), std::vector<uint8_t>(size + 1, 7)));
        const auto result = read_safetensors(file);
        REQUIRE_MESSAGE(result.error.ok(), result.error.message);
        REQUIRE(result.tensors.size() == 1);
        CHECK(result.tensors.front().name == "weight");
        CHECK(result.tensors.front().data.element(0) == 7);
        REQUIRE(result.warnings.size() == 1);
        CHECK(result.warnings.front().find("other") != std::string::npos);
        CHECK(result.warnings.front().find(type) != std::string::npos);
    }
}
