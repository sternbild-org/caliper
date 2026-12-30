#include "app/pages/landing_navigation.h"

#include <utility>

void LandingNavigation::enter_command() {
    enter_requested_ = true;
    enter_from_command_ = true;
}

void LandingNavigation::clear_enter() {
    enter_requested_ = enter_from_command_ = false;
}

bool LandingNavigation::open_sessions() {
    if (!open_sessions_) return false;
    open_sessions_ = false;
    section_ = Section::sessions;
    return true;
}

bool LandingNavigation::take_live_request() {
    return std::exchange(pending_show_live_, false);
}

bool LandingNavigation::take_run_request() {
    return std::exchange(pending_run_action_, false);
}
