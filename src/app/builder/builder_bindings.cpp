// A simulated patch supplies the refusal message for each choice.
#include "app/builder/builder_bindings.h"

namespace caliper_host {

namespace blueprint = caliper_builder::blueprint;
using blueprint::Primitive;
using builder_plan::invocation;
using nlohmann::json;

namespace {

bool slot_takes_list(Primitive p, const std::string& slot) {
    for (const auto& s : pane_slots(p))
        if (slot == s.name) return s.list;
    return false;
}

}  // namespace

std::vector<PaneBindingRow> BuilderBindings::rows(const blueprint::Panel* p) {
    std::vector<PaneBindingRow> rows;
    if (!p) return rows;
    for (const auto& slot : pane_slots(p->primitive)) {
        const auto it = p->bind.find(slot.name);
        const std::vector<std::string> bound = it == p->bind.end() ? std::vector<std::string>{} : it->second.bindings;
        if (slot.list) {
            for (size_t i = 0; i < bound.size(); ++i) rows.push_back({slot.name, i, slot.required, true, false, bound[i]});
            if (bound.size() < 16) rows.push_back({slot.name, bound.size(), slot.required && bound.empty(), true, true, ""});
        } else {
            rows.push_back({slot.name, 0, slot.required, false, false, bound.empty() ? std::string() : bound.front()});
        }
    }
    return rows;
}

json BuilderBindings::value(const blueprint::Panel& panel, const std::string& slot, size_t index,
                            const std::string& binding) {
    const bool list = slot_takes_list(panel.primitive, slot);
    const auto it = panel.bind.find(slot);
    std::vector<std::string> bound = it == panel.bind.end() ? std::vector<std::string>{} : it->second.bindings;
    json value;
    if (!list) {
        value = binding.empty() ? json(nullptr) : json(binding);
    } else {
        if (binding.empty()) {
            if (index < bound.size()) bound.erase(bound.begin() + (std::ptrdiff_t)index);
        } else if (index < bound.size()) {
            bound[index] = binding;
        } else {
            bound.push_back(binding);
        }
        const bool was_list = it != panel.bind.end() && it->second.list;
        value = bound.empty() ? json(nullptr) : bound.size() == 1 && !was_list ? json(bound.front()) : json(bound);
    }
    return value;
}

const std::vector<PaneBindingChoice>& BuilderBindings::choices(
    const std::string& focus, const std::string& slot, size_t index, const blueprint::Panel* p,
    const blueprint::Blueprint* open, const std::map<std::string, PaneShape>& shapes, const BuilderPort& port) {
    const std::string k = focus + "|" + slot + "|" + std::to_string(index);
    auto it = choices_.find(k);
    if (it != choices_.end()) return it->second;
    std::vector<PaneBindingChoice> out;
    if (p && open) {
        const bool list = slot_takes_list(p->primitive, slot);
        const auto bound_it = p->bind.find(slot);
        std::vector<std::string> bound = bound_it == p->bind.end() ? std::vector<std::string>{} : bound_it->second.bindings;
        const bool was_list = bound_it != p->bind.end() && bound_it->second.list;
        auto value_for = [&](const std::string& binding) -> json {
            if (!list) return binding.empty() ? json(nullptr) : json(binding);
            std::vector<std::string> next = bound;
            if (binding.empty()) {
                if (index < next.size()) next.erase(next.begin() + (std::ptrdiff_t)index);
            } else if (index < next.size()) {
                next[index] = binding;
            } else {
                next.push_back(binding);
            }
            if (next.empty()) return json(nullptr);
            if (next.size() == 1 && !was_list) return json(next.front());
            return json(next);
        };
        auto check = [&](PaneBindingChoice c) {
            auto patch = invocation("panel.patch", {{"id", p->id}, {"patch", {{"bind", {{slot, value_for(c.binding)}}}}}});
            PanePlan plan = builder_plan::simulate({std::move(patch)}, open, port);
            c.fits = !plan.refusal;
            c.message = plan.refusal.message;
            out.push_back(std::move(c));
        };
        for (const auto& src : open->sources) {
            const auto sh = shapes.find(src.id);
            const bool tabular = sh != shapes.end() && sh->second.tabular;
            check({src.id, src.id, "", false, ""});
            if (tabular)
                for (const auto& c : sh->second.columns) check({src.id + "." + c.name, src.id, c.name, false, ""});
        }
        // Unbinding, for a row that holds a binding.
        if (index < bound.size()) check({"", "", "", false, ""});
    }
    return choices_.emplace(k, std::move(out)).first->second;
}

}  // namespace caliper_host
