// Record the start screen observations for one frame.
// The views supply the display text and the final rectangle coordinates.
#pragma once

#include <map>
#include <string>

// The frame thread replaces all observations at the start of the next draw.
class LandingObservations {
public:
    void clear();
    void record(const std::string& name, float x, float y, float width, float height);
    bool item_rect(const std::string& name, float rect[4]) const;
    void set_row_status(const std::string& id, std::string status);
    std::string row_status_text(const std::string& id) const;
    void set_inspector_text(std::string text);
    const std::string& inspector_text() const { return inspector_requires_text_; }

private:
    std::string inspector_requires_text_;
    struct Rect4 { float v[4] = {0, 0, 0, 0}; };
    std::map<std::string, Rect4> item_rects_;
    std::map<std::string, std::string> row_status_;
};
