// Test fixtures for the acceptance cases on each host.
#pragma once
// The acceptance tests of the session phase, headless. A Parquet file written
// through DuckDB and a safetensors file are imported, their loaders run, and
// the three-panel dashboard of the blueprint fixture dashboard.blueprint.toml is built
// command by command, undone and redone in part, resolved, saved, reopened
// and replayed: first in process from the ui origin, then over HTTP through
// caliper-builder-host from the mcp origin, with destructive commands that wait
// for the person's approval.
#include "support/builder/format_checks.h"
#include <core/platform/subprocess.h>
#include <core/session/session.h>
#include <core/session/blueprint_edit.h>
#include <core/blueprint/format.h>

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <thread>

#include "core/commands/tests/agent_exposure.h"
#include "core/session/tests/helpers.h"
#include "core/session/tests/parquet_writer.h"
#include "support/test_wait.h"


using namespace caliper_builder;
using namespace session_test;
using nlohmann::json;

namespace {

// Writes the two data files: run42_metrics.parquet (step, loss, accuracy for
// steps 0 to 9) and attn.safetensors (one tensor `weights` [2, 3, 4, 4] whose
// element i is i).
void write_data(const std::string& dir) {
    write_parquet(dir + "/run42_metrics.parquet",
                  "SELECT range AS step, 1.0 / CAST(range + 1 AS DOUBLE) AS loss, CAST(range AS DOUBLE) / 10 AS accuracy "
                  "FROM range(10)");
    std::vector<float> w(96);
    for (int i = 0; i < 96; ++i) w[i] = static_cast<float>(i);
    write_safetensors_f32(dir + "/attn.safetensors", "weights", {2, 3, 4, 4}, w);
}

// The commands that build a blueprint from nothing, item by item.
std::vector<std::pair<std::string, json>> build_commands(const blueprint::Blueprint& s) {
    std::vector<std::pair<std::string, json>> out;
    json instrument = json::object();
    if (s.instrument.title) instrument["title"] = *s.instrument.title;
    if (s.instrument.description) instrument["description"] = *s.instrument.description;
    out.emplace_back("blueprint.new", instrument);
    for (const auto& src : s.sources) out.emplace_back("source.add", source_command_args(src));
    for (const auto& p : s.panels) out.emplace_back("panel.create", panel_command_args(p));
    if (s.layout) out.emplace_back("layout.set", json{{"layout", layout_to_flat(*s.layout, s)}});
    return out;
}

// Checks the resolved data of the dashboard's three panels against the values
// the files hold, and returns their summaries.
json check_dashboard_data(const std::function<PanelData(const std::string&)>& resolve) {
    json summaries = json::object();
    const PanelData curves = resolve("curves");
    REQUIRE_MESSAGE(curves.error.ok(), curves.error.code << ": " << curves.error.message);
    REQUIRE(curves.slots.size() == 3);
    CHECK(curves.slots[0].slot == "x");
    CHECK(curves.slots[0].values == json{0, 1, 2, 3, 4, 5, 6, 7, 8, 9});
    for (int i = 0; i < 10; ++i) {
        CHECK(curves.slots[1].values[i].get<double>() == doctest::Approx(1.0 / (i + 1)));
        CHECK(curves.slots[2].values[i].get<double>() == doctest::Approx(i / 10.0));
    }
    summaries["curves"] = panel_data_summary(curves, 64);

    // Layer 0, the mean over its three heads, then minmax: (4r + c) / 15.
    const PanelData attention = resolve("attention");
    REQUIRE_MESSAGE(attention.error.ok(), attention.error.code << ": " << attention.error.message);
    REQUIRE(attention.slots.size() == 1);
    const TensorData& t = attention.slots[0].tensor;
    REQUIRE(t.shape() == std::vector<int64_t>{4, 4});
    CHECK(t.dtype() == DType::f32);
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) CHECK(t.element(r * 4 + c) == doctest::Approx((4 * r + c) / 15.0));
    summaries["attention"] = panel_data_summary(attention, 64);

    const PanelData rows = resolve("rows");
    REQUIRE_MESSAGE(rows.error.ok(), rows.error.code << ": " << rows.error.message);
    REQUIRE(rows.slots.size() == 1);
    REQUIRE(rows.slots[0].columns.size() == 2);
    CHECK(rows.slots[0].columns[0].name == "step");
    CHECK(rows.slots[0].columns[1].name == "loss");
    CHECK(rows.slots[0].values.size() == 10);
    CHECK(rows.slots[0].values[3][0] == 3);
    summaries["rows"] = panel_data_summary(rows, 64);
    return summaries;
}

}  // namespace
