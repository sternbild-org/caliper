// Edit the filter text for the start screen.
// The command bar chooses the hint and acts on Enter and Escape.
#pragma once

#include <string>

// The frame thread owns the command text and the ImGui edit state.
class LandingCommandEditor {
public:
    struct Input {
        bool entered;
        bool escape;
        bool was_active;
    };

    const std::string& text() const { return command_; }
    bool active() const { return command_active_; }
    void request_focus() { focus_command_ = true; }
    Input draw(const char* hint, float field_width);
    void clear();
    void cancel();
    void clear_after_open();

private:
    std::string command_;            // command-line text (searches projects, filters demos and instruments)
    unsigned int command_id_ = 0;    // the command line's ImGuiID, for its edit state
    bool focus_command_ = false;     // ⌘K / Ctrl+K: focus the command line
    bool command_active_ = false;    // the command line is being edited
};
