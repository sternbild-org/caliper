# Control Kind Addition

Caliper separates interactive controls into two independent tracks. Track 1 covers declarative `[[control]]` layout widgets in a blueprint document, which are frozen at three kinds. Track 2 covers live script parameters and control operations over the Caliper Net wire protocol (versions 3.1 and 3.2).

## Track 1 Blueprint Controls

Track 1 (`blueprint::ControlKind` in `src/core/blueprint/control.h`) is frozen at three active kinds: `slider`, `button`, and `transport`. Caliper removes the six unused kinds (`range`, `toggle`, `picker`, `text`, `segmented`, and `readout`) from the blueprint format and adds no new blueprint control kind.

In `src/runtime/blueprint_runtime/blueprint_controls.cpp` and `src/runtime/blueprint_runtime/blueprint_transport.cpp`, each active control lowers to its built-in stock Luau piece under `src/compute/programs/library/pieces/`:

- `slider` lowers to `control_slider@2`.
- `button` lowers to `control_button@1`.
- `transport` lowers to `control_transport@2`.

For a new interactive control, write a piece and do not extend `blueprint::ControlKind`. Declare `[ui]` in its `piece.toml` and draw the control in `ui.luau`. [Custom Visuals in UI Pieces](panel-kind-addition.md#custom-visuals-in-ui-pieces) gives the steps to connect the program to the panel. See [UI Pieces](piece-interfaces.md#layout-and-widgets) for the widgets in `src/runtime/interface_engine/ui_widgets_library.cpp`.

## Track 2 Live Wire Controls

Track 2 covers live script parameters (`number`, `integer`, `boolean`, `choice`, `text`), script actions, run state transitions, interventions, and interpretation requests. The wire protocol (versions 3.1 and 3.2) gates every addition behind a `HELLO`/`WELCOME` capability such as `controls`, `text_params`, `interventions`, or `interpretation`.

Follow these steps to add a Track 2 parameter type or `CONTROL` operation:

1. Define wire constants and the capability in `sdk/c/include/caliper/live_net.h`. Declare product limits in `registry/limits.toml`.
2. Update the wire codecs in `src/protocol/net/wire_controls.cpp`, `sdk/python/caliper/_wire_controls.py`, and `sdk/js/protocol/controls.ts`. Declare new fields in `src/protocol/net/wire.h`. Check the values for Caliper C++ in `sdk/cpp/src/controls_state.cpp`.
3. Add the type, operation or capability to `sdk/js/protocol/messages.ts`. Update `sdk/js/protocol/param-text.ts` if the rules for text values change.
4. Update registration and dispatch in `sdk/python/caliper/_controls.py` and parameter types in `sdk/python/caliper/_controls_types.py`. For selection or intervention changes, update `sdk/python/caliper/_controls_selection.py` or `sdk/python/caliper/_controls_interventions.py`.
5. Update Caliper App controls in `src/runtime/live/live_controls.cpp`, submission in `src/app/builder/app_session.cpp` and validation in `src/core/session/run_commands.cpp`. Map new operations in `src/app/api/api_server.cpp` and update the command schemas in `registry/commands.toml`.
6. Update the Caliper JS `<caliper-controls>` element in `sdk/js/controls.ts` and `sdk/js/controls/run.ts`. For a new request, check `ControlRequest` in `sdk/js/client/stream.ts` and the sender in `sdk/js/client/socket.ts`.
7. Update Caliper C++ controls in `sdk/cpp/src/controls_state.cpp`, `sdk/cpp/include/caliper/caliper.hpp`, and `sdk/cpp/tests/test_cpp_controls.cpp`.

In `src/runtime/live/live_controls.cpp`, update `draw_param()` and the width calculation in `draw_run_bar()`. The bar uses the width to decide which controls fit before `+N more`.

## Control Invariants and Fixtures

After any Track 2 wire edit, rebuild the native Python sender extension and browser assets, then regenerate golden wire fixtures:

1. Run `python3 tools/package/build_netio.py` to rebuild `caliper._netio` against `src/protocol/net/`.
2. Run `python3 tools/package/build_web.py` to refresh `sdk/python/caliper/_web/`.
3. Add fixtures to `tests/support/fixtures/wire_v3/generate.py` for version 3.1 or `tests/support/fixtures/wire_v3/gen_v3_2.py` for version 3.2. Run `python3 tests/support/fixtures/wire_v3/generate.py` to update the frames.
4. Run pytest on `sdk/python/tests/test_wire.py` and `sdk/python/tests/test_wire_32.py`. Run the CTest entries `caliper_net_tests` and `caliper_blueprint_runtime`. They include `src/protocol/net/tests/test_net_wire.cpp` and `src/runtime/blueprint_runtime/tests/test_blueprint_controls.cpp`.
5. Run `sdk/js/tests/codec.spec.ts`, `sdk/js/tests/codec32.spec.ts`, `sdk/js/tests/controls.spec.ts`, `sdk/js/tests/controls-text.spec.ts`, and `sdk/js/tests/controls-text.node.ts`.
