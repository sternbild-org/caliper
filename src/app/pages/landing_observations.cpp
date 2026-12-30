#include "app/pages/landing_observations.h"

#include <utility>

void LandingObservations::clear() {
    item_rects_.clear();
    row_status_.clear();
    inspector_requires_text_.clear();
}

void LandingObservations::record(const std::string& name, float x, float y, float width, float height) {
    item_rects_[name] = Rect4{{x, y, width, height}};
}

bool LandingObservations::item_rect(const std::string& name, float rect[4]) const {
    const auto it = item_rects_.find(name);
    if (it == item_rects_.end()) return false;
    for (int i = 0; i < 4; ++i) rect[i] = it->second.v[i];
    return true;
}

void LandingObservations::set_row_status(const std::string& id, std::string status) {
    row_status_[id] = std::move(status);
}

std::string LandingObservations::row_status_text(const std::string& id) const {
    const auto it = row_status_.find(id);
    return it == row_status_.end() ? "" : it->second;
}

void LandingObservations::set_inspector_text(std::string text) {
    inspector_requires_text_ = std::move(text);
}
