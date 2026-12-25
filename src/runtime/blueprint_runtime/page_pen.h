#pragma once
// The pen of a browser page on the pad of Stroke Evidence. The app window owns the ink and evaluates it. The page sends
// what the person does as stroke.input commands, and until the ink of the app window has an input, the pad of the page
// paints that input over the ink. Thus the person sees each point at once, and no point shows two times.
#include "runtime/interface_engine/ui_frame.h"

#include <core/session/page_ink.h>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace caliper_host {

class PagePen {
public:
    // The command that the pad gives its input with. The app window takes it with stroke::Controller.
    static constexpr const char* kCommand = "stroke.edit";

    // `window` is the ID that the page gives itself. A new load of the page has a new ID, because its gestures start again.
    explicit PagePen(std::string window) : window_(std::move(window)) {}

    // The ink of the newest answer, null while the app window shows no pad.
    void show(std::shared_ptr<const caliper_builder::PageInk> ink);
    bool on(const std::string& panel) const { return ink_ && ink_->panel == panel; }
    // Gives the pad the ink and the input that the ink does not have.
    void prepare(caliper_ui::UiFrameInput& input) const;
    // Takes the stroke.edit of the pad and gives the arguments of its stroke.input commands, in order.
    std::vector<nlohmann::json> intake(const nlohmann::json& edit);
    // An input of this gesture did not reach the pad. The page removes what the ink does not have of the gesture.
    void refused(std::uint64_t gesture);

private:
    struct Input {
        std::uint64_t serial = 0, gesture = 0;
        std::string action;
        bool erase = false;
        double radius = 0;
        int digit = 0;
        std::size_t first = 0;   // the place of its first point in the gesture
        std::vector<std::pair<double, double>> points;
    };
    void end_gesture();
    std::string window_;
    std::shared_ptr<const caliper_builder::PageInk> ink_;
    std::vector<Input> waiting_;                    // what the ink does not have yet
    std::pair<double, double> taken_{0, 0};         // the last point of the open gesture that the ink has
    std::uint64_t epoch_ = 1, revision_ = 0, serial_ = 0;
    std::uint64_t gesture_ = 0, last_gesture_ = 0;  // the open one or 0, and the newest one
    std::size_t points_ = 0;                        // of the newest gesture
};

}  // namespace caliper_host
