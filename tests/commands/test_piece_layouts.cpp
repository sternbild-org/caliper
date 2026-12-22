// Check the library manifests through the blueprint parser and the program
// compiler. The test owns its inputs and reports failures through doctest.
#include "core/blueprint/blueprint.h"
#include "compute/programs/pieces.h"
#include "compute/programs/sandbox.h"

#include <doctest/doctest.h>

namespace cs = caliper_builder::blueprint;
namespace cp = caliper_builder::programs;

TEST_CASE("the lines and mesh library layouts retain full scene capacities within WebGPU limits") {
    // The lines and mesh manifests declare this capacity for each published array.
    constexpr std::uint32_t count = 4194304;
    for (const std::string name : {"lines", "mesh"}) {
        CAPTURE(name);
        cs::Piece piece;
        const std::string prefix = "pieces/" + name + "/1/";
        for (const auto& file : cp::library_files()) {
            if (file.path.substr(0, prefix.size()) != prefix) continue;
            const std::string leaf(file.path.substr(prefix.size()));
            if (leaf == "piece.toml") {
                const auto parsed = cs::piece_from_toml(file.text);
                REQUIRE(parsed.ok());
                piece = parsed.piece;
            }
        }
        for (const auto& file : cp::library_files())
            if (file.path.substr(0, prefix.size()) == prefix && file.path.substr(prefix.size()) != "piece.toml")
                piece.files[std::string(file.path.substr(prefix.size()))] = file.text;
        REQUIRE(piece.name == name);
        const auto verdict = cp::check_piece_manifest(piece);
        REQUIRE_MESSAGE(verdict.ok(), verdict.message);
        std::uint64_t bytes = 0;
        std::map<std::string, std::uint32_t> strides;
        std::map<std::string, std::uint32_t> counts;
        for (const auto& resource : piece.resources) {
            if (!resource.publish) continue;
            std::uint64_t size = 0;
            if (resource.kind == cs::ResourceKind::buffer) {
                cp::ElementLayout layout;
                REQUIRE(cp::element_layout(resource.layout, &layout).ok());
                strides[resource.id] = layout.stride;
                counts[resource.id] = resource.count;
                size = cp::layout_bytes(layout, resource.count);
                CHECK(size <= cs::piece_limits::kPublishedResourceBytesMax);
            } else {
                size = cs::texture_bytes(resource);
            }
            bytes += size;
        }
        if (name == "lines") {
            CHECK(strides["segments"] == 32);
            CHECK(strides["picks"] == 8);
            CHECK(counts["segments"] == count);
            CHECK(counts["picks"] == count);
            CHECK(bytes == (std::uint64_t(160) << 20) + 12);
            CHECK(piece.draw->pick->resource == "picks");
        } else {
            CHECK(strides["vertices"] == 32);
            CHECK(strides["attributes"] == 12);
            CHECK(counts["vertices"] == count);
            CHECK(counts["attributes"] == count);
            CHECK(counts["faces"] == 3 * count);
            CHECK(strides["info"] == 4);
            CHECK(counts["info"] == 1);
            CHECK(bytes == (std::uint64_t(480) << 20) + 4);
            CHECK(piece.draw->pick->resource == "attributes");
        }
        CHECK(bytes <= cs::piece_limits::kPublishedBytesMax);
        CHECK(bytes <= std::uint64_t(piece.draw->memory_mb.value()) << 20);
        if (!cp::compiler_available()) continue;
        const auto resolved = cp::resolve_imports(piece);
        REQUIRE(resolved.verdict.ok());
        const auto composed = cp::compose_derive(piece, resolved);
        REQUIRE(composed.verdict.ok());
        for (const auto& pass : piece.derive->passes) {
            CAPTURE(pass.entry);
            const auto compiled = cp::compile_and_reflect_entry(composed.text, pass.entry);
            REQUIRE_MESSAGE(compiled.verdict.ok(), compiled.verdict.message);
            std::size_t storage = 0;
            for (const auto& binding : compiled.reflection.bindings)
                storage += binding.kind == cp::BindingKind::storage_buffer;
            // The WebGPU limit maxStorageBuffersPerShaderStage defaults to 8
            // (kStageStorageMax in src/compute/programs/piece_reflection.cpp).
            CHECK(storage <= 8);
            if (name == "mesh" && pass.entry == "copy_vertices") CHECK(storage == 8);
        }
    }
}
