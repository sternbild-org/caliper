// The cursor commands cursor.get, cursor.set and cursor.step
// (design/instrument-interface.md, Commands, Cursor Commands and Cursor
// Events). They read and move the cursor of the session's StepHistory, copy
// it into the value store for references to the built-in state `cursor`,
// and add one `cursor` event for each change that a command makes.
#include "protocol/caliper_codes.gen.h"
#include <core/command_keys.gen.h>
#include "core/events_gen.h"

#include <core/session/interactive_commands.h>

#include <cstdint>
#include <limits>

namespace caliper_builder {

namespace {

using json = nlohmann::json;

Error no_history() {
    return Error(caliper_codes::kCursorNoHistory,
                 "No source keeps steps yet, so the cursor has no step to move to; a source whose root is a live "
                 "tensor keeps 64 steps once its view sends values.",
                 "");
}

json sources_json(const InstrumentHistory& history) {
    json out = json::array();
    for (const KeptSource& k : history.kept())
        out.push_back({{cmd::CursorSource::kId, k.id},
                       {cmd::CursorSource::kFirst, k.first},
                       {cmd::CursorSource::kLast, k.last},
                       {cmd::CursorSource::kSteps, k.steps},
                       {cmd::CursorSource::kRequested, k.requested},
                       {cmd::CursorSource::kBytes, k.bytes},
                       {cmd::CursorSource::kNote, k.note.empty() ? json(nullptr) : json(k.note)}});
    return out;
}

// Adds one `cursor` event (events.h) with the change and the cursor's
// fields.
void push_cursor_event(EventSink* events, const CursorState& c, const std::string& change, CommandOrigin origin) {
    if (!events) return;
    Event e;
    e.kind = EventKind::cursor;
    e.origin = command_origin_name(origin);
    e.fields = {{event_field::kChange, change},
                {event_field::kStep, c.step},
                {event_field::kFirst, c.first},
                {event_field::kLatest, c.latest},
                {event_field::kPlaying, c.playing},
                {event_field::kSpeed, c.speed}};
    events->push(std::move(e));
}

}  // namespace

CommandOutput cursor_command(const CommandContext& ctx, InteractiveContext& ic, const CursorEncoder& encode) {
    const std::string& name = ctx.invocation.name;
    const json& args = ctx.invocation.args;
    InstrumentHistory& history = ic.history;
    if (name == "cursor.get") {
        const auto retained = history.history().read_view();
        const InstrumentHistory view(*retained, history.key());
        return CommandOutput::ok({{"cursor", encode(view.cursor())}, {"sources", sources_json(view)}});
    }
    if (name == "cursor.step") {
        const json count = args.value("count", json());
        if (!count.is_number_integer() || count.get<std::int64_t>() == 0 || count.get<std::int64_t>() < -1000 ||
            count.get<std::int64_t>() > 1000)
            return CommandOutput::fail(
                Error(caliper_codes::kCommandInvalidArgs, "count must be an integer from -1000 to 1000 and not 0.",
                      "args.count"));
        if (history.kept_steps().empty()) return CommandOutput::fail(no_history());
        const CursorState c = history.step_cursor(count.get<std::int64_t>());
        push_cursor_event(ic.events, c, "moved", ctx.invocation.origin);
        return CommandOutput::ok({{"cursor", encode(c)}});
    }
    if (name != "cursor.set") return CommandOutput::fail(not_implemented(name));

    const CursorState before = history.cursor();
    const bool has_live = args.contains("live") && args["live"].is_boolean();
    const bool has_step = args.contains("step") && args["step"].is_number_integer();
    const bool has_playing = args.contains("playing") && args["playing"].is_boolean();
    if (args.contains("speed")) {
        const json& s = args["speed"];
        if (!s.is_number() || s.get<double>() < 0.1 || s.get<double>() > 1000.0)
            return CommandOutput::fail(
                Error(caliper_codes::kCommandInvalidArgs, "speed must be a number from 0.1 to 1000.", "args.speed"));
    }
    // A step past the signed range would wrap to a negative one.
    if (has_step && args["step"].is_number_unsigned() &&
        args["step"].get<std::uint64_t>() > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
        return CommandOutput::fail(
            Error(caliper_codes::kCommandInvalidArgs, "step is a whole number in the signed 64-bit range.",
                  "args.step"));
    const CursorState wanted = cursor_wanted(before, args);
    const bool moves = has_step || has_playing || (has_live && !wanted.live);
    if (moves && !wanted.live && history.kept_steps().empty()) return CommandOutput::fail(no_history());
    const CursorState c = history.set_cursor(wanted);
    std::string change;
    if (c.live && !before.live) change = "live";
    else if (c.playing && !before.playing) change = "playing";
    else if (has_step) change = "moved";
    else if (!c.live && before.live) change = "held";
    else if (!c.playing && before.playing) change = "held";
    if (!change.empty()) push_cursor_event(ic.events, c, change, ctx.invocation.origin);
    return CommandOutput::ok({{"cursor", encode(c)}});
}

}  // namespace caliper_builder
