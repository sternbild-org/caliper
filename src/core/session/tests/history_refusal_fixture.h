// Test fixtures for the history refusal cases on each host.
#pragma once
// Tests of the refusal of history.undo and history.redo to agents through
// the session and the stand-in's server: an agent reverts with an edit, which
// is reviewed; the person's undo takes back an agent's approved edit and the
// redo puts it back; and the descriptor table that the server serves to an
// agent's token leaves the two commands out.
#include <core/session/command_server.h>
#include <core/session/session.h>

#include <core/commands/command_table.h>
#include <core/commands/journal.h>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <thread>

#include "core/session/tests/helpers.h"

using namespace caliper_builder;
using namespace session_test;
using nlohmann::json;

namespace {

bool lists(const json& table, const std::string& name) {
    for (const auto& c : table["commands"])
        if (c["name"] == name) return true;
    return false;
}

}  // namespace
