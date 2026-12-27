# Control Kind Addition

Caliper separates interactive controls into two independent tracks. Track 1 covers declarative `[[control]]` layout widgets in a blueprint document, which are frozen at three kinds. Track 2 covers live script parameters and control operations over the Caliper Net wire protocol (versions 3.1 and 3.2).

## Track 1 Blueprint Controls

The blueprint format has three control kinds. The parser in `src/core/blueprint/control.cpp` accepts only `slider`, `button` and `transport` from `blueprint::ControlKind` in `src/core/blueprint/control.h`. The set is frozen.

In `src/runtime/blueprint_runtime/blueprint_controls.cpp` and `src/runtime/blueprint_runtime/blueprint_transport.cpp`, each active control lowers to its built-in stock Luau piece under `src/compute/programs/library/pieces/`:

- `slider` lowers to `control_slider@2`.
- `button` lowers to `control_button@1`.
- `transport` lowers to `control_transport@2`.

For a new control, declare `[ui]` in `piece.toml` and write the widget in `ui.luau`. Use the [UI piece instructions](panel-kind-addition.md#custom-visuals-in-ui-pieces) to bind the program to a panel. The inline example in `src/core/blueprint/tests/fixtures/piece-interface.blueprint.toml` binds a slider to the panel. The runtime registers the [widgets](piece-interfaces.md#layout-and-widgets) in `src/runtime/interface_engine/ui_vm_widgets.cpp`.

## Track 2 Live Wire Controls

Track 2 covers live script parameters (`number`, `integer`, `boolean`, `choice`, `text`), script actions, run state transitions, interventions, and interpretation requests. The wire protocol (versions 3.1 and 3.2) gates every addition behind a `HELLO`/`WELCOME` capability such as `controls`, `text_params`, `interventions`, or `interpretation`.

Follow these steps to add a Track 2 parameter type or `CONTROL` operation:

1. Define the wire constants and capability in `sdk/c/include/caliper/live_net.h`. Declare product limits in `registry/limits.toml`. Follow [Capability Negotiation](#capability-negotiation) for a new capability.
2. Update the codecs in `src/protocol/net/wire_controls.cpp`, `sdk/python/caliper/_wire_controls.py` and `sdk/js/protocol/controls.ts`. Add new message fields to `src/protocol/net/wire.h`. Update the Caliper C++ producer in `sdk/cpp/src/controls_state.cpp` if it accepts the new control.
3. Add the type, operation or capability to `sdk/js/protocol/messages.ts`. For a change to text validation, update `sdk/js/protocol/param-text.ts`.
4. Update registration and dispatch in `sdk/python/caliper/_controls.py` and parameter types in `sdk/python/caliper/_controls_types.py`. For selection or intervention changes, update `sdk/python/caliper/_controls_selection.py` or `sdk/python/caliper/_controls_interventions.py` respectively.
5. Update Caliper App controls in `src/runtime/live/live_controls.cpp`, submission in `src/app/builder/app_session.cpp` and validation in `src/core/session/run_commands.cpp`. Translate new operations in `src/app/api/api_server.cpp`. If the command changes, update `registry/commands.toml` and [regenerate the outputs](command-addition.md#minimal-command-workflow).
6. Update the Caliper JS `<caliper-controls>` element in `sdk/js/controls.ts` and `sdk/js/controls/run.ts`. For a new request, update its type in `sdk/js/client/stream.ts` and its sender in `sdk/js/client/socket.ts`.

In `src/runtime/live/live_controls.cpp`, update both `draw_param()` and the width calculation in `draw_run_bar()`. The bar uses that width to decide which controls fit before `+N more`.

### Capability Negotiation

Advertise the capability in `src/protocol/net/net_sender.cpp`. Record the viewer capability in `src/protocol/net/hub.cpp`. Check the negotiated capabilities in `src/protocol/net/hub_producer.cpp` and `src/protocol/net/hub_viewer.cpp`. Filter unsupported data in `src/protocol/net/hub_flow.cpp` before it reaches an older peer.

Update the viewer in `src/runtime/live/live_net_source.mm` and the managed run in `src/core/runner/run_connection.cpp`. Update the checks in `sdk/python/caliper/_net_controls.py` and `sdk/js/client/socket.ts` for the applicable clients.

## Control Invariants and Fixtures

After any Track 2 wire edit, rebuild the native Python sender extension and browser assets, then regenerate golden wire fixtures:

1. Run `python3 tools/package/build_netio.py` to rebuild `caliper._netio` with the sources in `src/protocol/net/wire.cmake`.
2. Run `python3 tools/package/build_web.py` to refresh the browser bundles in `sdk/python/caliper/_web/`. The root workspace builds Caliper JS from `sdk/js/package.json` before the pages that use it.
3. Add fixtures to `tests/support/fixtures/wire_v3/generate.py` for version 3.1 or `tests/support/fixtures/wire_v3/gen_v3_2.py` for version 3.2. Run `python3 tests/support/fixtures/wire_v3/generate.py` to regenerate the frames.
4. Run pytest on `sdk/python/tests/test_wire.py` and `sdk/python/tests/test_wire_32.py`. Run the CTest entries `caliper_net_tests` and `caliper_blueprint_runtime`. They include `src/protocol/net/tests/test_net_wire.cpp` and `src/runtime/blueprint_runtime/tests/test_blueprint_controls.cpp`.
5. Use `test:browser` in `sdk/js/package.json` for `sdk/js/tests/codec.spec.ts`, `sdk/js/tests/codec32.spec.ts`, `sdk/js/tests/controls.spec.ts` and `sdk/js/tests/controls-text.spec.ts`. Use `test` for `sdk/js/tests/controls-text.node.ts`.
