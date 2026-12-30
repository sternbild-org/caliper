// Headless bound text checks use the current evaluation or its retained value.
// The test owns all sources and reads the result on the frame thread.
// The case of the suite "gpu" draws the layout shares into the offscreen canvas.
// With CALIPER_BLUEPRINT_TEST_DUMP=<folder> each image is kept as a PNG, to look at.
#include "protocol/env_gen.h"
#include "runtime/blueprint_runtime/blueprint_annotations.h"

#include "runtime/blueprint_runtime/blueprint_layout.h"

#include "core/stores/export_service.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_canvas.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"

#include <doctest/doctest.h>

#include <core/commands/command_table.h>
#include <core/commands/schema.h>
#include <core/session/blueprint_edit.h>
#include <core/session/event.h>
#include <core/session/page_snapshot.h>

#include <cstdlib>
#include <map>
#include <string>

using namespace caliper_host;
using namespace blueprint_test;
using nlohmann::json;

namespace {

void dump(const Image& img, const std::string& name) {
    const char* dir = std::getenv(caliper_env::kBlueprintTestDump);
    if (!dir || !*dir || img.px.empty()) return;
    export_write_png_atomic(std::string(dir) + "/" + name + ".png", img.px.data(), (uint32_t)img.w, (uint32_t)img.h);
}

caliper_builder::blueprint::Reference ref(caliper_builder::blueprint::Reference::Kind kind, const std::string& target,
                                     json fallback, std::optional<std::string> field = std::nullopt) {
    caliper_builder::blueprint::Reference r;
    r.kind = kind;
    r.target = target;
    r.field = std::move(field);
    r.fallback = std::move(fallback);
    return r;
}

}  // namespace

TEST_CASE("a bound text reads its references' defaults without a session, and a dash for a missing value") {
    caliper_builder::blueprint::BoundText t;
    t.format = "Step {step:,d}  Loss {loss:.3f}  Token {token:d}";
    t.fields["step"] = ref(caliper_builder::blueprint::Reference::Kind::state, "cursor", 12000, "step");
    t.fields["token"] = ref(caliper_builder::blueprint::Reference::Kind::state, "token", 7);
    t.fields["loss"] = std::string("loss");
    const BlueprintLiveHost host;   // no session: references give their defaults
    const auto values = blueprint_bound_text_values(t, host);
    CHECK(values.at("step") == json(12000));
    CHECK(values.at("token") == json(7));
    CHECK(values.at("loss").is_null());
    CHECK(blueprint_bound_text_string(t, host, {}) == "Step 12,000  Loss \xE2\x80\x93  Token 7");
    // An extra field, such as a text panel's bound value.
    caliper_builder::blueprint::BoundText v;
    v.format = "Value {value:.2f}";
    CHECK(blueprint_bound_text_string(v, host, {{"value", 0.125}}) == "Value 0.12");
    // A format that does not parse gives no text.
    caliper_builder::blueprint::BoundText bad;
    bad.format = "{nope";
    CHECK(blueprint_bound_text_string(bad, host, {}).empty());
}

TEST_CASE("a histogram annotation reads the cursor, controls, picks and kept data from one frame") {
    namespace cb = caliper_builder;
    using Kind = cb::blueprint::Reference::Kind;
    cb::blueprint::Blueprint bp;
    cb::blueprint::Control gain;
    gain.id = "gain";
    gain.bind = "param:gain";
    bp.controls.push_back(gain);
    cb::PageFrame frame;
    frame.cursor.step = 17;
    frame.states["range"] = {2, 9};
    frame.controls["width"] = 0.5;
    frame.picks["points"].entity = "cloud";
    frame.run_state.emplace();
    frame.run_state->attached = true;
    cb::RunParam param;
    param.name = "gain";
    param.value = 1;
    param.pending = 2;
    frame.run_state->params.push_back(param);
    auto sample = cb::TensorData::allocate(cb::DType::f32, {1});
    REQUIRE(sample.error.ok());
    *reinterpret_cast<float*>(sample.tensor.mutable_data()) = 0.25f;
    frame.kept_values.push_back({"loss", 17, sample.tensor});

    std::vector<cb::CommandInvocation> commands;
    const BlueprintFrameInput host{bp, frame, commands};
    cb::blueprint::BoundText label;
    label.fields["step"] = ref(Kind::state, "cursor", 0, "step");
    label.fields["right"] = ref(Kind::state, "range", 0, "hi");
    label.fields["gain"] = ref(Kind::control, "gain", 0);
    label.fields["width"] = ref(Kind::control, "width", 0);
    label.fields["picked"] = ref(Kind::selection, "points", "", "entity");
    label.fields["missing"] = ref(Kind::state, "absent", 3);
    label.fields["loss"] = std::string("loss");
    const auto values = blueprint_bound_text_values(label, host);
    CHECK(values.at("step") == 17);
    CHECK(values.at("right") == 9);
    CHECK(values.at("gain") == 2);
    CHECK(values.at("width") == 0.5);
    CHECK(values.at("picked") == "cloud");
    CHECK(values.at("missing") == 3);
    CHECK(values.at("loss") == 0.25);
    label.format = "Step {step:d}  Loss {loss:.2f}  Value {value:d}";
    CHECK(blueprint_bound_text_string(label, host, {{"value", 9}}) == "Step 17  Loss 0.25  Value 9");
}

TEST_CASE("a plot click from the published frame puts one command in the outbox") {
    namespace cb = caliper_builder;
    const cb::blueprint::Blueprint bp;
    const cb::PageFrame frame;
    std::vector<cb::CommandInvocation> commands;
    const BlueprintFrameInput input{bp, frame, commands};
    AnnotationInput(input).pick("bins", "peak", 1.25, 3.0);
    REQUIRE(commands.size() == 1);
    CHECK(commands.front().name == "annotation.pick");
    CHECK(commands.front().source_panel == "bins");
    CHECK(commands.front().origin == cb::CommandOrigin::ui);
    CHECK(commands.front().args == json{{"panel", "bins"}, {"id", "peak"}, {"x", 1.25}, {"y", 3.0}});
}

TEST_CASE("a plot click on the live host sends a pick event that its schema accepts") {
    namespace cb = caliper_builder;
    struct Sent final : cb::EventSink {
        std::vector<cb::Event> events;
        std::uint64_t push(cb::Event event) override {
            events.push_back(std::move(event));
            return events.size();
        }
    } sent;
    BlueprintLiveHost host;
    host.events = &sent;
    AnnotationInput(host).pick("bins", "peak", 1.25, 3.0);
    REQUIRE(sent.events.size() == 1);
    sent.events[0].seq = 1;
    json event = cb::event_json(sent.events[0]);
    CHECK(event["position"] == json::array({1.25, 3.0}));
    const json schema = cb::find_command_descriptor("events.wait")->result["properties"]["events"]["items"];
    const cb::Error fault = cb::validate_command_value(schema, event, "event");
    CHECK_MESSAGE(fault.ok(), fault.where << ": " << fault.message);
    for (const json& position : {json::array({0.5, 1.0, -2.0}), json(nullptr)}) {
        event["position"] = position;
        CHECK(cb::validate_command_value(schema, event, "event").ok());
    }
}

// A bound text field reads an evaluation source by the rule of the resolver:
// the newest reply when the source states no history, also at a held cursor,
// and the reply kept at the cursor when it states history.
TEST_CASE("a bound text reads the newest evaluation reply at a held cursor, and a stated history its kept reply") {
    const caliper_builder::blueprint::Blueprint bp = parse(
        "caliper_blueprint = 4\n[[source]]\nid = \"loss\"\ncatalog = \"live:loss\"\n"
        "[[source]]\nid = \"score\"\ncatalog = \"live:eval.score\"\n"
        "[[source]]\nid = \"recorded\"\ncatalog = \"live:eval.score\"\nhistory = 64\n");
    auto one = [](float v) {
        caliper_builder::TensorResult r = caliper_builder::TensorData::allocate(caliper_builder::DType::f32, {1});
        REQUIRE(r.error.ok());
        *reinterpret_cast<float*>(r.tensor.mutable_data()) = v;
        return r.tensor;
    };
    caliper_builder::StepHistory history;
    history.configure(bp);
    history.append_view("live:loss", 10, one(0.5f));
    history.append_view("live:eval.score", 10, one(1));
    caliper_builder::CursorState hold;
    hold.live = false;
    hold.step = 10;
    REQUIRE(history.set_cursor(hold).step == 10);
    history.append_view("live:loss", 20, one(0.25f));
    history.append_view("live:eval.score", 20, one(2));

    caliper_builder::blueprint::BoundText t;
    t.format = "Now {now:.0f}  Then {then:.0f}";
    t.fields["now"] = std::string("score");
    t.fields["then"] = std::string("recorded");
    BlueprintLiveHost host;
    host.history = &history;
    host.blueprint = &bp;
    const auto values = blueprint_bound_text_values(t, host);
    CHECK(values.at("now") == json(2.0));
    CHECK(values.at("then") == json(1.0));
    CHECK(blueprint_bound_text_string(t, host, {}) == "Now 2  Then 1");
}

TEST_CASE("a bound evaluation text reads the live reply when its raw history exceeds the budget") {
    namespace cb = caliper_builder;
    const auto bp = parse("caliper_blueprint = 4\n[[source]]\nid = \"score\"\n"
                          "catalog = \"live:eval.score\"\n"
                          "transform = [{ op = \"slice\", axis = 0, index = 0 }]\n");
    auto value = cb::TensorData::allocate(cb::DType::f32, {32});
    REQUIRE(value.error.ok());
    auto* elements = reinterpret_cast<float*>(value.tensor.mutable_data());
    for (int i = 0; i < 32; ++i) elements[i] = float(i + 7);
    cb::StepHistory history(64);
    history.configure(bp);
    history.append_view("live:eval.score", 10, value.tensor);
    CHECK_FALSE(history.at("live:eval.score", 10).has_value());

    class LiveReply final : public cb::CatalogDataSource {
    public:
        cb::TensorData tensor;
        std::uint64_t generation(const std::string&) override { return 1; }
        cb::ServedData read(const std::string&, const cb::ServedRequest&) override {
            cb::ServedData data;
            data.tensor = tensor;
            data.step = 10;
            return data;
        }
    };
    auto live = std::make_shared<LiveReply>();
    live->tensor = value.tensor;
    cb::DataSources sources;
    REQUIRE(sources.set(cb::CatalogKind::live, live));
    BlueprintLiveHost host;
    host.history = &history;
    host.blueprint = &bp;
    host.sources = &sources;
    cb::blueprint::BoundText text;
    text.fields["score"] = std::string("score");
    CHECK(blueprint_bound_text_values(text, host).at("score") == json(7.0));
}

TEST_SUITE("gpu") {

TEST_CASE("annotations: the layout shares at 2560 by 1440 and at 1440 by 900") {
    if (!canvas()) return;
    const caliper_builder::blueprint::Blueprint s = parse(R"toml(caliper_blueprint = 4
[[source]]
id = "w"
catalog = "tensor:w"
[[panel]]
id = "world"
primitive = "heatmap"
bind = { values = "w" }
[[panel]]
id = "detail"
primitive = "heatmap"
bind = { values = "w" }
[[panel]]
id = "loss"
primitive = "series"
bind = { y = "w" }
[[control]]
id = "lr"
kind = "slider"
bind = "value"
options = { min = 0.0, max = 1.0 }
[layout]
split = "vertical"
shares = [6, 3, 1]
children = [
  { split = "horizontal", shares = [3, 2], children = [{ panel = "world", min = [48, 20] }, "detail"] },
  "loss",
  "lr",
]
)toml");
    const BlueprintLook look = house_blueprint_look();
    for (const auto& [w, h] : {std::pair<float, float>{2560, 1440}, {1440, 900}}) {
        const BlueprintLayout l = compute_blueprint_layout(*s.layout, s, {0, 0, w, h}, BlueprintLayoutMetrics::for_text_scale(1.0f));
        const float k = 600.0f / w;   // drawn at 600 pixels wide
        const Image img = render(640, 400, [&](const ImRect& area) {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(area.Min, area.Max, look.ground);
            for (const BlueprintLayoutPanel& p : l.panels) {
                const ImVec2 a(area.Min.x + 20 + p.rect.x * k, area.Min.y + 20 + p.rect.y * k);
                const ImVec2 b(a.x + p.rect.w * k, a.y + p.rect.h * k);
                dl->AddRectFilled(a, b, p.control ? look.plate_hover : look.plate);
                dl->AddRect(a, b, look.rule);
                const std::string t = p.id + " " + std::to_string((int)p.rect.w) + "x" + std::to_string((int)p.rect.h);
                dl->AddText(ImVec2(a.x + 4, a.y + 2), look.text, t.c_str());
            }
        });
        dump(img, "annot-layout-" + std::to_string((int)w) + "x" + std::to_string((int)h));
        CHECK(l.panels.size() == 4);
    }
}

}  // TEST_SUITE("gpu")
