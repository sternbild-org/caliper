#include <mach/mach.h>

#include <cstddef>

size_t rss_bytes() {
    mach_task_basic_info info{};
    mach_msg_type_number_t n = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&info, &n) == KERN_SUCCESS)
        return (size_t)info.resident_size;
    return 0;
}
