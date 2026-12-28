// Pick values identify the selected or hovered items and preserve their keys in JSON.
// Callers on any thread own the values. Invalid keys become empty. The VM queues writes separately.
#pragma once

#include "runtime/interface_engine/pick_mask.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_ui {

struct UiPickKey {
    enum class Kind : std::uint8_t { None, Int, Number, String };
    Kind kind = Kind::None;
    std::int64_t int_value = 0;
    double num_value = 0.0;
    std::string str_value;

    bool empty() const { return kind == Kind::None; }
    bool is_int() const { return kind == Kind::Int; }
    bool is_number() const { return kind == Kind::Int || kind == Kind::Number; }
    bool is_string() const { return kind == Kind::String; }

    static UiPickKey from_int(std::int64_t v) {
        UiPickKey k;
        k.kind = Kind::Int;
        k.int_value = v;
        k.num_value = static_cast<double>(v);
        return k;
    }
    static UiPickKey from_double(double v);
    static UiPickKey from_string(std::string s) {
        UiPickKey k;
        k.kind = Kind::String;
        k.str_value = std::move(s);
        return k;
    }
    static UiPickKey from_json(const nlohmann::json& j);
    nlohmann::json to_json() const;
    std::optional<std::int64_t> as_int() const {
        if (kind == Kind::Int)
            return int_value;
        return std::nullopt;
    }

    bool operator==(const UiPickKey& o) const;
    bool operator!=(const UiPickKey& o) const { return !(*this == o); }
    bool operator<(const UiPickKey& o) const;
};

struct UiPickData {
    std::optional<UiPickKey> key;
    std::vector<UiPickKey> keys;
    std::optional<std::string> panel;
    std::uint64_t version = 0;
    std::optional<std::string> entity;
    std::optional<std::string> space;
    std::optional<std::int64_t> index;
    std::optional<std::int64_t> row_id;
    std::optional<std::int64_t> row;
    std::optional<std::int64_t> column;
    std::optional<double> x;
    std::optional<double> y;
    std::optional<double> z;
    std::optional<double> value;
    std::optional<std::int64_t> step;
    std::optional<std::string> annotation;
    std::optional<std::string> program;
    std::optional<std::int64_t> item;
    std::map<std::string, double> fields;
    bool gpu_origin = false;  // Metadata from an ID readback cannot replace the newer GPU mask.
};

struct UiKeySpaceSnapshot {
    std::optional<UiPickData> hovered;
    std::optional<UiPickData> selection;
    std::uint64_t version = 0;
    std::uint64_t hover_seq = 0;
    std::uint64_t selection_seq = 0;
    // The frame and the pick store share the immutable mask until the last reader releases it.
    std::shared_ptr<const caliper_pick::MaskSnapshot> mask;
    bool hover_gpu = false, selection_gpu = false;

    bool is_key_hovered(const UiPickKey& k) const;
    bool is_key_selected(const UiPickKey& k) const;
    bool mask_selection_differs(const UiPickData& pick) const;
    bool mask_hover_differs(const UiPickData& pick) const;
};

// Normalization keeps the first occurrence of each key and supplies the missing space.
void normalize_ui_pick_data(UiPickData& pick, std::string_view fallback_space = "default");
nlohmann::json ui_pick_data_to_json(const UiPickData& pick);
UiPickData ui_pick_data_from_json(const nlohmann::json& obj);

}  // namespace caliper_ui
