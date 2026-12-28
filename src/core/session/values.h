#pragma once
// caliper_builder: the current values of the inputs that binding references
// read (design/instrument-interface.md, sections Binding References,
// Re-Evaluation and Shared State).
//
// One ValueStore holds, for one instrument, the value of each control bound to
// `value` or to a state, each state variable, the last pick of each panel and
// the cursor. The session keeps one for each instrument that it opened. A
// change of an input bumps its version, and a reader compares the versions of
// its inputs. The blueprint never saves these values.
//
// Threads: a ValueStore is shared by the command thread and the frame
// thread, and every member function takes its own lock.
//
// The session creates both classes (session.h, Session::values()), and
// values.cpp defines them.
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/commands/command.h>
#include <core/error.h>
#include <core/session/event.h>
#include <core/blueprint/blueprint.h>

namespace caliper_builder {

inline std::string control_binding_error(const std::string& id, const std::string& binding, bool parameter) {
    return "The control " + id + " binds " + binding +
           (parameter ? "; run.set_param sets a parameter."
                      : "; control.set sets a control bound to value or to a state.");
}

struct CursorState;  // history.h

// The fields of one pick (design/instrument-interface.md, Pick Fields). A
// field that does not apply to the draw kind is empty.
struct PickFields {
    std::string entity;                                // the entity's path
    std::optional<std::int64_t> index;                 // points, lines, live entities
    std::optional<std::int64_t> row_id;
    std::optional<std::int64_t> row, column;           // surface: the cell before pooling
    std::optional<std::array<double, 3>> position;     // x, y, z in data units
    std::optional<double> value;                       // the color value at the pick
    std::optional<std::int64_t> step;                  // after a window
    std::optional<std::string> annotation;             // a pick on a label or a marker
    // A pick of a program's item (design/programmable-graphics.md, Picking): the program, the
    // element of its item map, the map's fields by name, and its first four integer fields as
    // tensor indices, -1 where there are fewer.
    std::optional<std::string> program;
    std::optional<std::int64_t> item;
    std::vector<std::pair<std::string, double>> program_fields;
    std::optional<std::array<std::int64_t, 4>> tensor_index;
};
// The fields of a hit on the displayed scene, before the next frame replaces its data.
PickFields scene_pick_fields(const Event& pick);
PickFields ui_pick_fields(const std::string& panel, const nlohmann::json& fields);

// The fields as the `pick` event and selection.get give them; absent fields
// are left out.
nlohmann::json pick_fields_json(const PickFields& fields);

// One input of the dependency index: a control's value, a state variable, a
// panel's last pick, the cursor, or the generation of a source.
struct InputKey {
    enum class Kind { control, state, selection, cursor, source };
    Kind kind = Kind::state;
    std::string id;
    bool operator<(const InputKey& o) const { return kind != o.kind ? kind < o.kind : id < o.id; }
    bool operator==(const InputKey& o) const { return kind == o.kind && id == o.id; }
};

// One reader of references: a source step, a panel's options or slot, an
// entity, an annotation, a bound text, or the params of a program.
// `path` is its document path ("source[2].transform[0]", "panel[1].options").
struct ReaderId {
    std::string path;
    bool operator<(const ReaderId& o) const { return path < o.path; }
    bool operator==(const ReaderId& o) const { return path == o.path; }
};

class ValueStore {
public:
    ValueStore();
    ~ValueStore();
    ValueStore(const ValueStore&) = delete;
    ValueStore& operator=(const ValueStore&) = delete;

    // Starts over for a newly opened or edited blueprint: each state variable at
    // its initial value, each control at its start value, no picks. A value
    // of an input that the new blueprint still has with the same type stays
    // when doc_id matches the previous reset.
    void reset(const blueprint::Blueprint& blueprint, std::uint64_t doc_id = 0);
    // Whether the store has a value for each state variable and each control of
    // `blueprint`, with the same declaration. A reset() to it then keeps them all.
    bool fits(const blueprint::Blueprint& blueprint) const;

    // The value that `ref` reads now: the input's value or field, else its
    // default, else null.
    nlohmann::json value(const blueprint::Reference& ref) const;
    // A number that grows on each change of the input that `ref` reads.
    std::uint64_t version(const blueprint::Reference& ref) const;

    // state.set and the writers of a state variable. Refuses the cursor
    // (state.read_only), an unknown id (state.not_found) and a value that
    // does not fit (state.bad_value). Pushes one `state` event to `events`
    // when the value changed.
    Error set_state(const std::string& id, const nlohmann::json& value, const std::string& writer,
                    CommandOrigin origin, EventSink* events);
    // The value of a control bound to `value` or to a state (control.set and
    // a person's edit). A preview is the value of a slider that still moves: readers see it at once
    // and no event states it. The `previous` of the next `state` event is then the value that the
    // last event stated, not the preview.
    Error set_control(const std::string& id, const nlohmann::json& value, CommandOrigin origin, EventSink* events,
                      bool preview = false);
    nlohmann::json control_value(const std::string& id) const;

    // Records the last pick of a panel and runs the panel's `select` write.
    void record_pick(const std::string& panel, const PickFields& fields, CommandOrigin origin, EventSink* events);
    std::optional<PickFields> last_pick(const std::string& panel) const;
    void clear_pick(const std::string& panel);

    // The cursor as the history keeps it (history.h); state.set refuses the
    // id "cursor", and only the history writes it.
    void set_cursor(const CursorState& cursor);

    // Each state variable with its value, its default, its writers and its
    // readers, for state.get.
    nlohmann::json describe_states(const blueprint::Blueprint& blueprint) const;

    // Deep-copies all current state, control, pick, cursor, and version entries
    // into an isolated ValueStore (used by non-mutating offscreen gesture replay).
    std::unique_ptr<ValueStore> clone() const;

    // Snapshot of the current monotonic version per input key, for diffing
    // link writes across a single frame.
    std::map<InputKey, std::uint64_t> version_snapshot() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The readers of each input, built after each blueprint change.
class DependencyIndex {
public:
    void rebuild(const blueprint::Blueprint& blueprint);
    std::vector<ReaderId> readers_of(const InputKey& input) const;
    // blueprint.reference_cycle: each cycle through a control's `follow` write.
    std::vector<blueprint::Diagnostic> cycles() const;

private:
    std::map<InputKey, std::vector<ReaderId>> readers_;
};

}  // namespace caliper_builder
