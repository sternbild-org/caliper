# Platform Service Addition

Caliper App selects a desktop service at build time. Each platform implements the same C++ declarations. A caller can use the service without a condition on the operating system.

## Service Interface

Select the lowest layer that can implement the service. For example, a window belongs to `app`, and a system sensor belongs to `core`. See [Layers](system-architecture.md#layers) for the dependencies of each layer.

For a desktop service, put the header in `src/app/platform/`. Declare the result, the owner of each resource and the thread that calls the service. State how the caller detects an unavailable operation. Keep native types in the implementation file.

For example, `background_process.h` declares `has_window_server`. The caller can supply a pointer for a diagnostic. The adapter supplies the text on failure and the caller reports it before GLFW starts. The caller needs no AppKit header.

## Platform Sources

Add a source file for each platform. Use the suffix `_mac`, `_linux` or `_win`. Use `_posix` for an operation that the POSIX platforms share. For example, `process_cpu_posix.cpp` reads the process CPU time on macOS and Linux.

Select the source in CMake. The desktop targets use `_desktop_platform` in the root `CMakeLists.txt`. Link each native library to the target that calls it. Keep code that needs no operating system service in the module that owns the operation.

## Folder Selection

The start screen uses `FolderChooser` for a workspace and for its parent folder. A hidden window waits for the input driver. The Mac adapter opens an `NSOpenPanel` sheet.

On Linux, the adapter starts `/usr/bin/zenity` with the request prompt as the title of the directory dialog. The frame thread checks for the child exit before each draw. The chooser releases the child before it sends the result.

A path selects a folder. An empty path cancels the request. If the native dialog cannot start or fails, the start screen opens its built-in dialog at the original folder.

## Shared Actions

Use one description for an action and its key. For example, `desktop_menu_items.h` supplies the menu order, titles and keys. The AppKit adapter and the shortcut captions read that description. The adapter delivers an action to the existing handler. A change to app state follows the [command path](system-architecture.md#command-path).

## Checks

Build each adapter on its platform. Test the common contract in the module that owns it. For example, `caliper_desktop_menu_tests` checks the action order and keys with and without the Builder. The test needs no window. Check the native integration on each platform that implements it.
