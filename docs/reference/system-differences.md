# System Differences

Caliper App uses different system interfaces on macOS and Linux. Each row in `registry/system_differences.toml` names the common behavior and explains the difference. The [reach check](../development/ci.md#reach-of-checks) and these tables use the same rows.

## Change Procedure

Port the behavior and its test to both systems in the same change. Use one shared test source and the same CTest name. Run the test on both systems and check that no case skips.

If a system interface requires a difference, declare it in `registry/system_differences.toml`. Give each `[[difference]]` a `behavior`, a `mac` description, a `linux` description and a `detail` that explains the constraint. Use one of three values for `reason`.

- `package-form` applies to the package format of one system.
- `gpu-interface` applies to a call that only one GPU interface supplies.
- `os-service` applies to a service that the other system does not supply.

For a GPU call or an OS service, give the test of the common result in `shared`. Both systems must register that test. Put tests of the interface itself in `mac_tests` or `linux_tests`. Omit an empty list. A missing port, a fixture for one device or a runner without a GPU cannot justify a difference.

Remove the corresponding row from `tools/ci/open_system_tests.toml` when you port a test or declare its reason. Never add a row. Follow [Inventory Update](../development/testing.md#inventory-update) and regenerate the [bound tables](../development/code-conventions.md#bound-tables) in the same change.

## Platform Behavior

<!-- BEGIN generated systems behavior -->
| Behavior | macOS | Linux | Reason |
|---|---|---|---|
| Hidden application | Disable application activation and the Dock icon. | Keep the GLFW window hidden. | AppKit controls activation for the process. X11 and Wayland control visibility per window. |
| Settings menu command | Insert Settings before Services in the application menu. | Use the common action description without an AppKit menu. | AppKit supplies a process menu. GLFW on Linux has no such service. |
| Pointer position at a press | Read the position of the AppKit event for the trace. | Query the cursor on X11. Use the last compositor position on Wayland. | AppKit provides window coordinates with the event. The GLFW button callback supplies no coordinates. |
| Process activity during a live run | Request a latency-critical activity for the session. | Attach the session without an activity request. | Foundation supplies NSProcessInfo activities to control the power policy of a Mac process. |
| Window image acquisition | Ask the Metal layer for a drawable. | Acquire a Vulkan swapchain image and handle VK_TIMEOUT. | CAMetalLayer returns a drawable or nil. Vulkan accepts a wait duration and returns a result code. |
| Device adapter | Use the Metal device and its command queue. | Use a CUDA context and CUDA streams on the NVIDIA device. | Metal exposes Apple GPU buffers. The CUDA driver exposes device addresses and streams on NVIDIA GPUs. |
| GPU program execution | Compile Metal shader source and run the program on Metal. | Run CUDA kernels and Vulkan shader modules. | Metal accepts Metal Shading Language. CUDA and Vulkan use different program formats and launch interfaces. |
| GPU buffer exchange | Pass a Metal buffer to the producer. | Import CUDA memory into Vulkan through a file descriptor. | Metal exposes an MTLBuffer object. The Vulkan external memory interface accepts an opaque file descriptor on Linux. |
<!-- END generated systems behavior -->

## Test Registrations

A dash means that the row names no separate test for that column. The check compares registrations. It cannot verify that two tests exercise the same behavior or that both ran. See [Skip Reports](../development/testing.md#skip-reports).

<!-- BEGIN generated systems tests -->
| Behavior | Reason | Shared Test | macOS Only | Linux Only |
|---|---|---|---|---|
| Hidden application | `os-service` | `caliper_cli_app_hidden` | — | — |
| Settings menu command | `os-service` | `caliper_desktop_menu_tests` | — | — |
| Pointer position at a press | `os-service` | `caliper_live_camera_tests` | — | — |
| Process activity during a live run | `os-service` | `caliper_app_live_capture` | — | — |
| Window image acquisition | `gpu-interface` | `builder_session` | — | `caliper_no_image_tests` |
| Device adapter | `gpu-interface` | `caliper_device_host` | `caliper_device_metal` | `caliper_device_cuda`, `caliper_device_cuda_tests`, `caliper_device_refusal_tests` |
| GPU program execution | `gpu-interface` | `caliper_gpu_programs_acceptance` | `caliper_shader_tests`, `caliper_wgsl_metal` | `caliper_wgsl_devices`, `caliper_wgsl_host`, `caliper_gfx_cuda_tests` |
| GPU buffer exchange | `gpu-interface` | `caliper_tensor_bridge_tests` | — | `caliper_gfx_vulkan_tests` |
<!-- END generated systems tests -->
