// Only finite numbers and ordered ranges can reach the panel edit.
#include "app/builder/builder_option_value.h"

#include "core/blueprint/format.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace caliper_host::builder_option {

namespace blueprint = caliper_builder::blueprint;
using blueprint::Primitive;
using nlohmann::json;

namespace {

bool parse_number(const std::string& s, double* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (!end || *end != '\0' || !std::isfinite(v)) return false;
    *out = v;
    return true;
}

}  // namespace

bool Columns::visible(const std::string& name) const {
    return shown.empty() || std::find(shown.begin(), shown.end(), name) != shown.end();
}

std::optional<json> Columns::toggle(const std::string& name, bool on) const {
    std::vector<std::string> next;
    for (const auto& c : all) {
        if (c == name ? !on : visible(c)) next.push_back(c);
    }
    if (next.size() == all.size()) return json(nullptr);
    if (next.empty()) return std::nullopt;
    return json(next);
}

std::string fmt_number(double v) {
    char buf[64];
    if (std::fabs(v - std::round(v)) < 1e-12 && std::fabs(v) < 1e15) std::snprintf(buf, sizeof buf, "%.0f", v);
    else std::snprintf(buf, sizeof buf, "%.6g", v);
    return buf;
}

bool parse_int(const std::string& s, int64_t* out) {
    double v = 0;
    if (!parse_number(s, &v) || std::fabs(v - std::round(v)) > 1e-9) return false;
    *out = (int64_t)std::llround(v);
    return true;
}

json value(const blueprint::Panel& p, const std::string& oname) {
    const json all = blueprint::to_json(p).value("options", json::object());
    return all.contains(oname) ? all[oname] : json(nullptr);
}

Range range(const blueprint::Panel& p, const std::string& oname, const PreparedPanel* prepared, const json& current) {
    // The data's extent as the placeholder of each end.
    double lo = 0.0, hi = 1.0;
    bool data_known = false;
    if (prepared && prepared->state.ready()) {
        if (p.primitive == Primitive::heatmap || p.primitive == Primitive::image) {
            lo = prepared->grid.vmin;
            hi = prepared->grid.vmax;
            data_known = true;
        } else if (p.primitive == Primitive::histogram) {
            lo = prepared->histogram.lo;
            hi = prepared->histogram.hi;
            data_known = true;
        } else if (p.primitive == Primitive::series) {
            bool any = false;
            for (const auto& line : prepared->series.lines) {
                const auto& vals = oname == "x_range" ? line.x : line.y;
                for (double x : vals) {
                    if (!any) lo = hi = x, any = true;
                    lo = std::min(lo, x);
                    hi = std::max(hi, x);
                }
            }
            data_known = any;
        }
    }
    const bool set = current.is_array() && current.size() == 2;
    const double a = set ? current[0].get<double>() : lo, b = set ? current[1].get<double>() : hi;
    return {lo, hi, data_known, set, a, b};
}

std::optional<json> minimum(const std::string& text, bool set, double high) {
    if (text.empty() && set) return json(nullptr);
    double low = 0;
    if (parse_number(text, &low) && low < high) return json::array({low, high});
    return std::nullopt;
}

std::optional<json> maximum(const std::string& text, bool set, double low) {
    if (text.empty() && set) return json(nullptr);
    double high = 0;
    if (parse_number(text, &high) && low < high) return json::array({low, high});
    return std::nullopt;
}

std::optional<json> bins(const std::string& text) {
    if (text.empty()) return json(nullptr);
    int64_t n = 0;
    if (parse_int(text, &n) && n >= 1 && n <= 65536) return json(n);
    return std::nullopt;
}

Columns columns(const blueprint::Panel& p, const std::map<std::string, PaneShape>& shapes, const json& current) {
    // One row per column of the bound table, on when shown.
    std::vector<std::string> all;
    const auto rb = p.bind.find("rows");
    if (rb != p.bind.end() && !rb->second.bindings.empty()) {
        const auto sh = shapes.find(rb->second.bindings.front());
        if (sh != shapes.end())
            for (const auto& c : sh->second.columns) all.push_back(c.name);
    }
    std::vector<std::string> shown;
    if (current.is_array())
        for (const auto& c : current) shown.push_back(c.get<std::string>());
    return {std::move(all), std::move(shown)};
}

}  // namespace caliper_host::builder_option
