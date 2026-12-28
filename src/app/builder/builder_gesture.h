// BuilderGesture assigns undo groups and merge keys to edits on the frame thread.
// The pane decides when a gesture starts and ends. Separate edits get separate groups.
#pragma once

#include <string>

namespace caliper_host {

class BuilderGesture {
public:
    explicit BuilderGesture(const std::string& prefix);

    void begin(const std::string& what);
    void end();
    bool active() const { return !gesture_group_.empty(); }
    std::string next_group();
    std::string group();
    std::string merge_key(const std::string& merge) const;

private:
    std::string gesture_group_, gesture_what_;
    int groups_ = 0;
    std::string prefix_;
};

}  // namespace caliper_host
