// Panel events report frame thread input to the host in source coordinates.
// The panel keeps the selection. Without a sink, it sends no event.
#pragma once

#include "compute/live/live_source.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace caliper_live_views {

constexpr double kHoverMs = 1000.0 / 30.0;       // at most 30 hovers a second reach the sink

// What a person did in a view, for the host's event sink (set_event_sink):
// `type` is "select", "pick" or "hover" and `detail` a JSON object in source
// indices, exactly as wire protocol v3 ("Events") and the browser element's
// own views report it. A select with detail "{}" clears the selection.
struct LiveEvent {
    std::string view;
    const char* type = "select";
    std::string detail;
};
using EventSink = std::function<void(const LiveEvent&)>;

// The frame thread tracks one item per panel. A scene report also identifies
// the entity, primitive and part, so its key can differ from the item.
class PanelEvents {
public:
    int64_t hover_item() const { return hover_item_; }
    void set_hover_item(int64_t item) { hover_item_ = item; }
    void leave() { hover_sent_ = -1; }
    void emit_hover(const EventSink& sink, const std::string& view, int64_t key,
                    const std::function<std::string()>& detail);

private:
    int64_t hover_item_ = -1;   // -1 when the pointer is outside the data
    int64_t hover_sent_ = -2;   // last key, including reports that the rate limit drops
    double last_hover_ms_ = -1e9;
};

// A detail object, written in the order the browser views write theirs.
class Detail {
public:
    Detail& num(const char* k, double v);
    Detail& integer(const char* k, int64_t v);
    Detail& pair(const char* k, double a, double b);
    Detail& ipair(const char* k, int64_t a, int64_t b);
    Detail& ints(const char* k, const std::vector<int64_t>& v);
    Detail& flag(const char* k, bool v);
    Detail& text(const char* k, const char* v);   // a plain name: no characters to escape
    std::string str() const;

private:
    void key(const char* k);
    std::string s_ = "{";
};

void emit(const EventSink& sink, const std::string& view, const char* type, std::string detail);
double hover_time_ms();

// Map a payload index or half-open range to the source. A missing axis leaves it unchanged.
int64_t source_index(const caliper_live::PayloadAxis* ax, int64_t i);
void source_range(const caliper_live::PayloadAxis* ax, int64_t i0, int64_t i1, int64_t* a, int64_t* b);

}  // namespace caliper_live_views
