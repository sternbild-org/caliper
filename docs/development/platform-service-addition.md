# Platform Service Addition

Caliper App selects a desktop service at build time. Each platform implements the same C++ declarations. A caller can use the service without a condition on the operating system.

## Service Interface

Select the lowest layer that can implement the service. For example, a window belongs to `app`, and a system sensor belongs to `core`. See [Layers](system-architecture.md#layers) for the dependencies of each layer.

For a desktop service, put the header in `src/app/platform/`. Declare the result, the owner of each resource and the thread that calls the service. State how the caller detects an unavailable operation. Keep native types in the implementation file.

For example, `background_process.h` declares `has_window_server`. The caller can supply a pointer for a diagnostic. The adapter supplies the text on failure and the caller reports it before GLFW starts. The caller needs no AppKit header.

## Platform Sources

Add a source file for each platform. Use the suffix `_mac`, `_linux` or `_win`. Use `_posix` for an operation that the POSIX platforms share. For example, `process_cpu_posix.cpp` reads the process CPU time on macOS and Linux.

Select the source in CMake. The desktop targets use `_desktop_platform` in the root `CMakeLists.txt`. Link each native library to the target that calls it. Keep code that needs no operating system service in the module that owns the operation.

## Shared Actions

Use one description for an action and its key. For example, `desktop_menu_items.h` supplies the menu order, titles and keys. The AppKit and Linux adapters read that description. The adapter delivers an action to the existing handler. A change to app state follows the [command path](system-architecture.md#command-path).

The visible Linux window reserves a strip above the page. The application group starts the File menu because the window has no system application menu. A menu item shows a shortcut only when Linux binds it. The other items use the same requests as the page buttons.

The menu keeps the page selection and the active field while it has focus. After a choice, the field must take focus again before it can receive Undo. A different selection cannot receive the action. Hidden windows, windows without bars, Caliper Web and `caliper shot` omit the strip.

## Checks

Build each adapter on its platform. Test the common contract in the module that owns it. For example, `caliper_desktop_menu_tests` checks the action order and keys with and without the Builder. The test needs no window. Check the native integration on each platform that implements it.
