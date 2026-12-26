#pragma once
// The ink on the pad of Stroke Evidence, as the app window gives it to each window of the person, and the pen input that
// a page of the browser sends back (stroke.input). The app window owns the ink and paints each input. A page shows the
// ink that it got, with its own input that this ink does not have yet.

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace caliper_builder {

// The pad has the 28 x 28 cells of an MNIST digit.
inline constexpr int kInkCells = 28;

// One stroke.input command: what the person did on the pad in one page.
struct StrokeInput {
    std::uint64_t serial = 0;    // its place in the order of all pen input of the session, from 1
    std::string window;          // the page that sent it
    // The number of the gesture or of the button press in that page. It grows, thus points for a closed gesture paint nothing.
    std::uint64_t gesture = 0;
    std::string action;          // ink, release, cancel, clear, center or stamp
    bool erase = false;
    double radius = 0;           // of the brush, in cells
    int digit = 0;               // of a stamp
    std::vector<std::pair<double, double>> points;   // in cells
    std::size_t total = 0;       // the points of the gesture up to the last one of this command
    // A gesture that the app window closed gets no new ink from its later points.
    bool begins() const { return total == points.size(); }
};

struct PageInk {
    // The part of a page's input that the ink has. A page removes this part from its own input.
    struct Taken {
        std::uint64_t gesture = 0;   // the newest one; each earlier one is complete
        std::size_t points = 0;      // of that gesture
        bool open = false;           // it can get more points
        friend bool operator==(const Taken& a, const Taken& b) {
            return a.gesture == b.gesture && a.points == b.points && a.open == b.open;
        }
    };
    std::string instrument, panel;
    std::vector<float> pixels;       // kInkCells x kInkCells values from 0 to 1, row by row
    bool writable = false;           // the pad takes ink now
    bool updating = false, missing = false, connected = false;   // the state of the shown result, as the pad words it
    std::map<std::string, Taken> taken;   // by page; the session makes it from the two fields below
    // From the pad to the session alone: the last input that the ink has, and the pages whose stroke is still open in it.
    std::uint64_t serial = 0;
    std::set<std::string> open;
};

// The inputs that the pad did not paint yet, in the order of the session.
using StrokeInputs = std::vector<StrokeInput>;

}  // namespace caliper_builder
