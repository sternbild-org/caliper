// State variables (state.h): the names of the types, the comparison and the
// value that a state variable starts with.
#include <core/blueprint/state.h>

#include <array>
#include <cmath>

namespace caliper_builder::blueprint {

namespace {
constexpr std::array kStateTypes{StateType::number, StateType::integer, StateType::boolean,
                                 StateType::text, StateType::range, StateType::list};
}  // namespace

const char* state_type_name(StateType type) {
    switch (type) {
        case StateType::number: return "number";
        case StateType::integer: return "integer";
        case StateType::boolean: return "boolean";
        case StateType::text: return "text";
        case StateType::range: return "range";
        case StateType::list: return "list";
    }
    return "number";
}

std::optional<StateType> state_type_from_name(std::string_view name) {
    for (StateType t : kStateTypes)
        if (name == state_type_name(t)) return t;
    return std::nullopt;
}

std::string state_type_requirement() {
    std::string text = "A state variable's type is ";
    for (StateType t : kStateTypes) {
        if (t != kStateTypes.front()) text += t == kStateTypes.back() ? " or " : ", ";
        text += state_type_name(t);
    }
    return text;
}

bool operator==(const StateVar& a, const StateVar& b) {
    return a.id == b.id && a.title == b.title && a.type == b.type && a.default_value == b.default_value &&
           a.min == b.min && a.max == b.max && a.choices == b.choices && a.x == b.x;
}

nlohmann::json state_initial_value(const StateVar& state) {
    if (!state.default_value.is_null()) return state.default_value;
    switch (state.type) {
        case StateType::number: return 0.0;
        case StateType::integer: return state.choices.empty() ? nlohmann::json(0) : state.choices.front();
        case StateType::boolean: return false;
        case StateType::text: return state.choices.empty() ? nlohmann::json("") : state.choices.front();
        case StateType::range: return nlohmann::json::array({state.min.value_or(0.0), state.max.value_or(0.0)});
        case StateType::list: return nlohmann::json::array();
    }
    return nlohmann::json();
}

// ---- the fit of a value -------------------------------------------------------
// Shared by the validator (validate_states.cpp, validate_controls.cpp) and the
// session's values (values.cpp); state.h declares it.

namespace {

bool is_integral(const nlohmann::json& v) {
    if (v.is_number_integer()) return true;
    if (!v.is_number_float()) return false;
    const double d = v.get<double>();
    return std::isfinite(d) && std::floor(d) == d && std::fabs(d) <= 9.007199254740992e15;
}

bool in_choices(const StateVar& s, const nlohmann::json& v) {
    for (const auto& c : s.choices) {
        if (c == v) return true;
        if (c.is_number() && v.is_number() && c.get<double>() == v.get<double>()) return true;
    }
    return false;
}

std::string number_text(double d) {
    nlohmann::json j = d;
    if (is_integral(j)) return std::to_string(static_cast<long long>(d));
    return j.dump();
}

// A whole number of a magnitude of at most 2^53 - 1, which a double and an
// int64_t both keep exactly.
bool integral(const nlohmann::json& v) {
    if (v.is_number_unsigned()) return v.get<std::uint64_t>() <= 9007199254740991ULL;
    if (v.is_number_integer()) {
        const std::int64_t i = v.get<std::int64_t>();
        return i >= -9007199254740991LL && i <= 9007199254740991LL;
    }
    if (!v.is_number_float()) return false;
    const double d = v.get<double>();
    return std::isfinite(d) && std::floor(d) == d && std::fabs(d) <= 9007199254740991.0;
}

std::string bounds_problem(const StateVar& s, double d) {
    if (s.min && d < *s.min) return "is below the minimum " + number_text(*s.min);
    if (s.max && d > *s.max) return "is above the maximum " + number_text(*s.max);
    return {};
}

}  // namespace

std::string state_value_problem(const StateVar& s, const nlohmann::json& v) {
    switch (s.type) {
        case StateType::number:
            if (!v.is_number() || !std::isfinite(v.get<double>())) return "is not a finite number";
            return bounds_problem(s, v.get<double>());
        case StateType::integer:
            if (!is_integral(v)) return "is not an integer";
            if (!s.choices.empty() && !in_choices(s, v)) return "is not one of the choices";
            return bounds_problem(s, v.get<double>());
        case StateType::boolean: return v.is_boolean() ? std::string() : "is not true or false";
        case StateType::text:
            if (!v.is_string()) return "is not a text";
            if (v.get_ref<const std::string&>().size() > limits::kStateTextBytes) return "has more than 1,024 bytes";
            if (!s.choices.empty() && !in_choices(s, v)) return "is not one of the choices";
            return {};
        case StateType::range: {
            if (!v.is_array() || v.size() != 2 || !v[0].is_number() || !v[1].is_number() ||
                !std::isfinite(v[0].get<double>()) || !std::isfinite(v[1].get<double>()))
                return "is not a pair [lo, hi] of finite numbers";
            if (v[0].get<double>() > v[1].get<double>()) return "has its lo above its hi";
            std::string why = bounds_problem(s, v[0].get<double>());
            return why.empty() ? bounds_problem(s, v[1].get<double>()) : why;
        }
        case StateType::list:
            if (!v.is_array()) return "is not a list of texts";
            if (v.size() > limits::kStateListItems) return "has more than 256 items";
            for (const auto& item : v) {
                if (!item.is_string()) return "is not a list of texts";
                if (item.get_ref<const std::string&>().size() > limits::kStateTextBytes)
                    return "has an item of more than 1,024 bytes";
                if (!s.choices.empty() && !in_choices(s, item)) return "has an item that is not one of the choices";
            }
            return {};
    }
    return {};
}

nlohmann::json state_value_form(StateType type, const nlohmann::json& v) {
    if (type == StateType::integer && integral(v)) return static_cast<std::int64_t>(v.get<double>());
    if (type == StateType::number && v.is_number()) return v.get<double>();
    if (type == StateType::range && v.is_array() && v.size() == 2 && v[0].is_number() && v[1].is_number())
        return nlohmann::json::array({v[0].get<double>(), v[1].get<double>()});
    return v;
}

bool same_value(const nlohmann::json& a, const nlohmann::json& b) {
    if (a.is_number() && b.is_number()) return a.get<double>() == b.get<double>();
    if (a.is_array() && b.is_array() && a.size() == b.size()) {
        for (std::size_t i = 0; i < a.size(); ++i)
            if (!same_value(a[i], b[i])) return false;
        return true;
    }
    return a == b;
}

}  // namespace caliper_builder::blueprint
