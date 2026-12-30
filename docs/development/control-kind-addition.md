# Control Kind Addition

Caliper separates interactive controls into two independent tracks. Track 1 covers declarative `[[control]]` layout widgets in a blueprint document, which are frozen at three kinds. Track 2 covers live script parameters and control operations over the Caliper Net wire protocol (versions 3.1 and 3.2).

## Track 1 Blueprint Controls

Track 1 (`blueprint::ControlKind` in `src/core/blueprint/control.h`) is frozen at three active kinds: `slider`, `button`, and `transport`. Caliper removes the six unused kinds (`range`, `toggle`, `picker`, `text`, `segmented`, and `readout`) from the blueprint format and adds no new blueprint control kind.

In `src/runtime/blueprint_runtime/blueprint_controls.cpp` and `src/runtime/blueprint_runtime/blueprint_transport.cpp`, each active control lowers to its built-in stock Luau piece under `src/compute/programs/library/pieces/`:

- `slider` lowers to `control_slider@2`.
- `button` lowers to `control_button@1`.
- `transport` lowers to `control_transport@2`.

To build new interactive controls, write a `primitive = "ui"` panel with `ui.luau` instead of extending `blueprint::ControlKind` ([UI Pieces](piece-interfaces.md#layout-and-widgets)). All interactive widgets (`ui.slider`, `ui.slider_int`, `ui.range`, `ui.toggle`, `ui.checkbox`, `ui.button`, `ui.combo`, `ui.input_text`, `ui.segmented`, and `ui.text_mono`) stay available inside UI pieces.

## Track 2 Live Wire Controls

Track 2 covers live script parameters (`number`, `integer`, `boolean`, `choice`, `text`), script actions, run state transitions, interventions, and interpretation requests. The wire protocol (versions 3.1 and 3.2) gates every addition behind a `HELLO`/`WELCOME` capability such as `controls`, `text_params`, `interventions`, or `interpretation`.

Follow these steps to add a Track 2 parameter type or `CONTROL` operation:

1. Define wire constants, limits, and the capability name in `sdk/c/include/caliper/live_net.h`.
2. Update all three wire codecs: `src/protocol/net/wire_controls.cpp`, `sdk/python/caliper/_wire_controls.py`, and `sdk/js/protocol/controls.ts`.
3. Update `sdk/js/protocol/param-text.ts` and `sdk/js/protocol/messages.ts` if the change adds a value format.
4. Update the relevant modules in `sdk/python/caliper/`. These include `_controls.py`, `_controls_types.py`, `_controls_selection.py` and `_controls_interventions.py`.
5. Update Caliper App controls in `src/runtime/live/live_controls.cpp`, `src/app/builder/app_session.cpp`, and `src/core/session/run_commands.cpp`.
6. Update the Caliper JS `<caliper-controls>` element in `sdk/js/controls.ts` and `sdk/js/controls/run.ts`.
7. Update Caliper C++ controls in `sdk/cpp/src/controls_state.cpp`, `sdk/cpp/include/caliper/caliper.hpp`, and `sdk/cpp/tests/test_cpp_controls.cpp`.

In `src/runtime/live/live_controls.cpp`, update both `draw_param()` and the item-width loop inside `draw_run_bar()`. If `draw_run_bar()` omits a parameter type, the bar falls back to `kFieldW` and miscalculates overflow into `+N more`.

## Control Invariants and Fixtures

After any Track 2 wire edit, rebuild the native Python sender extension and browser assets, then regenerate golden wire fixtures:

1. Run `python3 tools/package/build_netio.py` to rebuild `caliper._netio` against `src/protocol/net/`.
2. Run `python3 tools/package/build_web.py` to refresh `sdk/python/caliper/_web/`.
3. Run `python3 tests/support/fixtures/wire_v3/generate.py` to regenerate all golden `.bin` and `.json` frames.
4. Run `sdk/python/tests/test_wire.py`, the C++ `caliper_net` tests, and `src/runtime/blueprint_runtime/tests/test_blueprint_controls.cpp`.
5. Run `sdk/js/tests/codec.spec.ts`, `sdk/js/tests/codec32.spec.ts`, `sdk/js/tests/controls.spec.ts`, `sdk/js/tests/controls-text.spec.ts`, and `sdk/js/tests/controls-text.node.ts`.
