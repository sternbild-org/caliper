// Each command shares the frame budget. Evaluation identifiers are unique across VMs.
#include "runtime/interface_engine/ui_cmd_library.h"

#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_vm_args.h"
#include "runtime/interface_engine/ui_vm_internal.h"

#include "lualib.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_ui {
namespace {

constexpr int kCmdArgsMaxDepth = 8;
constexpr std::size_t kCmdArgsMaxContainerEntries = 256;
constexpr std::size_t kCmdArgsMaxTables = kCmdArgsMaxContainerEntries;
constexpr std::size_t kCmdNameMaxBytes = 64;

bool is_valid_command_name(std::string_view name) {
    if (name.empty() || name.size() > kCmdNameMaxBytes)
        return false;
    const std::size_t dot = name.find('.');
    if (dot == std::string_view::npos || dot == 0 || dot + 1 >= name.size())
        return false;
    if (name.find('.', dot + 1) != std::string_view::npos)
        return false;

    const std::string_view group = name.substr(0, dot);
    if (group[0] < 'a' || group[0] > 'z')
        return false;
    for (std::size_t i = 1; i < group.size(); ++i) {
        const char c = group[i];
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (!ok)
            return false;
    }

    const std::string_view verb = name.substr(dot + 1);
    if (verb[0] < 'a' || verb[0] > 'z')
        return false;
    for (std::size_t i = 1; i < verb.size(); ++i) {
        const char c = verb[i];
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok)
            return false;
    }
    return true;
}

struct CmdJsonBudget {
    std::size_t scalars = 0;
    std::size_t tables = 0;
    std::size_t max_array_values = limits::kCmdArrayValuesMax;
    std::size_t max_total_scalars = limits::kCmdArrayValuesMax + kCmdArgsMaxContainerEntries;
    std::size_t max_buffer_bytes = limits::kCmdBufferBytesMax;
    std::size_t buffer_bytes = 0;
    UiVm::Impl* owner = nullptr;
    std::map<std::string, std::shared_ptr<const std::vector<std::uint8_t>>>* buffers = nullptr;
};

nlohmann::json lua_table_to_cmd_json(
    lua_State* state,
    int idx,
    int depth,
    std::vector<const void*>& ancestors,
    CmdJsonBudget& budget);

nlohmann::json lua_value_to_cmd_json(
    lua_State* state,
    int idx,
    int depth,
    std::vector<const void*>& ancestors,
    CmdJsonBudget& budget) {
    const int abs_idx = lua_absindex(state, idx);
    const int t = lua_type(state, abs_idx);
    if (t == LUA_TTABLE)
        return lua_table_to_cmd_json(state, abs_idx, depth + 1, ancestors, budget);
    if (++budget.scalars > budget.max_total_scalars)
        luaL_error(state, "cmd.run args exceeds maximum total scalar values (%zu)", budget.max_total_scalars);
    if (t == LUA_TNIL)
        return nullptr;
    if (t == LUA_TBOOLEAN)
        return lua_toboolean(state, abs_idx) != 0;
    if (t == LUA_TNUMBER) {
        const double d = lua_tonumber(state, abs_idx);
        if (!std::isfinite(d))
            luaL_error(state, "cmd.run args numbers must be finite");
        if (std::floor(d) == d && std::fabs(d) <= limits::kMaxSafeInt)
            return static_cast<std::int64_t>(d);
        return d;
    }
    if (t == LUA_TSTRING) {
        std::size_t slen = 0;
        const char* s = lua_tolstring(state, abs_idx, &slen);
        if (slen > limits::kInputTextBytesMax)
            input_text_too_long(state, "cmd.run args string");
        return std::string(s, slen);
    }

    if (t == LUA_TBUFFER)
        luaL_error(state, "cmd.run args buffer values must appear as top-level named fields");

    luaL_error(state, "cmd.run args values must be booleans, finite numbers, strings, buffers, or tables");
    return nullptr;
}

nlohmann::json lua_table_to_cmd_json(
    lua_State* state,
    int idx,
    int depth,
    std::vector<const void*>& ancestors,
    CmdJsonBudget& budget) {
    if (depth > kCmdArgsMaxDepth)
        luaL_error(state, "cmd.run args exceeds maximum nesting depth (%d)", kCmdArgsMaxDepth);
    if (++budget.tables > kCmdArgsMaxTables)
        luaL_error(state, "cmd.run args exceeds maximum table count (%zu)", kCmdArgsMaxTables);

    const int abs_idx = lua_absindex(state, idx);
    const void* table_ptr = lua_topointer(state, abs_idx);
    if (table_ptr != nullptr &&
        std::find(ancestors.begin(), ancestors.end(), table_ptr) != ancestors.end()) {
        luaL_error(state, "cmd.run args must not contain cyclic tables");
    }

    struct AncestorGuard {
        std::vector<const void*>& stack;
        bool pushed = false;
        AncestorGuard(std::vector<const void*>& s, const void* p) : stack(s) {
            if (p != nullptr) {
                stack.push_back(p);
                pushed = true;
            }
        }
        ~AncestorGuard() {
            if (pushed)
                stack.pop_back();
        }
    } guard(ancestors, table_ptr);

    std::size_t total_keys = 0;
    bool has_string_key = false;
    bool has_int_key = false;
    bool all_number_values = true;
    std::size_t max_int_key = 0;

    lua_pushnil(state);
    while (lua_next(state, abs_idx) != 0) {
        ++total_keys;
        const int kt = lua_type(state, -2);
        const int vt = lua_type(state, -1);
        if (vt != LUA_TNUMBER)
            all_number_values = false;
        if (kt == LUA_TSTRING) {
            has_string_key = true;
        } else if (kt == LUA_TNUMBER) {
            const double kd = lua_tonumber(state, -2);
            if (!std::isfinite(kd) || std::floor(kd) != kd || kd < 1.0 || kd > limits::kMaxSafeInt ||
                kd >= static_cast<double>(std::numeric_limits<std::size_t>::max())) {
                lua_pop(state, 2);
                luaL_error(state, "cmd.run args array indices must be contiguous integers 1..n");
            }
            has_int_key = true;
            const std::size_t ki = static_cast<std::size_t>(kd);
            if (ki > max_int_key)
                max_int_key = ki;
        } else {
            lua_pop(state, 2);
            luaL_error(state, "cmd.run args table keys must be strings or 1..n integers");
        }
        const bool flat_numeric_array = (depth > 1) && has_int_key && !has_string_key && all_number_values;
        const std::size_t max_entries = flat_numeric_array ? budget.max_array_values : kCmdArgsMaxContainerEntries;
        if (total_keys > max_entries) {
            lua_pop(state, 2);
            if (budget.owner && flat_numeric_array)
                budget.owner->guard.consume_command_array(state, std::max(total_keys, static_cast<std::size_t>(lua_objlen(state, abs_idx))));
            luaL_error(state, "cmd.run args container exceeds maximum size (%zu)", max_entries);
        }
        lua_pop(state, 1);
    }

    if (depth == 1 && has_int_key)
        luaL_error(state, "cmd.run args must be a string-keyed table");
    if (has_string_key && has_int_key)
        luaL_error(state, "cmd.run args table cannot mix string and integer keys");

    if (total_keys > 0 && has_int_key) {
        if (max_int_key != total_keys)
            luaL_error(state, "cmd.run args array indices must be contiguous integers 1..n");
        if (all_number_values && budget.owner)
            budget.owner->guard.consume_command_array(state, total_keys);
        nlohmann::json arr = nlohmann::json::array();
        if (all_number_values)
            arr.get_ref<nlohmann::json::array_t&>().reserve(total_keys);
        for (std::size_t i = 1; i <= total_keys; ++i) {
            lua_rawgeti(state, abs_idx, static_cast<int>(i));
            arr.push_back(lua_value_to_cmd_json(state, -1, depth, ancestors, budget));
            lua_pop(state, 1);
        }
        return arr;
    }

    nlohmann::json obj = nlohmann::json::object();
    lua_pushnil(state);
    while (lua_next(state, abs_idx) != 0) {
        std::size_t klen = 0;
        const char* k = lua_tolstring(state, -2, &klen);
        if (klen > limits::kInputTextBytesMax) {
            lua_pop(state, 2);
            input_text_too_long(state, "cmd.run args key");
        }
        std::string key(k, klen);
        if (depth == 1 && lua_isbuffer(state, -1) && budget.buffers != nullptr) {
            std::size_t blen = 0;
            const void* ptr = lua_tobuffer(state, -1, &blen);
            if (blen > budget.max_buffer_bytes || budget.buffer_bytes > budget.max_buffer_bytes - blen) {
                const std::size_t attempted =
                    (blen > std::numeric_limits<std::size_t>::max() - budget.buffer_bytes)
                        ? std::numeric_limits<std::size_t>::max()
                        : (budget.buffer_bytes + blen);
                if (budget.owner)
                    budget.owner->guard.record_command_bytes(attempted);
                lua_pop(state, 2);
                if (budget.owner)
                    budget.owner->guard.fail(state, "UI piece exceeded maximum command buffer payload (" +
                        std::to_string(budget.max_buffer_bytes) + " bytes).");
                luaL_error(state, "cmd.run args buffer exceeds maximum byte length (%zu)", budget.max_buffer_bytes);
            }
            auto vec = std::make_shared<std::vector<std::uint8_t>>(blen);
            if (blen > 0 && ptr)
                std::memcpy(vec->data(), ptr, blen);
            budget.buffer_bytes += blen;
            if (budget.owner)
                budget.owner->guard.record_command_bytes(budget.buffer_bytes);
            (*budget.buffers)[std::move(key)] = std::move(vec);
        } else {
            obj[std::move(key)] = lua_value_to_cmd_json(state, -1, depth, ancestors, budget);
        }
        lua_pop(state, 1);
    }
    return obj;
}

std::string next_evaluation_id() {
    static const std::uint64_t prefix = [] {
        std::random_device random;
        const auto high = static_cast<std::uint64_t>(random());
        return (high << 32) | static_cast<std::uint64_t>(random());
    }();
    static std::atomic<std::uint64_t> next{0};
    std::uint64_t serial = next.load(std::memory_order_relaxed);
    do {
        if (serial == std::numeric_limits<std::uint64_t>::max()) return {};
    } while (!next.compare_exchange_weak(serial, serial + 1, std::memory_order_relaxed));
    char id[33];
    std::snprintf(id, sizeof(id), "%016" PRIx64 "%016" PRIx64, prefix, serial);
    return id;
}

}  // namespace

void UiCmdLibrary::clear() {
    pending_commands.clear();
}

void UiCmdLibrary::finish_frame(UiFrameResult& out) {
    out.commands = std::move(pending_commands);
    out.commands_queued = out.commands.size();
}

int UiCmdLibrary::l_cmd_run(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);

    if (lua_type(state, 1) != LUA_TSTRING)
        luaL_error(state, "cmd.run command name must be a string");
    std::size_t nlen = 0;
    const char* name_raw = lua_tolstring(state, 1, &nlen);
    const std::string name(name_raw, nlen);
    if (!is_valid_command_name(name))
        luaL_error(state, "cmd.run command name must match group.verb (<= 64 bytes)");

    nlohmann::json args = nlohmann::json::object();
    std::map<std::string, std::shared_ptr<const std::vector<std::uint8_t>>> buffers;
    if (!lua_isnoneornil(state, 2)) {
        if (lua_type(state, 2) != LUA_TTABLE)
            luaL_error(state, "cmd.run args must be a table or nil");
        std::vector<const void*> ancestors;
        CmdJsonBudget budget;
        budget.max_array_values = self->limits.max_cmd_array_values;
        budget.max_total_scalars = self->limits.max_cmd_array_values + kCmdArgsMaxContainerEntries;
        budget.max_buffer_bytes = self->limits.max_cmd_buffer_bytes;
        budget.buffer_bytes = self->guard.command_bytes();
        budget.owner = self;
        budget.buffers = &buffers;
        args = lua_table_to_cmd_json(state, 2, 1, ancestors, budget);
    }

    self->guard.consume_command(state);

    if (self->active_input->viewer_only && name != self->active_input->page_command) return 0;

    std::string evaluation_id;
    std::string parent_evaluation;
    if (name == "run.eval" && !args.contains("request_id")) {
        evaluation_id = next_evaluation_id();
        if (evaluation_id.empty()) luaL_error(state, "This app has no evaluation IDs left.");
    }
    if (!lua_isnoneornil(state, 3)) {
        if (evaluation_id.empty()) luaL_error(state, "A parent evaluation needs run.eval.");
        std::size_t len = 0;
        const char* bytes = luaL_checklstring(state, 3, &len);
        const std::string_view parent(bytes, len);
        const bool hex = len == 32 && std::all_of(parent.begin(), parent.end(), [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        });
        if (!hex) luaL_error(state, "A parent evaluation needs an evaluation ID.");
        const auto reply = args.find("reply");
        if (reply == args.end() || *reply != "scores")
            luaL_error(state, "A parent evaluation needs a scores reply.");
        parent_evaluation.assign(parent);
    }
    self->commands.pending_commands.push_back(UiCommandCall{
        name, std::move(args), std::move(buffers), evaluation_id, std::move(parent_evaluation), self->active_input->run});
    if (evaluation_id.empty()) return 0;
    lua_pushlstring(state, evaluation_id.data(), evaluation_id.size());
    return 1;
}

void UiCmdLibrary::register_library(lua_State* state) {
    static const luaL_Reg kCmdFuncs[] = {
        {"run", &l_cmd_run},
        {nullptr, nullptr},
    };
    register_table_funcs(state, "cmd", kCmdFuncs);
}

}  // namespace caliper_ui
