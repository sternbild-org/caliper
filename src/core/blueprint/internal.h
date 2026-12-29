#pragma once
// Internal to caliper_builder_blueprint: the tables of the format (slots, options,
// transform keys, enumerations), text checks, document paths and the bounded
// sink that collects diagnostics.
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/blueprint/blueprint.h>
#include <core/blueprint/state.h>

namespace caliper_builder::blueprint::detail {

using json = nlohmann::json;

// ---- the format's tables -------------------------------------------------

const std::vector<std::string>& slots_of(Primitive p);
const std::vector<std::string>& options_of(Primitive p);  // `x` excluded
// The keys a transform of this op may hold, `op` and `x` excluded.
const std::vector<std::string>& transform_keys(TransformOp op);
const std::vector<std::string>& reduce_fns();
const std::vector<std::string>& normalise_modes();
const std::vector<std::string>& pool_modes();   // of the surface operator
const std::vector<std::string>& colormaps();
const std::vector<std::string>& catalog_kinds();
const std::vector<std::string>& all_primitive_names();   // of the newest version
// The primitives that a document of this format version may use.
const std::vector<std::string>& primitive_names(std::int64_t version);
const std::vector<std::string>& control_kind_names();
// The keys of a control's options, `x` excluded.
const std::vector<std::string>& control_option_names();
// The values of a scene panel's option `up`.
const std::vector<std::string>& scene_up_axes();
// The fields of a pick (Pick Fields) and the type of the value of each.
struct PickField {
    const char* name;
    StateType type;
};
const std::vector<PickField>& pick_fields();
const PickField* find_pick_field(std::string_view name);  // nullptr for another name
std::vector<std::string> pick_field_names();
// The refusal of `name` where a pick in a panel gives the value.
std::string unknown_pick_field(std::string_view name);
bool contains(const std::vector<std::string>& list, std::string_view s);
std::string join(const std::vector<std::string>& list);  // "a, b and c"

// ---- text -----------------------------------------------------------------

bool valid_utf8(std::string_view s);
// `s` with each byte that is not part of valid UTF-8 replaced by U+FFFD.
std::string to_valid_utf8(std::string_view s);
// The number of code points of valid UTF-8 text.
std::size_t code_points(std::string_view s);
// Line text has no control character; long text may hold tab, LF and CR.
enum class TextKind { line, long_text };
bool has_control(std::string_view s, TextKind kind);
bool valid_id(std::string_view s);
// `s` quoted for a message, shortened to at most 64 characters.
std::string quote(std::string_view s);

// ---- paths ----------------------------------------------------------------

std::string key_path(const std::string& base, std::string_view key);
std::string index_path(const std::string& base, std::size_t index);

inline std::string transform_path(const std::string& source) {
    return key_path(source, "transform");
}

// ---- diagnostics ----------------------------------------------------------

inline constexpr char kInvalidBinding[] = " is not a binding; a binding is <source> or <source>.<column>.";

inline constexpr char kInvalidReference[] =
    " is not a binding reference; it needs one of control, selection and state with a text "
    "value, and may add field, entity and default.";

inline constexpr char kInvalidSlotId[] = " is not a valid slot id of a ui panel.";

inline std::string unknown_panel_option(const std::string& key, const std::string& kind,
                                        const std::vector<std::string>& allowed) {
    return quote(key) + " is not an option of a " + kind +
           (allowed.empty() ? "; it takes no options." : "; its options are " + join(allowed) + ".");
}

inline std::string unknown_key(const std::string& key, const std::string& owner) {
    return quote(key) + " is not a key of " + owner + ".";
}

inline constexpr char kUnsupportedValue[] = " is not a value a blueprint can hold.";

inline std::string too_many_values(std::size_t limit) {
    return "The document holds more than " + std::to_string(limit) + " values.";
}

inline constexpr char kInvalidUtf8[] = " is not valid UTF-8.";

inline std::string text_too_long(const std::string& where, std::size_t limit) {
    return where + " is longer than " + std::to_string(limit) + " characters.";
}

inline constexpr char kLibraryFailure[] = "The blueprint library failed unexpectedly.";

class Sink {
public:
    explicit Sink(std::vector<Diagnostic>& out) : out_(out) {}
    void error(std::string code, std::string message, std::string path);
    void warning(std::string code, std::string message, std::string path);
    std::size_t errors() const { return errors_; }
    // At limits::kDiagnostics entries the sink is full; an error then replaces
    // the last warning, and anything else is dropped.
    bool full() const { return out_.size() >= limits::kDiagnostics; }

private:
    void add(Severity s, std::string code, std::string message, std::string path);
    std::vector<Diagnostic>& out_;
    std::size_t errors_ = 0;
};

// ---- values ---------------------------------------------------------------

// Checks the rules of "Values" over a JSON tree: no null (unless allowed), finite
// numbers, safe integers, valid UTF-8, string lengths, nesting depth and the
// total count of values, which `count` accumulates. Returns false when it
// reported an error.
bool check_values(const json& v, const std::string& path, int depth, std::size_t& count, Sink& sink,
                  bool allow_null = false, std::size_t max_values = limits::kValues);

// The decoders of format.cpp, shared with patch.cpp.
Source decode_source(const json& item, const std::string& path, Sink& sink);
Panel decode_panel(const json& item, const std::string& path, Sink& sink);
Control decode_control(const json& item, const std::string& path, Sink& sink);
Program decode_program(const json& item, const std::string& path, Sink& sink);
StateVar decode_state(const json& item, const std::string& path, Sink& sink);
Entity decode_entity(const json& item, const std::string& path, Sink& sink);
Annotation decode_annotation(const json& item, const std::string& path, Sink& sink);
LayoutNode decode_layout(const json& item, const std::string& path, Sink& sink);

}  // namespace caliper_builder::blueprint::detail
