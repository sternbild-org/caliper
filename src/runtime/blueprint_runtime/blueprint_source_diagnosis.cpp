// The source checks identify empty, missing and nonfinite data without a draw.
#include "runtime/blueprint_runtime/blueprint_source_diagnosis.h"

#include "core/source_gate.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string_view>
#include <utility>

namespace caliper_host {
namespace blueprint = caliper_builder::blueprint;

namespace {

std::string unwrap_ui_source_slot(const std::string& entry) {
    if (entry.rfind("sources.", 0) == 0) {
        const std::size_t lp = entry.find('(');
        const std::size_t rp = entry.rfind(')');
        if (lp != std::string::npos && rp != std::string::npos && rp > lp + 1) {
            return entry.substr(lp + 1, rp - lp - 1);
        }
    }
    return entry;
}

// The evaluation source that `text` names. A name in prose can end with the period of its sentence, which is
// dropped, unless the blueprint has a source of that very name: a key may end with a dot.
std::string extract_eval_identifier(const std::string& text, const blueprint::Blueprint* bp = nullptr) {
    constexpr std::string_view kPrefix = caliper::kOnDemandCatalogPrefix;
    const std::size_t pos = text.find(kPrefix);
    if (pos == std::string::npos) return {};
    std::size_t end = pos + kPrefix.size();
    while (end < text.size()) {
        const unsigned char c = static_cast<unsigned char>(text[end]);
        if (std::isalnum(c) || c == '_' || c == '-' || c == '.' || c == ':') {
            ++end;
        } else {
            break;
        }
    }
    const std::size_t full = end;
    while (end > pos + kPrefix.size() && text[end - 1] == '.') --end;
    if (bp) {
        for (const auto& source : bp->sources) {
            if (!source.catalog || source.catalog->size() <= end - pos || source.catalog->size() > full - pos) continue;
            if (text.compare(pos, source.catalog->size(), *source.catalog) == 0) return *source.catalog;
        }
    }
    return text.substr(pos, end - pos);
}

bool is_string_column_type(const std::string& type) {
    std::string up;
    up.reserve(type.size());
    for (unsigned char c : type) up.push_back(static_cast<char>(std::toupper(c)));
    return up.find("CHAR") != std::string::npos || up.find("TEXT") != std::string::npos ||
           up.find("STRING") != std::string::npos || up.find("BLOB") != std::string::npos ||
           up.find("UUID") != std::string::npos || up.find("JSON") != std::string::npos;
}

bool is_nonfinite_token(const std::string& s) {
    return s == "nan" || s == "NaN" || s == "-nan" || s == "-NaN" || s == "inf" || s == "Inf" || s == "-inf" ||
           s == "-Inf" || s == "Infinity" || s == "-Infinity";
}

bool tensor_has_nonfinite(const caliper_builder::TensorData& t) {
    if (!t.valid()) return false;
    const std::size_t n = t.numel();
    for (std::size_t i = 0; i < n; ++i) {
        if (!std::isfinite(t.element(i))) return true;
    }
    return false;
}

bool cell_is_nonfinite(const nlohmann::json& cell, bool is_string_col) {
    if (cell.is_number()) return !std::isfinite(cell.get<double>());
    if (!is_string_col && cell.is_string()) return is_nonfinite_token(cell.get_ref<const std::string&>());
    return false;
}

}  // namespace

void push_unique_str(std::vector<std::string>& dst, std::string value) {
    if (value.empty()) return;
    if (std::find(dst.begin(), dst.end(), value) == dst.end()) dst.push_back(std::move(value));
}

std::string check_source_origin(const blueprint::Blueprint& bp, const std::string& source_id) {
    std::string cur = source_id;
    const std::size_t max_hops = bp.sources.size() + 1;
    for (std::size_t hop = 0; hop < max_hops; ++hop) {
        const blueprint::Source* src = bp.find_source(cur);
        if (!src) return {};
        if (src->catalog) return *src->catalog;
        if (!src->from) return {};
        cur = *src->from;
    }
    return {};
}

bool is_eval_origin(const std::string& origin) {
    return caliper::is_on_demand_catalog(origin);
}

std::string binding_root_source(const std::string& binding) {
    const std::size_t dot = binding.find('.');
    return dot == std::string::npos ? binding : binding.substr(0, dot);
}

std::string slot_origin(const blueprint::Blueprint& bp, const blueprint::Panel& panel, const std::string& slot_name) {
    const std::string unwrapped = unwrap_ui_source_slot(slot_name);
    const auto it = panel.bind.find(unwrapped);
    if (it == panel.bind.end() || it->second.bindings.empty()) return {};
    return check_source_origin(bp, binding_root_source(it->second.bindings.front()));
}

std::string eval_error_source(const blueprint::Blueprint& bp,
                              const blueprint::Panel& panel,
                              const caliper_builder::Error& err) {
    if (const std::string id = extract_eval_identifier(err.where, &bp); !id.empty()) return id;
    if (!err.where.empty()) {
        const std::string src_origin = check_source_origin(bp, err.where);
        if (is_eval_origin(src_origin)) return src_origin;
        const std::string bind_origin = slot_origin(bp, panel, err.where);
        if (is_eval_origin(bind_origin)) return bind_origin;
    }
    if (const std::string id = extract_eval_identifier(err.message, &bp); !id.empty()) return id;
    return {};
}

void scan_slot_data(const blueprint::Blueprint& bp,
                    const caliper_builder::SlotData& slot,
                    std::vector<std::string>& empty_sources,
                    std::vector<std::string>& nan_sources) {
    const std::string label = !slot.binding.empty() ? slot.binding : slot.slot;
    const std::string origin = check_source_origin(bp, slot.source);
    const bool eval_src = is_eval_origin(origin);

    if (slot.kind == caliper_builder::SlotData::Kind::tensor) {
        if (!slot.tensor.valid() || slot.tensor.numel() == 0) {
            push_unique_str(empty_sources, eval_src ? origin : label);
            return;
        }
        if (tensor_has_nonfinite(slot.tensor) || tensor_has_nonfinite(slot.steps)) {
            push_unique_str(nan_sources, label);
        }
        for (const auto& [gname, gt] : slot.geometry) {
            if (tensor_has_nonfinite(gt)) push_unique_str(nan_sources, label + "." + gname);
        }
        return;
    }

    if (!slot.values.is_array() || slot.values.empty()) {
        push_unique_str(empty_sources, eval_src ? origin : label);
        return;
    }

    if (slot.kind == caliper_builder::SlotData::Kind::column) {
        const bool str_col = !slot.columns.empty() && is_string_column_type(slot.columns.front().type);
        for (const auto& cell : slot.values) {
            if (cell_is_nonfinite(cell, str_col)) {
                push_unique_str(nan_sources, label);
                break;
            }
        }
        return;
    }

    // Kind::table: array of row arrays.
    std::vector<bool> str_cols;
    str_cols.reserve(slot.columns.size());
    for (const auto& col : slot.columns) str_cols.push_back(is_string_column_type(col.type));
    bool found_nan = false;
    for (const auto& row : slot.values) {
        if (!row.is_array()) continue;
        for (std::size_t c = 0; c < row.size(); ++c) {
            const bool str_col = c < str_cols.size() ? str_cols[c] : false;
            if (cell_is_nonfinite(row[c], str_col)) {
                const std::string col_label = c < slot.columns.size() ? (label + "." + slot.columns[c].name) : label;
                push_unique_str(nan_sources, col_label);
                found_nan = true;
                break;
            }
        }
        if (found_nan) break;
    }
}

}  // namespace caliper_host
