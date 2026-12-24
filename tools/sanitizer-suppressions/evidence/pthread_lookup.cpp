// A library to preload into a sanitizer build that starts the NVIDIA driver on Linux.
// vulkan_driver.cpp gives the reason and the proof.
//
// The driver looks up each pthread function by its version in libpthread.so.0. This dlvsym answers
// with the function that the executable exports, which is the one of the sanitizer. The sanitizer
// calls dlvsym with RTLD_NEXT during its own start, and that lookup must find the C library. The
// code before that lookup calls no function that a sanitizer replaces, such as strncmp.
#include <dlfcn.h>

static bool pthread_name(const char* name) {
    const char* prefix = "pthread_";
    while (*prefix && *prefix == *name) ++prefix, ++name;
    return !*prefix;
}

extern "C" void* dlvsym(void* handle, const char* name, const char* version) {
    if (handle != RTLD_NEXT && handle != RTLD_DEFAULT && pthread_name(name))
        if (void* found = dlsym(RTLD_DEFAULT, name)) return found;
    static decltype(&dlvsym) next;
    if (!next) next = (decltype(next))dlsym(RTLD_NEXT, "dlvsym");
    return next(handle, name, version);
}
