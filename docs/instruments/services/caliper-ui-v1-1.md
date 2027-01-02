# caliper.ui.v1_1

Service id `caliper.ui.v1_1` is an additive revision of [`caliper.ui.v1`](caliper-ui-v1.md). Its table keeps the `CaliperUiV1` layout and adds `dock_hint`. The `struct_size` field gives the larger table size. With `dock_hint`, an instrument tells Caliper App where each of its windows belongs in the docked layout.

## Calls

<!-- c-api calls sdk/instrument/include/caliper/services/ui_v1_1.h -->

## Types

<!-- c-api types sdk/instrument/include/caliper/services/ui_v1_1.h level=3 -->

## Ids

<!-- c-api ids sdk/instrument/include/caliper/services/ui_v1_1.h -->

## Semantics

- **The v1 entries are unchanged.** The context getters and `imgui_allocators` behave as in [`caliper.ui.v1`](caliper-ui-v1.md). Caliper App also still serves `caliper.ui.v1` beside this id.
- **Roles, not positions.** The role selects a dock node. The app docks the window by name.
- **Shared nodes.** By default, windows with the same role share a node as tabs, but a saved layout can separate them. A new side window joins the node that holds a window of its role, even when `imgui.ini` restores that node. The instrument process on macOS and on Linux with Vulkan, hidden runs, and `caliper shot` do not load or save `imgui.ini`. The app splits a side column off the central area only when no such node exists. The app treats a role value it does not know as `CALIPER_DOCK_CENTRAL`.
- **Call timing.** Call `dock_hint` on the UI thread next to the window's `Begin()`. It is safe to call it every frame. A hint before the first `Begin()` can dock the window immediately if the target exists and no saved settings apply. A hint given after it takes effect on the next frame. The first hint for a title counts, and every later call changes nothing.
- **The user's layout wins.** The app checks ImGui settings in memory for an existing layout. The app places each window once per process, the first time it appears. Thus a window that the user moves or undocks stays where the user put it. The app also docks a hinted window with `ImGuiWindowFlags_NoSavedSettings`, but the app writes nothing about it to `imgui.ini`.
- **Windows without a hint.** After an ordinary window first appears without a hint, the app queues central placement for the next frame. An ordinary window is not a child window, a popup, a tooltip or a modal. It also has none of `ImGuiWindowFlags_NoDocking`, `NoSavedSettings`, `NoMove`, `NoResize`, `NoTitleBar`, `AlwaysAutoResize` and `DockNodeHost`. Any other window, such as a tool window that sizes itself, keeps the placement ImGui gives it. To keep an ordinary window floating, such as a non-modal file dialog, give it `ImGuiWindowFlags_NoDocking`.
- **Optional for the instrument.** An instrument that uses hints lists only `caliper.ui.v1` in `[services].required`. The sugar `caliper::ui::dock_hint(host, title, role)` probes `caliper.ui.v1_1`. On a host that lacks it, the call does nothing and the windows keep the placement ImGui gives them.
- **Where hints apply.** The `caliper` executable applies hints on its instrument page. An embedding host that has no docked layout, such as the Caliper C++ view part, accepts the calls and ignores them.

## Worked Example

<!-- fragment: Use an instrument callback with its host and an active ImGui context. Replace both ellipses with the window contents. -->
```cpp
caliper::ui::dock_hint(host, "Viewer: Scene", CALIPER_DOCK_CENTRAL);
ImGui::Begin("Viewer: Scene");
// ...
ImGui::End();

caliper::ui::dock_hint(host, "Viewer: Controls", CALIPER_DOCK_SIDE_TOP);
ImGui::Begin("Viewer: Controls");
// ...
ImGui::End();
```

The testing fixture (`caliper/fixture_host.h`) serves this id and records every hint. In an instrument test, `FixtureHost::dock_role(title)` returns the first role hinted for a title, as Caliper App keeps it.

## Instrument Process

On the instrument UI thread, give each window its role through the local dock layout. The instrument host updates the dock space before each instrument frame. A hint before the first `Begin()` docks a new window in that same frame when the target node exists. Hints after `Begin()` or before a target node exists, hinted windows with `ImGuiWindowFlags_NoSavedSettings`, and ordinary windows without a hint wait for the next frame. The instrument host does not load or save `imgui.ini`, thus dock changes do not persist across launches.
