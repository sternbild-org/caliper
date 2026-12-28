// The frame owns the borrowed data. Luau receives read-only tables for the draw.
#include "runtime/interface_engine/ui_sources_library.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_luau_value.h"
#include "runtime/interface_engine/ui_raw_source.h"
#include "runtime/interface_engine/ui_vm_internal.h"

#include "lualib.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

namespace caliper_ui {
namespace {

int l_sources_series(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    std::size_t len = 0;
    const char* slot = luaL_checklstring(state, 1, &len);
    const std::string slot_name(slot, len);
    self->active_backend->area_link_read(UiLinkReadKind::source, slot_name);
    if (self->active_input->source_read) self->active_input->source_read(slot_name);
    const auto it = self->active_input->series.find(slot_name);
    if (it == self->active_input->series.end()) {
        self->record_missing_source(slot_name, "sources.series(" + slot_name + ")");
        lua_pushnil(state);
        return 1;
    }
    const UiSeriesData& series = it->second;
    const std::size_t nx = series.x.size();
    const std::size_t ny = series.y.size();
    if (std::min(nx, ny) == 0)
        self->record_empty_source("sources.series(" + slot_name + ")");

    self->reclaim_if_pressured(state, (nx + ny) * 32 + 256);

    bool found_nan = false;
    lua_createtable(state, 0, 2);

    lua_createtable(state, static_cast<int>(nx), 0);
    for (std::size_t i = 0; i < nx; ++i) {
        if (!std::isfinite(series.x[i]))
            found_nan = true;
        lua_pushnumber(state, series.x[i]);
        lua_rawseti(state, -2, static_cast<int>(i) + 1);
    }
    lua_setreadonly(state, -1, 1);
    lua_setfield(state, -2, "x");

    lua_createtable(state, static_cast<int>(ny), 0);
    for (std::size_t i = 0; i < ny; ++i) {
        if (!std::isfinite(series.y[i]))
            found_nan = true;
        lua_pushnumber(state, series.y[i]);
        lua_rawseti(state, -2, static_cast<int>(i) + 1);
    }
    lua_setreadonly(state, -1, 1);
    lua_setfield(state, -2, "y");

    if (found_nan)
        self->record_nan_source("sources.series(" + slot_name + ")");

    lua_setreadonly(state, -1, 1);
    return 1;
}

int l_sources_series_bounds(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    const std::string slot = luaL_checkstring(state, 1);
    self->active_backend->area_link_read(UiLinkReadKind::source, slot);
    const auto it = self->active_input->series.find(slot);
    if (it == self->active_input->series.end()) {
        self->record_missing_source(slot, "sources.series_bounds(" + slot + ")");
        lua_pushnil(state);
        return 1;
    }
    lua_createtable(state, 0, 5);
    const auto& series = it->second;
    const auto count = std::min(series.x.size(), series.y.size());
    lua_pushnumber(state, static_cast<double>(count));
    lua_setfield(state, -2, "count");
    auto bounds = [&](const std::vector<double>& values, bool log, const char* lo_key, const char* hi_key) {
        double lo = std::numeric_limits<double>::infinity();
        double hi = -lo;
        for (std::size_t i = 0; i < count; ++i) {
            const double v = values[i];
            if (!std::isfinite(v) || (log && v <= 0)) continue;
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        if (hi >= lo) {
            lua_pushnumber(state, lo); lua_setfield(state, -2, lo_key);
            lua_pushnumber(state, hi); lua_setfield(state, -2, hi_key);
        }
    };
    bounds(series.x, lua_toboolean(state, 2), "x_min", "x_max");
    bounds(series.y, lua_toboolean(state, 3), "y_min", "y_max");
    return 1;
}

int l_sources_series_nearest(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    const std::string slot = luaL_checkstring(state, 1);
    const double target = luaL_checknumber(state, 2);
    self->active_backend->area_link_read(UiLinkReadKind::source, slot);
    const auto it = self->active_input->series.find(slot);
    if (it == self->active_input->series.end()) {
        self->record_missing_source(slot, "sources.series_nearest(" + slot + ")");
        lua_pushnil(state); lua_pushnil(state);
        return 2;
    }
    const auto& series = it->second;
    const auto count = std::min(series.x.size(), series.y.size());
    std::size_t best = count;
    double distance = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < count; ++i) {
        const double d = std::abs(series.x[i] - target);
        if (std::isfinite(d) && std::isfinite(series.y[i]) &&
            (d < distance || (d == distance && best < count && series.x[i] > series.x[best]))) {
            best = i;
            distance = d;
        }
    }
    if (best == count) { lua_pushnil(state); lua_pushnil(state); }
    else { lua_pushnumber(state, series.x[best]); lua_pushnumber(state, series.y[best]); }
    return 2;
}

int l_sources_tensor_step(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    const std::string_view slot = luaL_checkstring(state, 1);
    for (const auto& source : self->active_input->bound_sources) {
        if (source.slot == slot && source.step && source.state == caliper::SourceState::ready) {
            lua_pushnumber(state, static_cast<double>(*source.step));
            return 1;
        }
    }
    lua_pushnil(state);
    return 1;
}

int l_sources_tensor_generation(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    const auto it = self->active_input->tensors.find(luaL_checkstring(state, 1));
    if (it == self->active_input->tensors.end()) lua_pushnil(state);
    else lua_pushnumber(state, static_cast<double>(it->second.generation));
    return 1;
}

int l_sources_evaluation_id(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    const std::string_view slot = luaL_checkstring(state, 1);
    for (const auto& source : self->active_input->bound_sources) {
        if (source.slot == slot && source.state == caliper::SourceState::ready && !source.evaluation_id.empty()) {
            lua_pushlstring(state, source.evaluation_id.data(), source.evaluation_id.size());
            if (source.parent_evaluation.empty()) lua_pushnil(state);
            else lua_pushlstring(state, source.parent_evaluation.data(), source.parent_evaluation.size());
            return 2;
        }
    }
    lua_pushnil(state);
    return 1;
}

int l_sources_tensor(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    std::size_t len = 0;
    const char* slot = luaL_checklstring(state, 1, &len);
    const std::string slot_name(slot, len);
    self->active_backend->area_link_read(UiLinkReadKind::source, slot_name);
    if (self->active_input->source_read) self->active_input->source_read(slot_name);
    const auto it = self->active_input->tensors.find(slot_name);
    UiTensorData fallback_tensor;
    const UiTensorData* entry_ptr = nullptr;
    UiRawSource raw;
    if (it != self->active_input->tensors.end()) {
        entry_ptr = &it->second;
    } else if (resolve_ui_raw_source(*self->active_input, slot_name, &raw) &&
               raw.data != nullptr && !raw.shape.empty()) {
        fallback_tensor.shape = raw.shape;
        switch (raw.dtype) {
            case UiRawDType::u8: fallback_tensor.dtype = "u8"; break;
            case UiRawDType::i8: fallback_tensor.dtype = "i8"; break;
            case UiRawDType::u16: fallback_tensor.dtype = "u16"; break;
            case UiRawDType::i16: fallback_tensor.dtype = "i16"; break;
            case UiRawDType::u32: fallback_tensor.dtype = "u32"; break;
            case UiRawDType::i32: fallback_tensor.dtype = "i32"; break;
            case UiRawDType::u64: fallback_tensor.dtype = "u64"; break;
            case UiRawDType::i64: fallback_tensor.dtype = "i64"; break;
            case UiRawDType::f16: fallback_tensor.dtype = "f16"; break;
            case UiRawDType::f32: fallback_tensor.dtype = "f32"; break;
            case UiRawDType::f64: fallback_tensor.dtype = "f64"; break;
            case UiRawDType::boolean: fallback_tensor.dtype = "bool"; break;
        }
        std::uint64_t total = 1;
        bool valid_total = true;
        for (std::int64_t d : raw.shape) {
            if (d < 0) {
                valid_total = false;
                break;
            }
            const std::uint64_t du = static_cast<std::uint64_t>(d);
            if (du > 0 && total > (std::numeric_limits<std::uint64_t>::max() / du)) {
                total = std::numeric_limits<std::uint64_t>::max();
                break;
            }
            total *= du;
        }
        if (valid_total) {
            const std::size_t esz = ui_raw_dtype_size(raw.dtype);
            const std::uint64_t max_by_bytes = esz > 0 ? static_cast<std::uint64_t>(raw.byte_len / esz) : 0;
            const std::uint64_t avail = std::min(total, max_by_bytes);
            const std::size_t take = static_cast<std::size_t>(avail);
            self->guard.consume_tensor_values(state, take);
            fallback_tensor.values.reserve(take);
            for (std::size_t i = 0; i < take; ++i) {
                fallback_tensor.values.push_back(ui_raw_read_scalar(raw.data + i * esz, raw.dtype));
            }
            entry_ptr = &fallback_tensor;
        }
    }
    if (!entry_ptr) {
        self->record_missing_source(slot_name, "sources.tensor(" + slot_name + ")");
        lua_pushnil(state);
        return 1;
    }
    const UiTensorData& entry = *entry_ptr;
    const std::size_t nshape = entry.shape.size();
    const std::size_t nvals = entry.values.size();
    if (entry_ptr != &fallback_tensor)
        self->guard.consume_tensor_values(state, nvals);
    const bool truncated = entry.truncated;
    if (nvals == 0)
        self->record_empty_source("sources.tensor(" + slot_name + ")");

    self->reclaim_if_pressured(state, (nvals + nshape + entry.steps.size()) * 32 + 256);

    bool found_nan = false;
    lua_createtable(state, 0, 4);

    lua_pushnumber(state, static_cast<double>(entry.generation));
    lua_setfield(state, -2, "generation");

    lua_createtable(state, static_cast<int>(nshape), 0);
    for (std::size_t i = 0; i < nshape; ++i) {
        lua_pushnumber(state, static_cast<double>(entry.shape[i]));
        lua_rawseti(state, -2, static_cast<int>(i) + 1);
    }
    lua_setreadonly(state, -1, 1);
    lua_setfield(state, -2, "shape");

    lua_pushlstring(state, entry.dtype.data(), entry.dtype.size());
    lua_setfield(state, -2, "dtype");

    lua_createtable(state, static_cast<int>(nvals), 0);
    for (std::size_t i = 0; i < nvals; ++i) {
        if (!std::isfinite(entry.values[i]))
            found_nan = true;
        lua_pushnumber(state, entry.values[i]);
        lua_rawseti(state, -2, static_cast<int>(i) + 1);
    }
    lua_setreadonly(state, -1, 1);
    lua_setfield(state, -2, "values");

    if (!entry.steps.empty()) {
        lua_createtable(state, static_cast<int>(entry.steps.size()), 0);
        for (std::size_t i = 0; i < entry.steps.size(); ++i) {
            lua_pushnumber(state, entry.steps[i]);
            lua_rawseti(state, -2, static_cast<int>(i) + 1);
        }
        lua_setreadonly(state, -1, 1);
        lua_setfield(state, -2, "steps");
    }

    if (found_nan)
        self->record_nan_source("sources.tensor(" + slot_name + ")");

    lua_pushboolean(state, truncated ? 1 : 0);
    lua_setfield(state, -2, "truncated");

    lua_setreadonly(state, -1, 1);
    return 1;
}

bool json_contains_nonfinite(const nlohmann::json& v, int depth = 0) {
    if (depth > 8)
        return false;
    if (v.is_number_float())
        return !std::isfinite(v.get<double>());
    if (v.is_array()) {
        for (const auto& item : v) {
            if (json_contains_nonfinite(item, depth + 1))
                return true;
        }
    } else if (v.is_object()) {
        for (const auto& [k, item] : v.items()) {
            (void)k;
            if (json_contains_nonfinite(item, depth + 1))
                return true;
        }
    }
    return false;
}

int l_sources_table(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    std::size_t len = 0;
    const char* slot = luaL_checklstring(state, 1, &len);
    const std::string slot_name(slot, len);
    self->active_backend->area_link_read(UiLinkReadKind::source, slot_name);
    if (self->active_input->source_read) self->active_input->source_read(slot_name);
    const auto it = self->active_input->tables.find(slot_name);
    if (it == self->active_input->tables.end()) {
        self->record_missing_source(slot_name, "sources.table(" + slot_name + ")");
        lua_pushnil(state);
        return 1;
    }
    const UiTableData& entry = it->second;
    const std::size_t ncols = std::min<std::size_t>(entry.columns.size(), limits::kTableColumnsMax);
    const std::size_t nrows = entry.rows.is_array() ? entry.rows.size() : 0;
    self->guard.consume_table_rows(state, entry.total_rows > self->limits.max_table_rows ? entry.total_rows : nrows);
    const bool truncated = entry.truncated;
    if (nrows == 0)
        self->record_empty_source("sources.table(" + slot_name + ")");

    self->reclaim_if_pressured(
        state,
        (nrows * std::max<std::size_t>(ncols, 1)) * 32 + nrows * 64 + 256);

    bool found_nan = false;
    lua_createtable(state, 0, 4);

    lua_createtable(state, static_cast<int>(ncols), 0);
    for (std::size_t i = 0; i < ncols; ++i) {
        lua_pushlstring(state, entry.columns[i].data(), entry.columns[i].size());
        lua_rawseti(state, -2, static_cast<int>(i) + 1);
    }
    lua_setreadonly(state, -1, 1);
    lua_setfield(state, -2, "columns");

    lua_createtable(state, static_cast<int>(nrows), 0);
    for (std::size_t r = 0; r < nrows; ++r) {
        const nlohmann::json& row = entry.rows[r];
        if (row.is_array()) {
            const std::size_t ncells = std::min<std::size_t>(row.size(), limits::kTableColumnsMax);
            lua_createtable(state, static_cast<int>(ncells), 0);
            for (std::size_t c = 0; c < ncells; ++c) {
                if (!found_nan && json_contains_nonfinite(row[c]))
                    found_nan = true;
                push_json_value(state, row[c]);
                lua_rawseti(state, -2, static_cast<int>(c) + 1);
            }
        } else {
            lua_createtable(state, 0, 0);
        }
        lua_setreadonly(state, -1, 1);
        lua_rawseti(state, -2, static_cast<int>(r) + 1);
    }
    lua_setreadonly(state, -1, 1);
    lua_setfield(state, -2, "rows");

    if (found_nan)
        self->record_nan_source("sources.table(" + slot_name + ")");

    lua_pushnumber(state, static_cast<double>(entry.total_rows));
    lua_setfield(state, -2, "total_rows");

    lua_pushboolean(state, truncated ? 1 : 0);
    lua_setfield(state, -2, "truncated");

    lua_setreadonly(state, -1, 1);
    return 1;
}

int l_sources_resource(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    std::size_t len = 0;
    const char* name = luaL_checklstring(state, 1, &len);
    const std::string res_name(name, len);
    self->active_backend->area_link_read(UiLinkReadKind::source, res_name);
    if (self->active_input->source_read) self->active_input->source_read(res_name);
    const auto it = self->active_input->resources.find(res_name);
    if (it == self->active_input->resources.end()) {
        self->record_missing_source(res_name, "sources.resource(" + res_name + ")");
        lua_pushnil(state);
        return 1;
    }
    const UiResourceData& entry = it->second;
    const std::size_t nfields = entry.fields.size();
    const std::size_t nvals = entry.values.is_array() ? entry.values.size() : 0;
    self->guard.consume_elements(state, std::max<std::size_t>(nvals, entry.count), "resource elements");
    const bool truncated = entry.truncated;
    if (entry.count == 0 && nvals == 0)
        self->record_empty_source("sources.resource(" + res_name + ")");

    self->reclaim_if_pressured(state, (nvals + nfields) * 32 + 256);

    bool found_nan = false;
    lua_createtable(state, 0, 8);

    lua_pushnumber(state, static_cast<double>(entry.step));
    lua_setfield(state, -2, "step");
    lua_pushnumber(state, static_cast<double>(entry.count));
    lua_setfield(state, -2, "count");
    lua_pushnumber(state, static_cast<double>(entry.stride));
    lua_setfield(state, -2, "stride");
    lua_pushnumber(state, static_cast<double>(entry.width));
    lua_setfield(state, -2, "width");
    lua_pushnumber(state, static_cast<double>(entry.height));
    lua_setfield(state, -2, "height");

    lua_createtable(state, static_cast<int>(nfields), 0);
    for (std::size_t i = 0; i < nfields; ++i) {
        lua_pushlstring(state, entry.fields[i].data(), entry.fields[i].size());
        lua_rawseti(state, -2, static_cast<int>(i) + 1);
    }
    lua_setreadonly(state, -1, 1);
    lua_setfield(state, -2, "fields");

    lua_createtable(state, static_cast<int>(nvals), 0);
    for (std::size_t i = 0; i < nvals; ++i) {
        const auto& row = entry.values[i];
        if (!found_nan && json_contains_nonfinite(row))
            found_nan = true;
        push_json_value(state, row);
        if (row.is_array() && entry.field_components.size() == nfields) {
            // Named fields and positional values refer to the same packed row.
            std::size_t column = 0;
            for (std::size_t field = 0; field < nfields; ++field) {
                const std::size_t components = entry.field_components[field];
                if (components > row.size() - column) break;
                const std::size_t first = column;
                column += components;
                const std::string& name = entry.fields[field];
                if (components == 0 || name.empty()) continue;
                if (components == 1) {
                    lua_rawgeti(state, -1, static_cast<int>(first + 1));
                } else {
                    lua_createtable(state, static_cast<int>(components), 0);
                    for (std::size_t j = 0; j < components; ++j) {
                        lua_rawgeti(state, -2, static_cast<int>(first + j + 1));
                        lua_rawseti(state, -2, static_cast<int>(j + 1));
                    }
                    lua_setreadonly(state, -1, 1);
                }
                lua_setfield(state, -2, name.c_str());
            }
        }
        if (lua_istable(state, -1))
            lua_setreadonly(state, -1, 1);
        lua_rawseti(state, -2, static_cast<int>(i) + 1);
    }
    lua_setreadonly(state, -1, 1);
    lua_setfield(state, -2, "values");

    if (found_nan)
        self->record_nan_source("sources.resource(" + res_name + ")");

    lua_pushboolean(state, truncated ? 1 : 0);
    lua_setfield(state, -2, "truncated");

    lua_setreadonly(state, -1, 1);
    return 1;
}

}  // namespace

void register_sources_library(lua_State* state) {
    static const luaL_Reg kSourcesFuncs[] = {
        {"series", &l_sources_series},
        {"series_bounds", &l_sources_series_bounds},
        {"series_nearest", &l_sources_series_nearest},
        {"tensor", &l_sources_tensor},
        {"tensor_step", &l_sources_tensor_step},
        {"tensor_generation", &l_sources_tensor_generation},
        {"evaluation_id", &l_sources_evaluation_id},
        {"table", &l_sources_table},
        {"resource", &l_sources_resource},
        {nullptr, nullptr},
    };
    register_table_funcs(state, "sources", kSourcesFuncs);
}

}  // namespace caliper_ui
