---
kind: reference
figure: none
---

# Run Control Calls

Run control calls register typed live parameters, named actions, linked item spaces, and step checkpoints on a `caliper::Session` or on `default_session()`. Every call works locally even when no network transport is open.

## Checkpoints and Run State

```cpp
void step(std::optional<int64_t> step_number = std::nullopt);
bool pause();
void resume();
bool paused();
int64_t current_step();
void Session::set_release_grace_ms(int ms);
```

- `step()` applies queued parameter edits and runs queued actions in FIFO order. It then honors pause or step requests and compiles and executes due GPU programs. Both one-pass GPU programs and piece derive passes run at this checkpoint, while pieces without a derive half do not. All of this has the step of the data that you sent before the call. At its end, `step()` begins the next step (explicit `step_number` or `+1`).
- `pause()` returns `false` when no network transport exists. When a transport exists, it schedules a pause at the next `step()` and returns `true`.
- `resume()` clears a scheduled or active pause and wakes a thread blocked inside `step()`.
- `paused()` returns `true` in both the `RUN_PAUSING` and `RUN_PAUSED` states.
- `current_step()` returns the step of the run, which the data that you send now gets (`0` before the first `step()` returns).
- `Session::set_release_grace_ms(ms)` sets an explicit grace in milliseconds for controller absence. Negative values become zero. The producer resumes when that interval expires. Without this call, a route holds a pause until resume or route removal.

## `param` and `ParamHandle<T>`

```cpp
ParamHandle<double> param(const std::string& name, double value, const ParamOptions& opts = {});
ParamHandle<int64_t> param(const std::string& name, int64_t value, const ParamOptions& opts = {});
ParamHandle<bool> param(const std::string& name, bool value, const ParamOptions& opts = {});
ParamHandle<std::string> param(const std::string& name, const std::string& value, const ParamOptions& opts = {});
ParamHandle<std::string> param(const std::string& name, const char* value, const ParamOptions& opts = {});
```

Registers up to 64 parameters per session (`1` to `63` byte names). A new call with the same name replaces the old parameter and marks old handles removed. `libcaliper_cpp` exports explicit template instantiations for `double`, `int64_t`, `bool`, and `std::string`.

The fields of `ParamOptions` configure a parameter.

<!-- BEGIN checked interfaces fields ParamOptions -->
| Field | Type | Default | Allowed Parameter Types |
|---|---|---|---|
| `min` | `std::optional<double>` | `unset` | `double` and `int64_t` (integers must lie within `+-2^53`) |
| `max` | `std::optional<double>` | `unset` | `double` and `int64_t` (integers must lie within `+-2^53`) |
| `log` | `bool` | `false` | `double` and `int64_t` when `min > 0` and `max` is set |
| `choices` | `std::vector<std::string>` | `empty` | `std::string` only (up to 64 distinct `1` to `63` byte choices) |
| `help` | `std::string` | `empty` | Any type (at most 1,024 UTF-8 bytes) |
<!-- END checked interfaces fields ParamOptions -->

`std::string` parameters without `choices` register as UTF-8 text controls up to 4,096 bytes with no NUL characters. Invalid bounds, NaN values, or initial values outside `[min, max]` or `choices` throw `std::invalid_argument`.

The methods of `ParamHandle<T>` give access to the registered parameter.

<!-- BEGIN checked interfaces methods ParamHandle -->
| Method | Return Type | Purpose |
|---|---|---|
| `name()` | `std::string` | Registered parameter name |
| `value()` | `T` | Current active value |
| `pending()` | `std::optional<T>` | Latest viewer value queued for the next `step()`, or `std::nullopt` |
| `set(const T& v)` | `T` | Validates, clamps, applies immediately, clears `pending()`, and broadcasts |
| `remove()` | `bool` | Unregisters the parameter (returns `false` if already removed) |
| `version()` | `uint64_t` | Counter incremented on every active value update |
| `removed()` | `bool` | `true` after removal or replacement |
| `operator bool()` | `bool` | `true` if the handle holds an implementation, even after removal |
<!-- END checked interfaces methods ParamHandle -->

## `action` and `ActionHandle`

```cpp
template <typename Fn,
          typename R = std::invoke_result_t<Fn&>,
          typename = std::enable_if_t<std::is_void_v<R> || std::is_convertible_v<R, std::string>>>
inline ActionHandle action(const std::string& name, Fn&& fn, const ActionOptions& opts = {});
ActionHandle Session::register_action_impl(const std::string& name,
                                           std::function<std::string()> fn,
                                           const ActionOptions& opts = {});
```

Registers up to 64 zero-argument actions per session (`ActionOptions` holds `std::string help`). `fn` may return `void` or any type convertible to `std::string`. Replies truncate cleanly at 1,024 UTF-8 bytes.

The methods of `ActionHandle` give access to the registered action.

<!-- BEGIN checked interfaces methods ActionHandle -->
| Method | Return Type | Purpose |
|---|---|---|
| `name()` | `std::string` | Registered action name |
| `operator()()` | `std::string` | Invokes the callable directly on the caller thread and returns its text |
| `remove()` | `bool` | Unregisters the action and sends `unknown_control` to viewers that wait |
| `removed()` | `bool` | `true` after removal or replacement |
| `operator bool()` | `bool` | `true` if the handle holds an implementation, even after removal |
<!-- END checked interfaces methods ActionHandle -->

## `items` and `ItemSpace`

```cpp
ItemSpace items(const std::string& name, const ItemSpaceOptions& opts = {});
```

Registers or updates up to 16 named item spaces per session. `ItemSpaceOptions` accepts:

- `on_select` (`std::function<void(const std::vector<int64_t>&)>`): The pump thread calls it for viewer selections. For `select()` and `clear()`, it runs on the caller's thread.
- `details_json` (`std::function<std::string(const std::vector<int64_t>&)>`): Called on a helper thread with at most 32 selected IDs. Return a JSON object with `fields` (up to 16), `items`, and `values`.

The methods of `ItemSpace` give access to the item selection.

<!-- BEGIN checked interfaces methods ItemSpace -->
| Method | Return Type | Purpose |
|---|---|---|
| `name()` | `std::string` | Item space name |
| `selection()` | `std::vector<int64_t>` | Sorted, deduplicated active item IDs |
| `truncated()` | `bool` | `true` if the active selection exceeded the wire index cap |
| `select(const std::vector<int64_t>& items)` | `std::vector<int64_t>` | Validates non-negative IDs, broadcasts selection, and returns sorted IDs |
| `clear()` | `void` | Clears selection and broadcasts an empty set |
| `operator bool()` | `bool` | `true` if bound to an item space |
<!-- END checked interfaces methods ItemSpace -->
