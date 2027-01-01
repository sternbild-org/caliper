// A failed loader run during redo preserves the state before the step.
#include "core/session/tests/session_fixture.h"

#include <core/commands/command.h>
#include <core/commands/journal.h>
#include <core/loaders/store.h>

#include "protocol/caliper_codes.gen.h"
#include "support/builder/loader_records.h"

#include <doctest/doctest.h>

#include <filesystem>
#include <set>
#include <string>

namespace {

std::string table_recipe(const std::string& id, const std::string& file) {
    return "caliper_loader = 0\n[loader]\nid = \"" + id + "\"\n[input]\npath = \"data/" + file +
           "\"\n[[output]]\nname = \"" + id + "\"\nmode = \"table\"\n";
}

void check_failed_redo(Fixture& f) {
    const json history = ok(*f.s, "history.list");
    REQUIRE(history.at("can_redo") == true);
    const std::string journal = f.ws + "/journal/commands.jsonl";
    const auto before = read_journal(journal).events.size();

    REQUIRE(fs::remove(f.ws + "/data/new.csv"));
    const auto redo = invoke(*f.s, "history.redo");
    CHECK_FALSE(redo.ok);
    CHECK(redo.error.code == caliper_codes::kLoaderNoMatch);
    CHECK(ok(*f.s, "history.list") == history);

    const auto events = read_journal(journal).events;
    REQUIRE(events.size() == before + 1);
    const auto& event = events.back();
    CHECK(event.name == "history.redo");
    CHECK(event.event == "redo");
    CHECK_FALSE(event.ok);
    CHECK(event.error == caliper_codes::kLoaderNoMatch);
    CHECK(event.seqs.empty());
}

void redo_with_restored_input(Fixture& f) {
    REQUIRE(ok(*f.s, "history.list").at("can_redo") == true);
    write_text(f.ws + "/data/new.csv", "value\n43\n");
    CHECK(ok(*f.s, "history.redo").at("can_redo") == false);
}

void check_create_redo(Fixture& f) {
    ok(*f.s, "history.undo");
    REQUIRE(f.s->store().list().empty());
    check_failed_redo(f);
    CHECK(ok(*f.s, "loader.list").at("loaders").empty());
    CHECK(f.s->store().list().empty());
    CHECK(f.s->store().sources().empty());
    CHECK(fs::is_empty(f.ws + "/loaders"));

    redo_with_restored_input(f);
    CHECK(ok(*f.s, "catalog.sample", {{"id", "table:new"}}).at("rows").at(0).at(0) == 43);
}

}  // namespace

TEST_CASE("loader redo preserves the create step when the input disappears") {
    Fixture f("redo-create");
    write_text(f.ws + "/data/new.csv", "value\n42\n");
    const auto created = ok(*f.s, "loader.create", {{"text", table_recipe("new", "new.csv")}, {"run", true}});
    REQUIRE(created.at("outputs") == json{"table:new"});
    check_create_redo(f);
}

TEST_CASE("loader redo preserves the import step when the second input disappears") {
    Fixture f("redo-import");
    write_text(f.ws + "/data/new.csv", "value\n42\n");
    const auto imported = ok(*f.s, "data.import", {{"paths", {"data/metrics.csv", "data/new.csv"}}});
    const auto& loaders = imported.at("loaders");
    REQUIRE(loaders.size() == 2);
    REQUIRE(loaders.at(0).at("ran") == true);
    REQUIRE(loaders.at(1).at("ran") == true);
    check_create_redo(f);
    CHECK(ok(*f.s, "catalog.sample", {{"id", "table:metrics"}}).at("total_rows") == 4);
}

TEST_CASE("loader redo preserves the prior recipe and table when a grouped update fails") {
    Fixture f("redo-update");
    write_text(f.ws + "/data/new.csv", "value\n42\n");
    write_text(f.ws + "/data/first.csv", "value\n11\n");
    ok(*f.s, "loader.create", {{"text", table_recipe("scores", "metrics.csv")}, {"run", true}});
    for (const char* file : {"first.csv", "new.csv"}) {
        ok(*f.s, "loader.update", {{"id", "scores"}, {"text", table_recipe("scores", file)}, {"run", true}}, kUi, "pair");
    }
    REQUIRE(ok(*f.s, "history.undo").at("steps").at(0).at("count") == 2);

    // Undo restores the recipe. The materialized table still holds the last run.
    const auto record = f.s->store().get("scores").record;
    const auto source = f.s->store().describe("table:scores");
    REQUIRE(source.error.ok());
    const std::string recipe_path = f.ws + "/loaders/scores.loader.toml";
    const auto recipe = read_text(recipe_path);
    const auto description = ok(*f.s, "loader.describe", {{"id", "scores"}});
    const auto sample = ok(*f.s, "catalog.sample", {{"id", "table:scores"}});
    REQUIRE(description.at("path") == "data/metrics.csv");
    REQUIRE(recipe == record.recipe);
    REQUIRE(sample.at("rows").at(0).at(0) == 42);

    check_failed_redo(f);
    caliper_test::check_loader_row(f.s->store().get("scores").record, record);
    caliper_test::check_loader_row(f.s->store().describe("table:scores").source, source.source);
    CHECK(read_text(recipe_path) == recipe);
    CHECK(ok(*f.s, "loader.describe", {{"id", "scores"}}) == description);
    CHECK(ok(*f.s, "catalog.sample", {{"id", "table:scores"}}) == sample);

    redo_with_restored_input(f);
    CHECK(ok(*f.s, "loader.describe", {{"id", "scores"}}).at("path") == "data/new.csv");
    CHECK(ok(*f.s, "catalog.sample", {{"id", "table:scores"}}).at("rows").at(0).at(0) == 43);
}

TEST_CASE("loader redo publishes the committed catalog and other recipes when a file cannot move") {
    Fixture f("redo-file");
    ok(*f.s, "blueprint.new");
    write_text(f.ws + "/data/new.csv", "value\n42\n");
    ok(*f.s, "data.import", {{"paths", {"data/metrics.csv", "data/new.csv"}}});
    const auto records = f.s->store().list();
    REQUIRE(records.size() == 2);
    ok(*f.s, "history.undo");

    REQUIRE(ok(*f.s, "history.list").at("can_undo") == true);
    // The nonempty directory blocks replacement of the first recipe after the commit.
    const auto blocked = f.ws + "/loaders/metrics.loader.toml";
    write_text(blocked + "/keep", "original");
    const auto redo = invoke(*f.s, "history.redo");
    CHECK_FALSE(redo.ok);
    CHECK(redo.error.code == caliper_codes::kHistoryInconsistent);
    CHECK(fs::u8path(redo.error.where) == fs::u8path(blocked));
    CHECK(read_text(blocked + "/keep") == "original");
    CHECK_FALSE(fs::exists(blocked + ".tmp"));
    CHECK(read_text(f.ws + "/loaders/new.loader.toml") == records.back().recipe);

    const auto stored = f.s->store().list();
    REQUIRE(stored.size() == records.size());
    const auto listed = ok(*f.s, "loader.list").at("loaders");
    REQUIRE(listed.size() == stored.size());
    for (std::size_t i = 0; i < stored.size(); ++i) {
        CHECK(stored[i].recipe == records[i].recipe);
        CHECK(listed[i].at("id") == stored[i].id);
        CHECK(listed[i].at("outputs") == json{"table:" + stored[i].id});
    }
    CHECK(ok(*f.s, "catalog.sample", {{"id", "table:new"}}).at("rows").at(0).at(0) == 42);
    const auto history = ok(*f.s, "history.list");
    CHECK(history.at("can_redo") == false);
    CHECK(history.at("can_undo") == false);
    const auto events = read_journal(f.ws + "/journal/commands.jsonl").events;
    REQUIRE_FALSE(events.empty());
    CHECK(events.back().event == "redo");
    CHECK_FALSE(events.back().ok);
    CHECK(events.back().error == caliper_codes::kHistoryInconsistent);
}

TEST_CASE("loader redo preserves a derived tensor on failure and publishes the last update on success") {
    Fixture f("redo-tensor-update");
    const std::string second = f.ws + "/data/second.safetensors";
    write_safetensors_f32(second, "w", {2, 2}, {9, 10, 11, 12});
    write_text(f.ws + "/data/new.csv", "value\n42\n");

    const auto sum_output = [](const std::string& name) {
        return "[[output]]\nname = \"" + name + "\"\ntensor = \"w\"\n"
               "[[output.transform]]\nop = \"reduce\"\naxis = 1\nfn = \"sum\"\n";
    };
    const auto recipe = [&](const std::string& file) {
        return "caliper_loader = 0\n[loader]\nid = \"scores\"\n[input]\npath = \"data/" + file + "\"\n" +
               sum_output("totals");
    };
    const auto tensor_files = [&] {
        std::set<std::string> names;
        for (const auto& entry : fs::directory_iterator(f.ws + "/tensors"))
            names.insert(entry.path().filename().string());
        return names;
    };
    const auto check_totals = [&](double first, double last, bool extra = false) {
        std::set<std::string> files{"totals.npy"};
        if (extra) files.insert("extra.npy");
        CHECK(tensor_files() == files);
        const auto totals = f.s->store().load_tensor("tensor:totals");
        REQUIRE(totals.error.ok());
        REQUIRE(totals.tensor.numel() == 2);
        CHECK(totals.tensor.element(0) == first);
        CHECK(totals.tensor.element(1) == last);
    };

    const std::string original = recipe("heat.safetensors");
    ok(*f.s, "loader.create", {{"text", original}, {"run", true}});
    check_totals(6, 15);

    const std::string group = "tensor-update";
    ok(*f.s, "loader.update", {{"id", "scores"}, {"text", original + sum_output("extra")}, {"run", true}}, kUi, group);
    check_totals(6, 15, true);
    ok(*f.s, "loader.update",
       {{"id", "scores"}, {"text", recipe("second.safetensors")}, {"run", true}}, kUi, group);
    check_totals(19, 23);
    const auto imported = ok(*f.s, "data.import", {{"paths", {"data/new.csv"}}}, kUi, group);
    REQUIRE(imported.at("loaders").at(0).at("ran") == true);

    // Undo restores the original recipe and leaves the last tensor in place.
    REQUIRE(ok(*f.s, "history.undo").at("steps").at(0).at("count") == 3);
    check_totals(19, 23);

    // Both runs stage totals.npy. The second also removes the staged extra output.
    write_safetensors_f32(second, "w", {2, 2}, {13, 14, 15, 16});
    check_failed_redo(f);
    check_totals(19, 23);

    redo_with_restored_input(f);
    check_totals(27, 31);

    CHECK(ok(*f.s, "loader.delete", {{"id", "scores"}}).at("removed") == json{"tensor:totals"});
    CHECK(f.s->store().load_tensor("tensor:totals").error.code == caliper_codes::kCatalogNotFound);
    CHECK(tensor_files().empty());
}

TEST_CASE("a failed loader update preserves the exact text of a broken recipe") {
    Fixture f("update-broken");
    const std::string file = f.ws + "/loaders/scores.loader.toml";
    const std::string text = "# Keep my draft\r\n[loader]\r\nid = \"scores";
    write_text(file, text);
    f.reopen();
    const auto before = f.s->store().get("scores");
    REQUIRE(before.error);
    REQUIRE(before.record.recipe == text);
    const auto history = ok(*f.s, "history.list");

    const auto update = [&](const char* input) {
        return invoke(*f.s, "loader.update", {{"id", "scores"}, {"text", table_recipe("scores", input)}, {"run", true}});
    };
    const auto failed = update("missing.csv");
    CHECK_FALSE(failed.ok);
    CHECK(failed.error.code == caliper_codes::kLoaderNoMatch);
    CHECK(read_text(file) == text);
    CHECK_FALSE(fs::exists(file + ".tmp"));
    caliper_test::check_loader_row(f.s->store().get("scores").record, before.record);
    CHECK(ok(*f.s, "loader.describe", {{"id", "scores"}}).at("text") == text);
    CHECK(ok(*f.s, "history.list") == history);

    // A successful repair has no undo record because the old text cannot run.
    REQUIRE(update("metrics.csv").ok);
    CHECK(ok(*f.s, "history.list") == history);
    CHECK(ok(*f.s, "catalog.sample", {{"id", "table:scores"}}).at("total_rows") == 4);
}

TEST_CASE("a failed loader update keeps the original recipe and materialized rows") {
    Fixture f("update-table");
    const auto file = f.ws + "/loaders/scores.loader.toml";
    ok(*f.s, "loader.create", {{"text", table_recipe("scores", "metrics.csv")}, {"run", true}});
    const auto text = "# My table\n" + read_text(file);
    write_text(file, text);
    f.reopen();
    const auto description = ok(*f.s, "loader.describe", {{"id", "scores"}});
    REQUIRE(description.at("text") == text);
    const auto sample = ok(*f.s, "catalog.sample", {{"id", "table:scores"}});
    REQUIRE(sample.at("total_rows") == 4);

    // The first output replaces the old table before the second query fails.
    write_text(f.ws + "/data/new.csv", "value\n42\n");
    const auto replacement = table_recipe("scores", "new.csv") +
        "[[output]]\nname = \"other\"\nsql = \"SELECT missing FROM input\"\n";
    CHECK(err(*f.s, "loader.update", {{"id", "scores"}, {"text", replacement}, {"run", true}}) ==
          caliper_codes::kLoaderSql);
    CHECK(read_text(file) == text);
    CHECK(f.s->store().get("scores").record.recipe == text);
    CHECK(ok(*f.s, "loader.describe", {{"id", "scores"}}) == description);
    CHECK(ok(*f.s, "catalog.sample", {{"id", "table:scores"}}) == sample);
    CHECK(f.s->store().sources().size() == 1);
}

TEST_CASE("a failed first run leaves no saved loader or history step") {
    Fixture f("create-failure");
    const auto history = ok(*f.s, "history.list");
    CHECK(err(*f.s, "loader.create", {{"text", table_recipe("scores", "missing.csv")}, {"run", true}}) ==
          caliper_codes::kLoaderNoMatch);
    CHECK(f.s->store().list().empty());
    CHECK(f.s->store().sources().empty());
    CHECK(fs::is_empty(f.ws + "/loaders"));
    CHECK(ok(*f.s, "loader.list").at("loaders").empty());
    CHECK(ok(*f.s, "history.list") == history);
}
