#include "runtime/blueprint_runtime/page_pen.h"

#include <algorithm>
#include <iterator>

namespace caliper_host {

using nlohmann::json;

void PagePen::end_gesture() {
    gesture_ = 0;
    ++epoch_;   // the pad also ends the drag that draws the gesture
}

void PagePen::refused(std::uint64_t gesture) {
    waiting_.erase(std::remove_if(waiting_.begin(), waiting_.end(),
                       [&](const Input& input) { return input.gesture == gesture; }), waiting_.end());
    if (gesture_ == gesture) end_gesture();
}

void PagePen::show(std::shared_ptr<const caliper_builder::PageInk> ink) {
    ink_ = std::move(ink);
    if (!ink_ || !ink_->writable) {
        waiting_.clear();
        if (gesture_) end_gesture();
        return;
    }
    const auto it = ink_->taken.find(window_);
    if (it == ink_->taken.end()) return;
    const auto& taken = it->second;
    if (!taken.open && taken.gesture == gesture_) {
        // The app window closed the gesture, for example because the cursor moved. Its later points paint nothing.
        waiting_.clear();
        end_gesture();
        return;
    }
    for (auto& input : waiting_) {
        if (input.gesture != taken.gesture || input.action != "ink" || taken.points <= input.first) continue;
        const auto have = std::min(input.points.size(), taken.points - input.first);
        if (!have) continue;
        taken_ = input.points[have - 1];
        input.points.erase(input.points.begin(), input.points.begin() + static_cast<std::ptrdiff_t>(have));
        input.first += have;
    }
    waiting_.erase(std::remove_if(waiting_.begin(), waiting_.end(), [&](const Input& input) {
        if (input.gesture != taken.gesture) return input.gesture < taken.gesture;
        return input.action == "ink" ? input.points.empty() : !taken.open;
    }), waiting_.end());
}

void PagePen::prepare(caliper_ui::UiFrameInput& input) const {
    input.page_command = kCommand;
    auto& pen = input.props["stroke"];
    // The pad draws the ink of a page with the fields of the app window (stroke::Controller::prepare). `gesture` and
    // `square` also let the host end a drag when the epoch changes.
    pen = {{"remote", true}, {"window", window_}, {"epoch", epoch_}, {"revision", revision_}, {"gesture", gesture_},
           {"last_gesture", last_gesture_}, {"pixels", ink_->pixels}, {"writable", ink_->writable},
           {"updating", ink_->updating}, {"missing", ink_->missing}, {"connected", ink_->connected}, {"square", 0},
           {"serial", 0}, {"request_full", false}, {"rasters", json::array()}, {"strokes", json::array()},
           {"input", json::array()}};
    if (const auto it = ink_->taken.find(window_); it != ink_->taken.end() && it->second.open)
        pen["strokes"].push_back({{"window", window_}, {"gesture", it->second.gesture}, {"x", taken_.first}, {"y", taken_.second}});
    for (const auto& item : waiting_) {
        json o = {{"serial", item.serial}, {"window", window_}, {"gesture", item.gesture}, {"action", item.action},
                  {"begins", item.first == 0}, {"erase", item.erase}, {"radius", item.radius}, {"digit", item.digit},
                  {"points", json::array()}};
        for (const auto& [x, y] : item.points) {
            o["points"].push_back(x);
            o["points"].push_back(y);
        }
        pen["input"].push_back(std::move(o));
    }
}

std::vector<json> PagePen::intake(const json& edit) {
    std::vector<json> commands;
    if (!ink_ || !ink_->writable || edit.value("revision", std::uint64_t{0}) != revision_ + 1 || edit.value("epoch", std::uint64_t{0}) != epoch_)
        return commands;
    ++revision_;
    for (const auto& given : edit.at("input")) {
        Input input;
        input.serial = ++serial_;
        input.gesture = given.at("gesture").get<std::uint64_t>();
        input.action = given.at("action").get<std::string>();
        json args = {{"window", window_}, {"panel", ink_->panel}, {"gesture", input.gesture}, {"action", input.action}};
        if (input.gesture != last_gesture_) points_ = 0;
        last_gesture_ = input.gesture;
        gesture_ = input.action == "ink" ? input.gesture : 0;
        if (input.action == "ink") {
            input.erase = given.at("erase").get<bool>();
            input.radius = given.at("radius").get<double>();
            input.first = points_;
            args["points"] = json::array();
            const auto& points = given.at("points");
            for (std::size_t i = 0; i + 1 < points.size(); i += 2) {
                input.points.emplace_back(points[i].get<double>(), points[i + 1].get<double>());
                args["points"].push_back({points[i], points[i + 1]});
            }
            points_ += input.points.size();
            args["erase"] = input.erase;
            args["radius"] = input.radius;
        } else if (input.action == "stamp") {
            input.digit = given.at("digit").get<int>();
            args["digit"] = input.digit;
        } else if (input.action == "cancel") {
            // The part that the ink has goes with the answer of the app window.
            waiting_.erase(std::remove_if(waiting_.begin(), waiting_.end(),
                               [&](const Input& w) { return w.gesture == input.gesture; }), waiting_.end());
        }
        commands.push_back(std::move(args));
        waiting_.push_back(std::move(input));
    }
    return commands;
}

}  // namespace caliper_host
