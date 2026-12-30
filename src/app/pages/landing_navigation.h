// Keep section changes and navigation requests in frame order.
// The screen dispatches actions and each list owns its selection.
#pragma once

// The frame thread keeps navigation requests until the screen consumes them.
class LandingNavigation {
public:
    // The rail's sections, in rail order.
    enum class Section { projects, demos, instruments, sessions };

    Section section() const { return section_; }
    void show(Section section) { section_ = section; }
    int step() const { return select_step_; }
    void add_step(int step) { select_step_ += step; }
    void clear_step() { select_step_ = 0; }
    bool scroll_requested() const { return scroll_to_selected_; }
    void request_scroll() { scroll_to_selected_ = true; }
    void clear_scroll() { scroll_to_selected_ = false; }

    bool enter_requested() const { return enter_requested_; }
    void request_enter() { enter_requested_ = true; }
    void enter_command();
    void clear_enter();

    void request_sessions() { open_sessions_ = true; }
    void request_live() { pending_show_live_ = true; }
    void request_run() { pending_run_action_ = true; }
    bool open_sessions();
    bool take_live_request();
    bool take_run_request();

private:
    Section section_ = Section::projects;
    int select_step_ = 0;            // ↑ ↓ buttons: rows to move this frame
    bool scroll_to_selected_ = false;  // keyboard moved the selection
    bool enter_requested_ = false;   // Enter on the command line or a list
    bool enter_from_command_ = false;
    bool open_sessions_ = false;     // F4 or its action: show Sessions after the frame
    bool pending_show_live_ = false; // F5 / Live page: the live page after the frame
    bool pending_run_action_ = false;
};
