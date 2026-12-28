// The browser and native panels use the same event keys and number format.
#include "runtime/live/live_panel_events.h"

#include "compute/live/live_clock.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace caliper_live_views {
namespace {

// The shortest decimal text that reads back as the same double (as
// JavaScript prints numbers), or null for a non-finite one.
std::string json_number(double v) {
    if (!std::isfinite(v)) return "null";
    char buf[40];
    for (int p = 1; p <= 17; ++p) {
        std::snprintf(buf, sizeof buf, "%.*g", p, v);
        if (std::strtod(buf, nullptr) == v) break;
    }
    return buf;
}

}  // namespace

// A change of key can send one report. Drop changes within the interval.
// A negative key means that the pointer left the item.
void PanelEvents::emit_hover(const EventSink& sink, const std::string& view, int64_t key,
                             const std::function<std::string()>& detail) {
    if (key == hover_sent_) return;
    hover_sent_ = key;
    if (key < 0 || !sink) return;
    const double t = hover_time_ms();
    if (t - last_hover_ms_ < kHoverMs) return;
    last_hover_ms_ = t;
    emit(sink, view, "hover", detail());
}

Detail& Detail::num(const char* k, double v) {
    key(k);
    s_ += json_number(v);
    return *this;
}

Detail& Detail::integer(const char* k, int64_t v) {
    key(k);
    s_ += std::to_string(v);
    return *this;
}

Detail& Detail::pair(const char* k, double a, double b) {
    key(k);
    s_ += "[" + json_number(a) + "," + json_number(b) + "]";
    return *this;
}

Detail& Detail::ipair(const char* k, int64_t a, int64_t b) {
    key(k);
    s_ += "[" + std::to_string(a) + "," + std::to_string(b) + "]";
    return *this;
}

Detail& Detail::ints(const char* k, const std::vector<int64_t>& v) {
    key(k);
    s_ += "[";
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) s_ += ",";
        s_ += std::to_string(v[i]);
    }
    s_ += "]";
    return *this;
}

Detail& Detail::flag(const char* k, bool v) {
    key(k);
    s_ += v ? "true" : "false";
    return *this;
}

Detail& Detail::text(const char* k, const char* v) {
    key(k);
    s_ += "\"";
    s_ += v;
    s_ += "\"";
    return *this;
}

std::string Detail::str() const {
    return s_ + "}";
}

void Detail::key(const char* k) {
    if (s_.size() > 1) s_ += ",";
    s_ += "\"";
    s_ += k;
    s_ += "\":";
}

void emit(const EventSink& sink, const std::string& view, const char* type, std::string detail) {
    if (!sink) return;
    LiveEvent e;
    e.view = view;
    e.type = type;
    e.detail = std::move(detail);
    sink(e);
}

double hover_time_ms() {
    return (double)caliper_live::now_ns() * 1e-6;
}

// Payload index -> source index (wire protocol v3, Payload axes): the first
// source position a payload index stands for, and the half-open source range
// of payload indices [i0, i1).
int64_t source_index(const caliper_live::PayloadAxis* ax, int64_t i) {
    if (!ax || ax->size <= 0) return i;
    return ax->start + (i * ax->count) / ax->size * ax->step;
}
void source_range(const caliper_live::PayloadAxis* ax, int64_t i0, int64_t i1, int64_t* a, int64_t* b) {
    if (!ax || ax->size <= 0) { *a = i0; *b = i1; return; }
    const int64_t p0 = (i0 * ax->count) / ax->size;
    const int64_t p1 = (i1 * ax->count + ax->size - 1) / ax->size;
    *a = ax->start + p0 * ax->step;
    *b = ax->start + (p1 - 1) * ax->step + 1;
}

}  // namespace caliper_live_views
