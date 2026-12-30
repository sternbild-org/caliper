// Read the host facts on the frame thread in display order.
#include "app/pages/host_status_items.h"

#include "core/platform/device_query.h"
#include "runtime/ui/window_bars.h"

#include <utility>

namespace {
std::function<std::string()>& host_status_note() {
    static std::function<std::string()> note;
    return note;
}
}  // namespace

void set_host_status_note(std::function<std::string()> note) { host_status_note() = std::move(note); }

namespace {
std::function<std::string()>& host_status_flag() {
    static std::function<std::string()> flag;
    return flag;
}
}  // namespace

void set_host_status_flag(std::function<std::string()> flag) { host_status_flag() = std::move(flag); }

std::vector<caliper_ui::StatusItem> host_status_items(const char* renderer_name) {
    using caliper_ui::StatusFact;
    std::vector<caliper_ui::StatusItem> items = {caliper_ui::renderer_item(renderer_name ? renderer_name : ""),
                                                 {StatusFact::device, caliper_host::device_info().name}};
    if (host_status_flag())
        if (const std::string flag = host_status_flag()(); !flag.empty())
            items.push_back(caliper_ui::allow_all_item(flag));
    if (host_status_note())
        if (const std::string note = host_status_note()(); !note.empty()) items.push_back({StatusFact::address, note});
    return items;
}
