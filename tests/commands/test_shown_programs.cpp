// The GPU programs of all instruments that a window shows (design/gpu-programs.md, Attachment): a session
// with a browser window, the program host of the app, and a link that stands for the attached script.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <core/session/frame_snapshot.h>
#include <core/session/history.h>
#include <core/session/session.h>

#include "core/session/tests/helpers.h"
#include "protocol/caliper_codes.gen.h"
#include "../support/program_link.h"

using namespace caliper_builder;
using namespace session_test;

namespace {

constexpr const char* kSet = CALIPER_NET_PROGRAM_SET;
constexpr const char* kRemove = CALIPER_NET_PROGRAM_REMOVE;

// A program that writes one weight times `factor` times its param.
std::string program(const std::string& id, const std::string& factor, const std::string& gain = "1.0",
                    const std::string& title = "Rows") {
    return "[[program]]\ntitle = \"" + title + "\"\nid = \"" + id + "\"\nwgsl = \"\"\"\nstruct Params { gain: f32 }\n"
           "@group(0) @binding(0) var<storage, read> w: array<f32>;\n@group(0) @binding(1) var<storage, read_write> out: array<f32>;\n"
           "@group(0) @binding(2) var<uniform> params: Params;\n"
           "@compute @workgroup_size(1)\nfn run() { out[0] = w[0] * params.gain * " + factor + "; }\n\"\"\"\n"
           "inputs = [{ var = \"w\", source = \"live:layers.0.weight\" }]\n"
           "output = { kind = \"tensor\", shape = [1] }\nparams = { gain = " + gain + " }\n";
}

const std::string kReadsControl = "{ control = \"gain\", default = 0.5 }";

// An instrument with a control and a panel that shows the output of the program `rows`.
std::string instrument(const std::string& title, const std::string& programs) {
    return "caliper_blueprint = 4\n[instrument]\ntitle = \"" + title + "\"\n[[source]]\nid = \"data\"\n"
           "catalog = \"live:program.rows\"\n[[control]]\nid = \"gain\"\nkind = \"slider\"\nbind = \"value\"\n"
           "options = { min = 0, max = 10, value = 2 }\n" + programs + panel_text("chart", "series", "y = \"data\"");
}

struct Windows {
    caliper_live::AppProgramHost host;
    RecordingProgramLink link;
    std::unique_ptr<Session> s;

    explicit Windows(const std::string& name) : s(open_session(fresh_dir(name))) { s->set_program_host(&host); }
    ~Windows() { s->set_program_host(nullptr); }

    // A save also shows the instrument, thus the first one with a program gets the ID of the blueprint.
    void save(const std::string& id, const std::string& text) {
        ok(*s, "blueprint.new");
        ok(*s, "blueprint.set_text", {{"text", text}});
        ok(*s, "instrument.save", {{"id", id}});
    }
    void open(const std::string& id) {
        ok(*s, "instrument.open", {{"id", id}});
        frame();
    }
    // The browser window `window` shows the instrument `id`.
    void browse(const std::string& id, const std::string& window = "w1") {
        CommandInvocation inv;
        inv.name = "page.snapshot";
        inv.args = {{"window", window}, {"instrument", id}};
        inv.origin = CommandOrigin::ui;
        inv.client = "browser";
        inv.connection = "one";
        const CommandResult r = s->invoke(std::move(inv));
        REQUIRE_MESSAGE(r.ok, r.error.message);
        frame();
    }
    void frame() {
        s->publish_frame();
        host.pump(link, s.get());
        s->publish_frame();
    }
    // The script reports the state of each program that it holds.
    void answer(const std::string& state, const std::string& error = {}) {
        caliper_live::ProgramAnswer a;
        a.programs = caliper_net::Json::array();
        for (const std::string& id : held()) {
            caliper_net::Json item = caliper_net::Json::object();
            item.set("id", id);
            item.set("state", state);
            item.set("sha256", *link.of(kSet, id).back().sha256);
            if (!error.empty()) {
                caliper_net::Json e = caliper_net::Json::object();
                e.set("code", caliper_codes::kProgramCompileFailed);
                e.set("message", error);
                item.set("error", std::move(e));
            }
            a.programs.push(std::move(item));
        }
        link.answers.push_back(std::move(a));
        frame();
    }
    std::vector<std::string> held() const {
        std::vector<std::string> ids;
        for (const auto& m : link.sent) {
            ids.erase(std::remove(ids.begin(), ids.end(), m.id), ids.end());
            if (m.op != kRemove) ids.push_back(m.id);
        }
        return ids;
    }
    // The value of the last param message of the program `id` in the script.
    double gain(const std::string& id) const {
        double value = 0;
        for (const auto& m : link.sent) {
            const caliper_net::Json* params = m.op == kSet ? m.declaration.find("params") : &m.params;
            if (m.id == id && params && params->is_object() && params->has("gain")) value = params->find("gain")->as_double();
        }
        return value;
    }
    std::vector<std::int64_t> steps(const std::string& instrument) { return page_frame(instrument)->kept_steps; }
    std::shared_ptr<const PageFrame> page_frame(const std::string& instrument) {
        return s->publish_frame()->page_of(instrument).frame;
    }
};

using Ids = std::vector<std::string>;
using Steps = std::vector<std::int64_t>;

// The second ID of the program `rows` of the instrument `two`: the first 12 digits of
// printf 'two\nrows' | shasum -a 256
const std::string kSecond = "rows-67746e663158";

// A program that draws points in the live scene `model`, under the path `entity`, or under its default path.
std::string shape(const std::string& id, const std::string& size, const std::string& entity = {}) {
    return "[[program]]\nid = \"" + id + "\"\nwgsl = \"\"\"\n@group(0) @binding(0) var<storage, read> w: array<f32>;\n"
           "@group(0) @binding(1) var<storage, read_write> positions: array<f32>;\n"
           "@group(0) @binding(2) var<storage, read_write> count: atomic<u32>;\n"
           "@compute @workgroup_size(1)\nfn run() { positions[0] = w[0] * " + size + "; atomicStore(&count, 1u); }\n\"\"\"\n"
           "inputs = [{ var = \"w\", source = \"live:layers.0.weight\" }]\n"
           "output = { kind = \"geometry\", panel = \"world\", part = \"points\", max_count = 1, arrays = [\"positions\"]" +
           (entity.empty() ? "" : ", entity = \"" + entity + "\"") + " }\n";
}
std::string scene_instrument(const std::string& title, const std::string& programs) {
    return "caliper_blueprint = 4\n[instrument]\ntitle = \"" + title + "\"\n" + programs +
           "[[panel]]\nid = \"world\"\nprimitive = \"scene\"\nbind = { scene = \"live:model\" }\n";
}

TensorData one_value(float value) {
    std::vector<std::uint8_t> bytes(sizeof value);
    std::memcpy(bytes.data(), &value, sizeof value);
    TensorResult r = TensorData::from_bytes(DType::f32, {1}, std::move(bytes));
    REQUIRE(r.error.ok());
    return r.tensor;
}

}  // namespace

TEST_CASE("shown programs: two instruments with an equal program run it one time") {
    Windows w("shown-programs-equal");
    // The script does not read the title, thus another title is the same program.
    w.save("one", instrument("One", program("rows", "2.0")));
    w.save("two", instrument("Two", program("rows", "2.0", "1.0", "Copy")));
    w.open("one");
    w.browse("two");
    CHECK(w.held() == Ids{"rows"});
    CHECK(w.link.of(kSet, "rows").size() == 1);

    w.s->history().append_view("live:program.rows", 1, one_value(1));
    CHECK(w.steps("one") == Steps{1});
    CHECK(w.steps("two") == Steps{1});
}

TEST_CASE("shown programs: a copy with an edited program runs beside the first one, each with its own data") {
    Windows w("shown-programs-edited");
    w.save("one", instrument("One", program("rows", "2.0")));
    w.save("two", instrument("Two", program("rows", "3.0")));
    w.open("one");
    w.browse("two");
    CHECK(w.held() == Ids{"rows", kSecond});

    w.s->history().append_view("live:program.rows", 1, one_value(1));
    w.s->history().append_view("live:program." + kSecond, 2, one_value(2));
    CHECK(w.steps("one") == Steps{1});
    CHECK(w.steps("two") == Steps{2});

    // The person sees the ID of the blueprint: in the events and in the text of the panel.
    const auto start = w.s->events().read(0, {}, 1000).cursor;
    w.answer("refused", "The view program." + kSecond + " has no place.");
    std::map<std::string, std::string> named;
    for (const Event& e : w.s->events().read(start, {}, 1000).events)
        if (e.kind == EventKind::program) named[e.fields.at("instrument")] = e.fields.at("program");
    CHECK(named == std::map<std::string, std::string>{{"one", "rows"}, {"two", "rows"}});
    const auto two = w.page_frame("two");
    REQUIRE(two->notices.count("chart"));
    CHECK(two->notices.at("chart").command == "Program rows");
    CHECK(two->notices.at("chart").error.message == "The view program.rows has no place.");
}

TEST_CASE("shown programs: an edit of a shared program leaves the other instrument as it is") {
    Windows w("shown-programs-shared-edit");
    w.save("one", instrument("One", program("rows", "2.0")));
    w.save("two", instrument("Two", program("rows", "2.0")));
    w.open("one");
    w.browse("two");
    w.s->history().append_view("live:program.rows", 1, one_value(1));
    REQUIRE(w.held() == Ids{"rows"});

    w.link.sent.clear();
    ok(*w.s, "blueprint.set_text", {{"text", instrument("One", program("rows", "3.0"))}});
    w.frame();
    REQUIRE(w.link.sent.size() == 1);
    CHECK(w.link.sent[0].op == kSet);
    CHECK(w.link.sent[0].id == caliper_live::second_program_id("one", "rows"));
    CHECK(w.steps("one").empty());
    CHECK(w.steps("two") == Steps{1});
}

TEST_CASE("shown programs: a copy whose program reads a control runs with the value of its instrument") {
    Windows w("shown-programs-control");
    w.save("one", instrument("One", program("rows", "2.0", kReadsControl)));
    w.save("two", instrument("Two", program("rows", "2.0", kReadsControl)));
    w.open("one");
    w.browse("two");
    CHECK(w.held() == Ids{"rows", kSecond});
    ok(*w.s, "control.set", {{"id", "gain"}, {"value", 7}, {"instrument", "two"}});
    w.frame();
    CHECK(w.gain("rows") == 2);
    CHECK(w.gain(kSecond) == 7);
}

TEST_CASE("shown programs: the limit of the script counts a shared program one time") {
    Windows w("shown-programs-limit");
    std::string shared = program("rows", "2.0");
    for (int n = 2; n <= CALIPER_NET_MAX_PROGRAMS; ++n) shared += program("p" + std::to_string(n), "2.0");
    w.save("one", instrument("One", shared));
    w.save("two", instrument("Two", shared));
    w.save("three", instrument("Three", program("rows", "3.0")));
    w.open("one");
    w.browse("two");
    CHECK(w.held().size() == CALIPER_NET_MAX_PROGRAMS);
    w.answer("running");

    // One more program has no place. The panel that reads it says why, and the other pages have no such text.
    w.browse("three", "w2");
    caliper_live::ProgramAnswer full;
    full.request_id = w.link.sent.back().request_id;
    REQUIRE(w.link.sent.back().op == kSet);
    full.error_code = CALIPER_NET_ERR_LIMIT;
    full.error_message = "at most 16 programs installed";
    w.link.answers.push_back(full);
    w.frame();
    const auto three = w.page_frame("three");
    REQUIRE(three->notices.count("chart"));
    CHECK(three->notices.at("chart").error.code == caliper_codes::kProgramOverLimits);
    CHECK(three->notices.at("chart").error.message.find("at most 16 programs installed") != std::string::npos);
    CHECK(w.page_frame("one")->notices.empty());
    CHECK(w.page_frame("two")->notices.empty());
}

TEST_CASE("shown programs: the second instrument keeps its programs when the first one closes") {
    Windows w("shown-programs-close");
    w.save("one", instrument("One", program("rows", "2.0") + program("shared", "1.0")));
    w.save("two", instrument("Two", program("rows", "3.0") + program("shared", "1.0", "1.0", "Copy")));
    w.save("other", instrument("Other", ""));
    w.open("one");
    w.browse("two");
    w.answer("running");
    w.s->history().append_view("live:program." + kSecond, 2, one_value(2));
    REQUIRE(w.steps("two") == Steps{2});

    w.link.sent.clear();
    w.open("other");
    REQUIRE(w.link.sent.size() == 1);
    CHECK(w.link.sent[0].op == kRemove);
    CHECK(w.link.sent[0].id == "rows");
    CHECK(w.steps("two") == Steps{2});
    // The first instrument gets its program back under the ID that has its steps.
    w.open("one");
    CHECK(w.link.sent.back().id == "rows");
    CHECK(w.link.of(kSet, kSecond).empty());
}

TEST_CASE("shown programs: a later instrument does not show the kept steps of another program with the same ID") {
    Windows w("shown-programs-later");
    w.save("one", instrument("One", program("rows", "2.0")));
    w.save("two", instrument("Two", program("rows", "3.0")));
    w.open("one");
    w.s->history().append_view("live:program.rows", 1, one_value(1));
    REQUIRE(w.steps("one") == Steps{1});
    w.open("two");
    CHECK(w.steps("two").empty());
    w.open("one");
    CHECK(w.steps("one") == Steps{1});
}

TEST_CASE("shown programs: an edit writes the ID of the blueprint, and never the second ID of another instrument") {
    Windows w("shown-programs-edit");
    w.save("one", instrument("One", program("rows", "2.0")));
    w.save("two", instrument("Two", program("rows", "3.0")));
    w.open("one");
    w.browse("two");
    REQUIRE(w.held() == Ids{"rows", kSecond});
    CHECK(err(*w.s, "source.add", {{"id", "picked"}, {"catalog", "live:program." + kSecond}}) == caliper_codes::kProgramNotFound);

    w.open("two");
    ok(*w.s, "source.add", {{"id", "picked"}, {"catalog", "live:program." + kSecond}});
    const auto edited = w.s->open_blueprint();
    CHECK(edited->blueprint.sources.back().id == "picked");
    CHECK(edited->blueprint.sources.back().catalog == "live:program.rows");
}

TEST_CASE("shown programs: the entities of two different programs have two paths, and each page knows its own") {
    Windows w("shown-programs-entities");
    const auto drawn = [&](const std::string& id) {
        return w.link.of(kSet, id).back().declaration.find("output")->find("entity")->as_string();
    };
    const auto entities = [&](const std::string& instrument) { return w.page_frame(instrument)->program_entities.at("model"); };
    using Paths = std::map<std::string, std::string>;
    // The digits are the first 12 of: printf 'two\n<path>' | shasum -a 256
    std::string first, second, one, two;
    SUBCASE("one program ID with the default path") {
        one = shape("near", "1.0"), two = shape("near", "2.0");
        first = "programs/near", second = "programs/near-cfa91d2301fd";
    }
    SUBCASE("one program ID with a path of its own") {
        one = shape("near", "1.0", "shapes/near"), two = shape("near", "2.0", "shapes/near");
        first = "shapes/near", second = "shapes/near-9c45979f8e3a";
    }
    SUBCASE("two program IDs with one path") {
        one = shape("near", "1.0", "shapes/near"), two = shape("far", "1.0", "shapes/near");
        first = "shapes/near", second = "shapes/near-9c45979f8e3a";
    }
    w.save("one", scene_instrument("One", one));
    w.save("two", scene_instrument("Two", two));
    w.open("one");
    w.browse("two");
    const Ids held = w.held();
    REQUIRE(held.size() == 2);
    CHECK(drawn(held[0]) == first);
    CHECK(drawn(held[1]) == second);
    CHECK(entities("one") == Paths{{second, ""}});
    CHECK(entities("two") == Paths{{first, ""}, {second, first}});

    // The path stays with the instrument that had it first.
    w.save("other", instrument("Other", ""));
    w.open("other");
    CHECK(w.held() == Ids{held[1]});
    CHECK(entities("two") == Paths{{second, first}});
}

TEST_CASE("shown programs: a page draws the entity of a shared program and not the one of another instrument") {
    Windows w("shown-programs-shared-entity");
    w.save("one", scene_instrument("One", shape("near", "1.0") + shape("own", "1.0")));
    w.save("two", scene_instrument("Two", shape("near", "1.0")));
    w.open("one");
    w.browse("two");
    CHECK(w.held() == Ids{"near", "own"});
    CHECK(w.page_frame("one")->program_entities.empty());
    CHECK(w.page_frame("two")->program_entities ==
          ProgramEntities{{"model", {{"programs/own", ""}}}});
}

TEST_CASE("shown programs: a second path keeps the limit of a segment") {
    // 63 characters, the limit of a segment (runtime/scene/path.h)
    const std::string segment(63, 'x'), start(50, 'x');
    CHECK(caliper_live::second_entity_path("two", "a/" + segment) == "a/" + start + "-b053175156c2");
    CHECK(caliper_live::second_entity_path("two", segment) == start + "-9976102a32de");
}
