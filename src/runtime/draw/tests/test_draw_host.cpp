// Draw Host Readiness

#include "compute/programs/piece.h"
#include "compute/programs/pieces.h"
#include "compute/programs/program.h"
#include "compute/programs/sandbox.h"
#include "core/blueprint/blueprint.h"
#include "core/source_gate.h"
#include "runtime/draw/draw_host.h"
#include "runtime/draw/draw_runtime.h"
#include "support/gfx/draw_runtime_fixtures.h"
#include "support/gfx/example_pieces.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace cd = caliper_draw;
namespace cp = caliper_builder::programs;
namespace cs = caliper_builder::blueprint;
namespace ex = caliper_test_pieces;

using caliper_test_draw_runtime::Sink;
using caliper_test_draw_runtime::instance_of;

TEST_CASE("the draw host holds a foreign blueprint's piece for a review of its hash, then draws it") {
    cs::Blueprint blueprint;
    blueprint.programs = {instance_of("tower_arcs", "ring_arcs", "tower"),
                     instance_of("tower_field", "attention_field", "tower")};
    blueprint.provenance.foreign = true;
    blueprint.provenance.from = std::string("a shared instrument");
    cd::DrawHost host;
    Sink sink;
    host.set_events(&sink);
    host.set_resolver([](const cs::Blueprint&, const cs::Program& p, cs::Piece* out) {
        *out = p.piece->name == "ring_arcs" ? ex::ring_arcs() : ex::attention_field();
        return cp::Verdict{};
    });
    host.reconcile(blueprint);

    // No program of the foreign blueprint reaches a runtime: the view installs only what the feed
    // does not refuse, and each one waits in the state review, without an error event. A
    // program in review selects no camera, thus no conflict appears either.
    std::vector<cd::PanelProgram> tower = host.feed("tower")->programs();
    REQUIRE(tower.size() == 2);
    for (const cd::PanelProgram& p : tower) CHECK(p.refused.code == cp::kProgramNeedsReview);
    CHECK(sink.events.empty());
    CHECK(host.status().at("tower_arcs").state == cd::DrawState::review);
    CHECK(host.status().at("tower_arcs").error.ok());
    CHECK(cd::draw_status_json(host.status().at("tower_arcs"))["state"] == "review");

    // A review of another hash, or of another program's target, does not count.
    const std::string arcs = cp::piece_hash(ex::ring_arcs());
    const std::string arcs_hex = arcs.substr(arcs.find(':') + 1);
    blueprint.provenance.reviewed = {{"program:tower_field", arcs_hex},
                                {"program:tower_arcs", std::string(64, '0')}};
    host.reconcile(blueprint);
    tower = host.feed("tower")->programs();
    for (const cd::PanelProgram& p : tower) CHECK(p.refused.code == cp::kProgramNeedsReview);

    // The review of the piece's hash for its program lets that program draw; the other stays.
    blueprint.provenance.reviewed = {{"program:tower_arcs", arcs_hex}};
    host.reconcile(blueprint);
    tower = host.feed("tower")->programs();
    REQUIRE(tower.size() == 2);
    CHECK(tower[0].refused.ok());
    CHECK(tower[1].refused.code == cp::kProgramNeedsReview);
    CHECK(host.status().at("tower_arcs").state == cd::DrawState::waiting);
    CHECK(host.status().at("tower_field").state == cd::DrawState::review);
    CHECK(sink.events.empty());

    // The person's own blueprint draws at once.
    blueprint.provenance = cs::Provenance{};
    host.reconcile(blueprint);
    tower = host.feed("tower")->programs();
    CHECK(tower[0].refused.ok());
    CHECK(tower[1].refused.code == cp::kProgramCameraConflict);
}

TEST_CASE("declared program resources wait for their first payload") {
    cs::Blueprint blueprint;
    blueprint.programs = {instance_of("field", "attention_field", "panel")};
    cd::DrawHost host;
    host.set_resolver([](const cs::Blueprint&, const cs::Program&, cs::Piece* out) {
        *out = ex::attention_field();
        return cp::Verdict{};
    });
    host.reconcile(blueprint);
    auto gate = [&] { return caliper::source_gate(host.feed("panel")->sources()); };
    CHECK(gate().unavailable);
    host.set_resources([](const std::string&, const std::string&, std::int64_t,
                          cd::ResourceVersion*, std::uint64_t*) { return false; });
    CHECK_FALSE(gate().unavailable);
    CHECK_FALSE(gate().complete());
    host.set_attachment(false);
    CHECK(gate().unavailable);
    host.set_attachment(true);
    CHECK_FALSE(gate().unavailable);
}
