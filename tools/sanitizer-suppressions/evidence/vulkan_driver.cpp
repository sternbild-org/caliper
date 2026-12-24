// Evidence for "Offscreen Suites with the NVIDIA Driver" in docs/development/testing.md.
//
// The mode `device` starts and stops a Vulkan device. The mode `thread` needs no driver. It starts
// a thread in the way of the NVIDIA driver, which looks up pthread_create in libpthread.so.0 with
// dlvsym. The sanitizer replaces the pthread_create of the executable, thus it does not see this
// thread. ThreadSanitizer has no state for the thread, and the process stops at the first
// allocation of the thread. The crash guard of Caliper installs a SIGSEGV handler. In a process
// with such a handler, the stop is a failed check of the runtime at tsan_interceptors_posix.cpp.
//
// pthread_lookup.cpp is a library that gives the driver the functions of the sanitizer. Its effect
// is the proof that the lookup is the only cause.
//
// Build and run (Linux, the driver of the graphics processor in VK_DRIVER_FILES):
//   clang++ -std=c++17 -fsanitize=thread -g -O1 vulkan_driver.cpp -lvulkan -o driver_tsan
//   clang++ -std=c++17 -fsanitize=address -g -O1 vulkan_driver.cpp -lvulkan -o driver_asan
//   clang++ -shared -fPIC -O1 pthread_lookup.cpp -o pthread_lookup.so
//   ./driver_tsan thread            SEGV on unknown address 0x000000001008
//   ./driver_tsan thread handler    CHECK failed: tsan_interceptors_posix.cpp "((thr->slot)) != (0)"
//   ./driver_tsan device            SEGV on unknown address 0x000000001008, in a driver thread
//   LD_PRELOAD=./pthread_lookup.so ./driver_tsan device    no report
//   ./driver_asan device            five leaks, all below vkCreateInstance
//   VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING=1 ./driver_asan device
//                                   three leaks, all below dbus_bus_register
//   The same with DBUS_SYSTEM_BUS_ADDRESS=unix:path=/dev/null    no report
//
// Two of the leaks are memory that a library of the driver holds in its own variables. The loader
// removes the library in vkDestroyInstance, and the memory then has no owner. The other three are
// one message of the system bus that the driver does not release.
//
// Results on Ubuntu 24.04 arm64 with the driver 580.159.03, 23 December 2026, three runs of each
// with Clang 18.1.3 and GCC 13.3: as listed. The runtime of GCC needs `setarch -R` before the command.
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <pthread.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

// The code of a driver has no instrumentation.
#ifdef __clang__
__attribute__((disable_sanitizer_instrumentation))
#else
__attribute__((no_sanitize_thread))
#endif
static void* allocate(void*) {
    void* volatile memory = calloc(1, 64);  // volatile: the compiler must keep the call
    free(memory);
    return nullptr;
}

static int thread() {
    void* library = dlopen("libpthread.so.0", RTLD_NOW);
    auto create = (decltype(&pthread_create))dlvsym(library, "pthread_create", "GLIBC_2.17");
    auto join = (decltype(&pthread_join))dlvsym(library, "pthread_join", "GLIBC_2.17");
    pthread_t worker;
    if (!create || !join || create(&worker, nullptr, allocate, nullptr)) return 1;
    return join(worker, nullptr);
}

static void check(VkResult result) {
    if (result == VK_SUCCESS) return;
    fprintf(stderr, "Vulkan result %d\n", int(result));
    exit(1);
}

static int device() {
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    VkInstance instance;
    check(vkCreateInstance(&info, nullptr, &instance));
    uint32_t count = 1;
    VkPhysicalDevice gpu;
    check(vkEnumeratePhysicalDevices(instance, &count, &gpu));
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(gpu, &properties);
    puts(properties.deviceName);
    const float priority = 1;
    VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue.queueCount = 1;
    queue.pQueuePriorities = &priority;
    VkDeviceCreateInfo create{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    create.queueCreateInfoCount = 1;
    create.pQueueCreateInfos = &queue;
    VkDevice made;
    check(vkCreateDevice(gpu, &create, nullptr, &made));
    vkDestroyDevice(made, nullptr);
    vkDestroyInstance(instance, nullptr);
    return 0;
}

int main(int argc, char** argv) {
    const char* mode = argc > 1 ? argv[1] : "";
    if (argc > 2 && !strcmp(argv[2], "handler")) signal(SIGSEGV, [](int) { _exit(3); });
    int result = 2;
    if (!strcmp(mode, "thread")) result = thread();
    else if (!strcmp(mode, "device")) result = device();
    else fprintf(stderr, "usage: vulkan_driver thread [handler] | device\n");
    if (!result) puts("complete");
    return result;
}
