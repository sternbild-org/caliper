// Resolve the save prompt for a window close request.
// CaliperApp owns the state. The frame thread handles errors within the app.
#pragma once

    void request_window_close() {
        glfwSetWindowShouldClose(window_, GLFW_TRUE);
        on_close_request();
    }

    // The window's close request (its close button, ⌘W, ⌘Q, the input driver's
    // `close`), which GLFW makes after it has set the close flag: with unsaved
    // changes in the open blueprint it asks first, and the window closes after
    // Save or Don't Save. While the session's worker runs a command the open
    // blueprint cannot be read, so the close waits for the command, saying so with
    // Cancel, and then asks if there is anything to save (save_prompt.h,
    // hold_close). A hidden app's SIGTERM, CALIPER_EXIT_AFTER and the
    // driver's `quit` set the flag without a request and never ask.
    void on_close_request() {
        if (quit_confirmed_) return;
        if (save_prompt_.hold_close(*session_, [this] {
                quit_confirmed_ = true;
                glfwSetWindowShouldClose(window_, GLFW_TRUE);
            }))
            glfwSetWindowShouldClose(window_, GLFW_FALSE);
    }
