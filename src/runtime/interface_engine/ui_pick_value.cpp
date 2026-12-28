// The key kind distinguishes an item number from a text label with the same digits.
#include "runtime/interface_engine/ui_pick_value.h"

#include "runtime/interface_engine/pick_mask.h"
#include "runtime/interface_engine/ui_limits.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_ui {

UiPickKey UiPickKey::from_double(double v) {
    if (!std::isfinite(v))
        return UiPickKey{};
    if (std::floor(v) == v && std::fabs(v) <= limits::kMaxSafeInt)
        return from_int(static_cast<std::int64_t>(v));
    UiPickKey k;
    k.kind = Kind::Number;
    k.num_value = v;
    return k;
}

UiPickKey UiPickKey::from_json(const nlohmann::json& j) {
    if (j.is_number_integer())
        return from_int(j.get<std::int64_t>());
    if (j.is_number_unsigned()) {
        const std::uint64_t u = j.get<std::uint64_t>();
        if (u <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
            return from_int(static_cast<std::int64_t>(u));
        return from_double(static_cast<double>(u));
    }
    if (j.is_number_float())
        return from_double(j.get<double>());
    if (j.is_string()) {
        const std::string& s = j.get_ref<const std::string&>();
        if (!s.empty())
            return from_string(s);
    }
    return UiPickKey{};
}

nlohmann::json UiPickKey::to_json() const {
    switch (kind) {
        case Kind::Int: return int_value;
        case Kind::Number: return num_value;
        case Kind::String: return str_value;
        case Kind::None:
        default:
            return nullptr;
    }
}

bool UiPickKey::operator==(const UiPickKey& o) const {
    if (kind != o.kind)
        return false;
    switch (kind) {
        case Kind::None: return true;
        case Kind::Int: return int_value == o.int_value;
        case Kind::Number: return num_value == o.num_value;
        case Kind::String: return str_value == o.str_value;
    }
    return false;
}

bool UiPickKey::operator<(const UiPickKey& o) const {
    if (kind != o.kind)
        return static_cast<int>(kind) < static_cast<int>(o.kind);
    switch (kind) {
        case Kind::None: return false;
        case Kind::Int: return int_value < o.int_value;
        case Kind::Number: return num_value < o.num_value;
        case Kind::String: return str_value < o.str_value;
    }
    return false;
}

bool UiKeySpaceSnapshot::is_key_hovered(const UiPickKey& k) const {
    if (mask && mask->version)
        if (auto value = k.as_int(); value && *value >= 0 && *value < caliper_pick::kMaskKeysMax)
            return mask->hovered == std::uint32_t(*value);
    if (k.empty() || !hovered.has_value())
        return false;
    if (hovered->key.has_value() && *hovered->key == k)
        return true;
    for (const UiPickKey& hk : hovered->keys) {
        if (hk == k)
            return true;
    }
    if (hovered->index.has_value() && k.is_int() && *hovered->index == k.int_value)
        return true;
    return false;
}

bool UiKeySpaceSnapshot::is_key_selected(const UiPickKey& k) const {
    if (mask && mask->version)
        if (auto value = k.as_int(); value && *value >= 0 && *value < caliper_pick::kMaskKeysMax)
            return mask->selected(std::uint32_t(*value));
    if (k.empty() || !selection.has_value())
        return false;
    if (selection->key.has_value() && *selection->key == k)
        return true;
    for (const UiPickKey& sk : selection->keys) {
        if (sk == k)
            return true;
    }
    if (selection->index.has_value() && k.is_int() && *selection->index == k.int_value)
        return true;
    return false;
}

bool UiKeySpaceSnapshot::mask_hover_differs(const UiPickData& pick) const {
    const auto value = pick.key ? pick.key->as_int() : pick.index;
    return mask && mask->version && value && *value >= 0 && *value < caliper_pick::kMaskKeysMax &&
           mask->hovered != std::uint32_t(*value);
}

bool UiKeySpaceSnapshot::mask_selection_differs(const UiPickData& pick) const {
    if (!mask || !mask->version) return false;
    std::vector<UiPickKey> keys = pick.keys;
    if (pick.key && std::find(keys.begin(), keys.end(), *pick.key) == keys.end()) keys.push_back(*pick.key);
    for (const auto& key : keys) {
        const auto value = key.as_int();
        if (!value || *value < 0 || *value >= caliper_pick::kMaskKeysMax) return false;
    }
    if (mask->count != keys.size()) return true;
    for (const auto& key : keys)
        if (!mask->selected(std::uint32_t(*key.as_int()))) return true;
    return false;
}

void normalize_ui_pick_data(UiPickData& pick, std::string_view fallback_space) {
    // Deduplicate keys preserving order.
    if (!pick.keys.empty()) {
        std::vector<UiPickKey> unique;
        unique.reserve(pick.keys.size());
        for (const UiPickKey& k : pick.keys) {
            if (k.empty())
                continue;
            if (std::find(unique.begin(), unique.end(), k) == unique.end())
                unique.push_back(k);
        }
        pick.keys = std::move(unique);
    }
    if (!pick.key.has_value() || pick.key->empty()) {
        if (!pick.keys.empty())
            pick.key = pick.keys.front();
        else if (pick.index.has_value())
            pick.key = UiPickKey::from_int(*pick.index);
        else if (pick.row.has_value())
            pick.key = UiPickKey::from_int(*pick.row);
        else if (pick.item.has_value())
            pick.key = UiPickKey::from_int(*pick.item);
    }
    if (pick.key.has_value() && pick.key->is_int() && !pick.index.has_value())
        pick.index = pick.key->int_value;
    if ((!pick.space.has_value() || pick.space->empty()) && !fallback_space.empty())
        pick.space = std::string(fallback_space);
}

nlohmann::json ui_pick_data_to_json(const UiPickData& pick) {
    nlohmann::json obj = nlohmann::json::object();
    if (pick.key.has_value() && !pick.key->empty())
        obj["key"] = pick.key->to_json();
    else if (pick.index.has_value())
        obj["key"] = *pick.index;
    if (!pick.keys.empty()) {
        nlohmann::json arr = nlohmann::json::array();
        for (const UiPickKey& k : pick.keys) {
            if (!k.empty())
                arr.push_back(k.to_json());
        }
        if (!arr.empty())
            obj["keys"] = std::move(arr);
    }
    if (pick.panel.has_value() && !pick.panel->empty())
        obj["panel"] = *pick.panel;
    obj["version"] = pick.version;
    if (pick.entity.has_value())
        obj["entity"] = *pick.entity;
    if (pick.space.has_value() && !pick.space->empty())
        obj["space"] = *pick.space;
    if (pick.index.has_value())
        obj["index"] = *pick.index;
    if (pick.row_id.has_value())
        obj["row_id"] = *pick.row_id;
    if (pick.row.has_value())
        obj["row"] = *pick.row;
    if (pick.column.has_value())
        obj["column"] = *pick.column;
    if (pick.x.has_value() && std::isfinite(*pick.x))
        obj["x"] = *pick.x;
    if (pick.y.has_value() && std::isfinite(*pick.y))
        obj["y"] = *pick.y;
    if (pick.z.has_value() && std::isfinite(*pick.z))
        obj["z"] = *pick.z;
    if (pick.value.has_value() && std::isfinite(*pick.value))
        obj["value"] = *pick.value;
    if (pick.step.has_value())
        obj["step"] = *pick.step;
    if (pick.annotation.has_value())
        obj["annotation"] = *pick.annotation;
    if (pick.program.has_value())
        obj["program"] = *pick.program;
    if (pick.item.has_value())
        obj["item"] = *pick.item;
    if (!pick.fields.empty()) {
        nlohmann::json f = nlohmann::json::object();
        for (const auto& kv : pick.fields) {
            if (std::isfinite(kv.second))
                f[kv.first] = kv.second;
        }
        if (!f.empty())
            obj["fields"] = std::move(f);
    }
    return obj;
}

UiPickData ui_pick_data_from_json(const nlohmann::json& obj) {
    UiPickData out;
    if (!obj.is_object())
        return out;
    auto read_str = [&](const char* k, std::optional<std::string>& dst) {
        if (const auto it = obj.find(k); it != obj.end() && it->is_string())
            dst = it->get<std::string>();
    };
    auto read_i64 = [&](const char* k, std::optional<std::int64_t>& dst) {
        if (const auto it = obj.find(k); it != obj.end() && it->is_number()) {
            if (it->is_number_integer()) {
                dst = it->get<std::int64_t>();
            } else if (it->is_number_unsigned()) {
                const std::uint64_t u = it->get<std::uint64_t>();
                if (u <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
                    dst = static_cast<std::int64_t>(u);
            } else {
                const double d = it->get<double>();
                if (std::isfinite(d) && std::floor(d) == d && std::fabs(d) <= limits::kMaxSafeInt)
                    dst = static_cast<std::int64_t>(d);
            }
        }
    };
    auto read_f64 = [&](const char* k, std::optional<double>& dst) {
        if (const auto it = obj.find(k); it != obj.end() && it->is_number()) {
            const double d = it->get<double>();
            if (std::isfinite(d))
                dst = d;
        }
    };

    if (const auto it = obj.find("key"); it != obj.end() && !it->is_null()) {
        UiPickKey pk = UiPickKey::from_json(*it);
        if (!pk.empty())
            out.key = std::move(pk);
    }
    if (const auto it = obj.find("keys"); it != obj.end() && it->is_array()) {
        for (const auto& el : *it) {
            UiPickKey pk = UiPickKey::from_json(el);
            if (!pk.empty())
                out.keys.push_back(std::move(pk));
        }
    }
    read_str("panel", out.panel);
    if (const auto it = obj.find("version"); it != obj.end() && it->is_number()) {
        if (it->is_number_unsigned()) {
            out.version = it->get<std::uint64_t>();
        } else if (it->is_number_integer()) {
            const std::int64_t v = it->get<std::int64_t>();
            if (v >= 0)
                out.version = static_cast<std::uint64_t>(v);
        } else {
            const double d = it->get<double>();
            if (std::isfinite(d) && d >= 0.0)
                out.version = static_cast<std::uint64_t>(d);
        }
    }
    read_str("entity", out.entity);
    read_str("space", out.space);
    read_i64("index", out.index);
    read_i64("row_id", out.row_id);
    read_i64("row", out.row);
    read_i64("column", out.column);
    read_f64("x", out.x);
    read_f64("y", out.y);
    read_f64("z", out.z);
    read_f64("value", out.value);
    read_i64("step", out.step);
    read_str("annotation", out.annotation);
    read_str("program", out.program);
    read_i64("item", out.item);
    if (const auto it = obj.find("fields"); it != obj.end() && it->is_object()) {
        for (const auto& [fk, fv] : it->items()) {
            if (fv.is_number()) {
                const double d = fv.get<double>();
                if (std::isfinite(d))
                    out.fields[fk] = d;
            }
        }
    }
    return out;
}

}  // namespace caliper_ui
