// The pen input of the browser pages (stroke.input) and the ink that they show (page_ink.h).
//
// The session gives each input a place in one order, and the pad of the app window paints the inputs in that order. The
// app then gives the ink back with the last input that it has. A page thus knows which part of its own input the ink
// has, and it paints only the rest over it.
#include "core/session/session_internal.h"
#include "protocol/caliper_codes.gen.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <utility>

namespace caliper_builder {

using namespace session_internal;
using nlohmann::json;

namespace {

// FNV-1a of what a page sees of the ink.
std::string version_of(const PageInk& ink) {
    std::uint64_t h = 1469598103934665603ull;
    const auto bytes = [&](const void* data, std::size_t size) {
        const auto* b = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < size; ++i) h = (h ^ b[i]) * 1099511628211ull;
    };
    const auto number = [&](std::uint64_t v) { bytes(&v, sizeof v); };
    const auto text = [&](const std::string& s) {
        number(s.size());
        bytes(s.data(), s.size());
    };
    text(ink.instrument);
    text(ink.panel);
    bytes(ink.pixels.data(), ink.pixels.size() * sizeof(float));
    for (const bool flag : {ink.writable, ink.updating, ink.missing, ink.connected}) number(flag);
    for (const auto& [window, part] : ink.taken) {
        text(window);
        number(part.gesture);
        number(part.points);
        number(part.open);
    }
    char out[17];
    std::snprintf(out, sizeof out, "%016llx", static_cast<unsigned long long>(h));
    return out;
}

}  // namespace

std::shared_ptr<const PageInk> Session::Impl::ink_of(const std::string& instrument) const {
    return page_ink && page_ink->instrument == instrument ? page_ink : nullptr;
}

void Session::Impl::add_stroke_input(StrokeInput input) {
    input.serial = ++stroke_serial;
    auto next = std::make_shared<StrokeInputs>(stroke_inputs ? *stroke_inputs : StrokeInputs{});
    next->push_back(std::move(input));
    stroke_inputs = std::move(next);
}

// Closes the open stroke of each page but `except`, as a release does. The ink that arrived stays.
void Session::Impl::close_page_strokes(const std::string& except) {
    for (auto& [window, stroke] : page_strokes) {
        if (!stroke.open || window == except) continue;
        stroke.open = false;
        StrokeInput release;
        release.window = window;
        release.gesture = stroke.gesture;
        release.action = "release";
        release.total = stroke.points;
        add_stroke_input(std::move(release));
    }
}

CommandOutput Session::Impl::stroke_input(const CommandContext& ctx) {
    const json& args = ctx.invocation.args;
    const std::string wanted = str_arg(args, "instrument"), panel = str_arg(args, "panel");
    if (!page_ink || !page_ink->writable || page_ink->panel != panel || (!wanted.empty() && wanted != page_ink->instrument))
        return CommandOutput::fail(Error(caliper_codes::kPanelNotFound,
            "The app window shows no pad " + panel + " that takes ink.", "args.panel"));
    StrokeInput input;
    input.window = str_arg(args, "window");
    input.gesture = args.at("gesture").get<std::uint64_t>();
    input.action = str_arg(args, "action");
    input.erase = args.value("erase", false);
    const auto need = [&](const char* field) {
        return Error(caliper_codes::kCommandInvalidArgs, "The action " + input.action + " needs " + field + ".",
                     std::string("args.") + field);
    };
    if (input.action == "ink") {
        for (const char* field : {"radius", "points"})
            if (!args.contains(field)) return CommandOutput::fail(need(field));
        input.radius = args.at("radius").get<double>();
        for (const auto& point : args.at("points"))
            input.points.emplace_back(point.at(0).get<double>(), point.at(1).get<double>());
    } else if (input.action == "stamp") {
        if (!args.contains("digit")) return CommandOutput::fail(need("digit"));
        input.digit = args.at("digit").get<int>();
    }
    auto& stroke = page_strokes[input.window];
    // The app window closed this gesture, for example when the cursor moved. The page learns it from the ink.
    if (input.gesture < stroke.gesture || (input.gesture == stroke.gesture && !stroke.open))
        return CommandOutput::ok(json::object());
    if (input.gesture > stroke.gesture) {
        // The person has one pen in the browser session. A stroke that is still open there lost its release.
        close_page_strokes();
        stroke.gesture = input.gesture;
        stroke.points = 0;
    }
    stroke.points += input.points.size();
    stroke.open = input.action == "ink";
    input.total = stroke.points;
    add_stroke_input(std::move(input));
    return CommandOutput::ok(json::object());
}

void Session::set_page_ink(std::optional<PageInk> ink) {
    auto& s = *impl_;
    s.queue->check_sequence();
    if (ink && !ink->writable) ink->open.clear();
    if (s.stroke_inputs) {
        // The ink has the inputs up to its serial. Without a pad that takes ink, no one paints the others.
        StrokeInputs rest;
        for (const auto& input : *s.stroke_inputs) {
            if (!ink || !ink->writable) continue;
            if (input.serial > ink->serial) rest.push_back(input);
            else s.page_strokes[input.window].taken = {input.gesture, input.total, input.action == "ink"};
        }
        if (rest.size() != s.stroke_inputs->size())
            s.stroke_inputs = rest.empty() ? nullptr : std::make_shared<const StrokeInputs>(std::move(rest));
    }
    for (auto& [window, stroke] : s.page_strokes) {
        if (!ink || !ink->writable) {
            // The page gets no more of its strokes, and it removes what the ink does not have.
            stroke.open = false;
            stroke.taken = {stroke.gesture, stroke.points, false};
        } else if (stroke.taken.open && !ink->open.count(window)) {
            // The app window closed the stroke. The later points of this gesture paint nothing.
            stroke.taken.open = false;
            if (stroke.gesture == stroke.taken.gesture) stroke.open = false;
        }
    }
    if (!ink) {
        s.page_ink.reset();
        s.page_ink_version.clear();
        return;
    }
    for (const auto& [window, stroke] : s.page_strokes)
        if (stroke.taken.gesture) ink->taken[window] = stroke.taken;
    auto version = version_of(*ink);
    if (s.page_ink && version == s.page_ink_version) return;
    s.page_ink = std::make_shared<const PageInk>(std::move(*ink));
    s.page_ink_version = std::move(version);
}

}  // namespace caliper_builder
