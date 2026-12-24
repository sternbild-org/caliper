// Test fixtures for the context bundle cases on each host.
#pragma once
// Tests of the widget agent's context bundle: each kind of target over the
// workspace of the dashboard fixture (its Parquet table, its safetensors
// tensor and dashboard.blueprint.toml open), a preview read as the model sees it,
// refused targets, the budgets (a huge table sample cut to its part's bound,
// the render dropped before the blueprint's text, the target never cut), hostile
// content kept inside its data block, and the scope rule: embedded from the
// same file caliper-agent reads, generic about the table, and equal to the
// sidecar's derivation when a Python interpreter is configured.
#include <core/session/context_bundle.h>
#include <core/session/session.h>

#include <core/platform/subprocess.h>
#include <core/commands/command_table.h>
#include <core/blueprint/format.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <cctype>

#include "core/session/tests/helpers.h"
#include "core/session/tests/parquet_writer.h"

using namespace caliper_builder;
using namespace session_test;
using nlohmann::json;
