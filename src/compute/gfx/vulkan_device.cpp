#include "compute/gfx/vulkan_surface.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace caliper_gfx {
namespace {

constexpr auto kHost = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
constexpr auto kCoherent = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

bool fail(std::string* error, const char* why, VkResult result = VK_SUCCESS) {
    if (error) {
        *error = why;
        if (result != VK_SUCCESS) *error += " (VkResult " + std::to_string(result) + ")";
    }
    return false;
}

VKAPI_ATTR VkBool32 VKAPI_CALL report(VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT,
                                      const VkDebugUtilsMessengerCallbackDataEXT* data, void* context) {
    static_cast<std::atomic<unsigned>*>(context)->fetch_add(1, std::memory_order_relaxed);
    std::fprintf(stderr, "%s\n", data->pMessage);
    return VK_FALSE;
}

// A driver that does not load is absent from the list of devices. The loader gives the reason only while it makes
// the instance.
VKAPI_ATTR VkBool32 VKAPI_CALL keep_first(VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT,
                                          const VkDebugUtilsMessengerCallbackDataEXT* data, void* context) {
    auto& text = *static_cast<std::string*>(context);
    if (text.empty()) text = data->pMessage;
    return VK_FALSE;
}

// An instance that has not given a device yet. Vulkan calls the messengers of its creation again at its end, thus
// their data has the same owner.
struct PendingInstance {
    VkInstance handle = VK_NULL_HANDLE;
    std::string driver_error;
    std::shared_ptr<std::atomic<unsigned>> validation_messages;
    ~PendingInstance() { if (handle) vkDestroyInstance(handle, nullptr); }
};

}  // namespace

VulkanDevice::~VulkanDevice() {
    if (device) vk.vkDestroyDevice(device, nullptr);
    if (messenger_) destroy_messenger_(instance, messenger_, nullptr);
}

std::shared_ptr<VulkanDevice> make_vulkan_device(const std::array<uint8_t, VK_UUID_SIZE>& uuid,
                                                 std::string* error, bool validation) {
    return make_vulkan_device(uuid, error, validation, nullptr);
}

std::shared_ptr<VulkanDevice> make_vulkan_device(const std::array<uint8_t, VK_UUID_SIZE>& uuid,
                                                 std::string* error, bool validation, VulkanSurface* display) {
    // This version of volk loads instance functions into global variables. Serialize
    // that step and retain the entry points that a device needs after creation.
    static std::mutex loader;
    std::lock_guard<std::mutex> lock(loader);
    static const VkResult loaded = volkInitialize();
    auto reject = [error](const char* why, VkResult result = VK_SUCCESS) -> std::shared_ptr<VulkanDevice> {
        fail(error, why, result);
        return {};
    };
    if (loaded != VK_SUCCESS || volkGetInstanceVersion() < VK_API_VERSION_1_1)
        return reject("Caliper needs a Vulkan 1.1 loader.", loaded);

    // The loader unloads a driver with its last instance, and the NVIDIA driver cannot load again without limit.
    // Thus the process keeps each instance that gave a device, one for each set of extensions and layers.
    static auto& kept = *new std::map<std::vector<std::string>, VkInstance>;
    PendingInstance pending;   // ends after the device and its messenger
    auto d = std::make_shared<VulkanDevice>();
    pending.validation_messages = d->validation_messages;
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "Caliper";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo instance{};
    instance.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instance.pApplicationInfo = &app;
    const char* layer = "VK_LAYER_KHRONOS_validation";
    std::vector<const char*> names;
    if (display && display->window) {
        if (!display->create || !display->count || !display->extensions)
            return reject("Vulkan needs the window surface extensions and creation callback.");
        names.assign(display->extensions, display->extensions + display->count);
    }
    names.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    std::vector<std::string> set(names.begin(), names.end());
    VkDebugUtilsMessengerCreateInfoEXT loading{};
    loading.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    loading.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    loading.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT;
    loading.pfnUserCallback = keep_first;
    loading.pUserData = &pending.driver_error;
    instance.pNext = &loading;
    VkDebugUtilsMessengerCreateInfoEXT callback{};
    if (validation) {
        callback.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        callback.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                   VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        callback.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                               VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                               VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        callback.pfnUserCallback = report;
        callback.pUserData = d->validation_messages.get();
        loading.pNext = &callback;
        instance.enabledLayerCount = 1;
        instance.ppEnabledLayerNames = &layer;
        set.emplace_back(layer);
    }
    instance.enabledExtensionCount = static_cast<uint32_t>(names.size());
    instance.ppEnabledExtensionNames = names.data();
    auto no_device = [&](const char* why, VkResult result = VK_SUCCESS) {
        if (pending.driver_error.empty()) return reject(why, result);
        const std::string text = "No loaded Vulkan driver gives the CUDA device. The Vulkan loader reports: ";
        return reject((text + pending.driver_error).c_str());
    };
    VkResult r = VK_SUCCESS;
    if (const auto found = kept.find(set); found != kept.end()) {
        d->instance = found->second;
    } else {
        r = vkCreateInstance(&instance, nullptr, &pending.handle);
        if (r == VK_ERROR_INCOMPATIBLE_DRIVER) return no_device("Vulkan found no driver.", r);
        if (r != VK_SUCCESS) return reject("Vulkan could not create the instance.", r);
        d->instance = pending.handle;
    }
    volkLoadInstanceOnly(d->instance);
    d->external_properties_ = vkGetPhysicalDeviceExternalBufferProperties;
    if (validation) {
        d->destroy_messenger_ = vkDestroyDebugUtilsMessengerEXT;
        if (!vkCreateDebugUtilsMessengerEXT || !d->destroy_messenger_)
            return reject("The Vulkan validation callback is unavailable.");
        r = vkCreateDebugUtilsMessengerEXT(d->instance, &callback, nullptr, &d->messenger_);
        if (r != VK_SUCCESS) return reject("Vulkan could not start validation.", r);
    }

    // The renderer takes ownership only after the device and queue are ready.
    struct PendingSurface {
        VkInstance instance;
        VkSurfaceKHR handle = VK_NULL_HANDLE;
        ~PendingSurface() { if (handle) vkDestroySurfaceKHR(instance, handle, nullptr); }
    } surface{d->instance};
    if (display && display->window) {
        r = display->create(d->instance, display->window, &surface.handle);
        if (r != VK_SUCCESS) return reject("Vulkan could not create the window surface.", r);
    }

    uint32_t n = 0;
    r = vkEnumeratePhysicalDevices(d->instance, &n, nullptr);
    if (r != VK_SUCCESS || !n) return no_device("Vulkan found no physical device.", r);
    std::vector<VkPhysicalDevice> devices(n);
    r = vkEnumeratePhysicalDevices(d->instance, &n, devices.data());
    if (r != VK_SUCCESS) return reject("Vulkan could not enumerate physical devices.", r);
    for (uint32_t i = 0; i < n; ++i) {
        VkPhysicalDeviceIDProperties id{};
        id.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
        VkPhysicalDeviceProperties2 props{};
        props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        props.pNext = &id;
        vkGetPhysicalDeviceProperties2(devices[i], &props);
        if (std::memcmp(id.deviceUUID, uuid.data(), uuid.size()) != 0) continue;
        d->physical = devices[i];
        d->uuid = uuid;
        d->properties = props.properties;
        break;
    }
    if (!d->physical) return no_device("No Vulkan device matches the CUDA device UUID.");
    if (pending.handle) kept.emplace(std::move(set), std::exchange(pending.handle, VK_NULL_HANDLE));
    if (d->properties.apiVersion < VK_API_VERSION_1_1)
        return reject("The matched CUDA device needs Vulkan 1.1.");
    const char* host = VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME;
    r = vkEnumerateDeviceExtensionProperties(d->physical, nullptr, &n, nullptr);
    if (r != VK_SUCCESS) return reject("Vulkan could not count device extensions.", r);
    std::vector<VkExtensionProperties> extensions(n);
    r = vkEnumerateDeviceExtensionProperties(d->physical, nullptr, &n, extensions.data());
    if (r != VK_SUCCESS) return reject("Vulkan could not enumerate device extensions.", r);
    const auto supports = [&](const char* name) {
        for (uint32_t i = 0; i < n; ++i)
            if (!std::strcmp(extensions[i].extensionName, name)) return true;
        return false;
    };
    if (!supports(host)) return reject("The matched device lacks VK_EXT_external_memory_host.");
    std::vector<const char*> enabled{host};
    d->external_fd = supports(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME) &&
                     supports(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
    if (d->external_fd) {
        enabled.push_back(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
        enabled.push_back(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
    }
    VkPhysicalDeviceTimelineSemaphoreFeatures timeline{};
    timeline.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES;
    if (supports(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2 query{};
        query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        query.pNext = &timeline;
        vkGetPhysicalDeviceFeatures2(d->physical, &query);
        d->timeline = timeline.timelineSemaphore;
    }
    if (d->timeline) enabled.push_back(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
    if (surface.handle) {
        if (!supports(VK_KHR_SWAPCHAIN_EXTENSION_NAME))
            return reject("The matched device lacks VK_KHR_swapchain.");
        enabled.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }
    VkPhysicalDeviceExternalMemoryHostPropertiesEXT alignment{};
    alignment.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT;
    VkPhysicalDeviceProperties2 props{};
    props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    props.pNext = &alignment;
    vkGetPhysicalDeviceProperties2(d->physical, &props);
    d->host_alignment = alignment.minImportedHostPointerAlignment;
    if (!d->host_alignment) return reject("Vulkan reported no host allocation alignment.");
    vkGetPhysicalDeviceMemoryProperties(d->physical, &d->memory_);
    vkGetPhysicalDeviceQueueFamilyProperties(d->physical, &n, nullptr);
    std::vector<VkQueueFamilyProperties> families(n);
    vkGetPhysicalDeviceQueueFamilyProperties(d->physical, &n, families.data());
    VkQueueFlags required = VK_QUEUE_COMPUTE_BIT;
    if (display) required |= VK_QUEUE_GRAPHICS_BIT;
    for (; d->family < n; ++d->family) {
        if ((families[d->family].queueFlags & required) != required) continue;
        if (!surface.handle) break;
        VkBool32 present = VK_FALSE;
        r = vkGetPhysicalDeviceSurfaceSupportKHR(d->physical, d->family, surface.handle, &present);
        if (r != VK_SUCCESS) return reject("Vulkan could not query presentation support.", r);
        if (present) break;
    }
    if (d->family == n)
        return reject(display ? "No Vulkan queue supports all required graphics and compute operations."
                              : "The matched Vulkan device has no compute queue.");
    d->timestamp_bits = families[d->family].timestampValidBits;
    const float priority = 1;
    VkDeviceQueueCreateInfo queue{};
    queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue.queueFamilyIndex = d->family;
    queue.queueCount = 1;
    queue.pQueuePriorities = &priority;
    VkDeviceCreateInfo create{};
    create.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    create.pNext = d->timeline ? &timeline : nullptr;
    create.queueCreateInfoCount = 1;
    create.pQueueCreateInfos = &queue;
    create.enabledExtensionCount = static_cast<uint32_t>(enabled.size());
    create.ppEnabledExtensionNames = enabled.data();
    VkPhysicalDeviceFeatures features{};
    if (display) {
        VkPhysicalDeviceFeatures available{};
        vkGetPhysicalDeviceFeatures(d->physical, &available);
        features.independentBlend = available.independentBlend;
        features.fragmentStoresAndAtomics = available.fragmentStoresAndAtomics;
        features.shaderStorageImageExtendedFormats = available.shaderStorageImageExtendedFormats;
        create.pEnabledFeatures = &features;
    }
    r = vkCreateDevice(d->physical, &create, nullptr, &d->device);
    if (r != VK_SUCCESS) return reject("Vulkan could not create the matched compute device.", r);
    volkLoadDeviceTable(&d->vk, d->device);
    if (!d->vk.vkGetMemoryHostPointerPropertiesEXT)
        return reject("Vulkan could not load the external memory query.");
    d->vk.vkGetDeviceQueue(d->device, d->family, 0, &d->queue);
    if (display) display->surface = std::exchange(surface.handle, VK_NULL_HANDLE);
    return d;
}

VulkanBuffer::VulkanBuffer(VulkanBuffer&& other) noexcept {
    *this = std::move(other);
}

VulkanBuffer& VulkanBuffer::operator=(VulkanBuffer&& other) noexcept {
    std::swap(device_, other.device_);
    std::swap(buffer, other.buffer);
    std::swap(memory, other.memory);
    std::swap(mapped, other.mapped);
    std::swap(size, other.size);
    owner_.swap(other.owner_);
    return *this;
}

VulkanBuffer::~VulkanBuffer() {
    if (!device_) return;
    auto& vk = device_->vk;
    if (mapped && !owner_) vk.vkUnmapMemory(device_->device, memory);
    if (buffer) vk.vkDestroyBuffer(device_->device, buffer, nullptr);
    if (memory) vk.vkFreeMemory(device_->device, memory, nullptr);
}

bool VulkanDevice::allocate(VulkanBuffer& out, VkDeviceSize bytes, VkBufferUsageFlags usage, std::string* error) {
    return make_buffer(out, bytes, usage, nullptr, error);
}

bool VulkanDevice::import_host(VulkanBuffer& out, const ExternalMemory& ext, std::string* error) {
    if (ext.kind != ExternalKind::HostMemory || !ext.owner || !ext.handle || ext.transient)
        return fail(error, "Vulkan needs a retained host allocation.");
    if (!ext.size || reinterpret_cast<uintptr_t>(ext.handle) % host_alignment || ext.size % host_alignment)
        return fail(error, "The CPU address and allocation size must meet the Vulkan import alignment.");
    if (ext.usage != kStorage) return fail(error, "The Vulkan device imports only storage buffers.");
    return make_buffer(out, ext.size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &ext, error);
}

uint32_t VulkanDevice::memory_type(uint32_t types, VkMemoryPropertyFlags wanted) const {
    for (uint32_t i = 0; i < memory_.memoryTypeCount; ++i)
        if ((types & (1u << i)) && (memory_.memoryTypes[i].propertyFlags & wanted) == wanted) return i;
    return VK_MAX_MEMORY_TYPES;
}

bool VulkanDevice::make_buffer(VulkanBuffer& out, VkDeviceSize bytes, VkBufferUsageFlags usage,
                               const ExternalMemory* ext, std::string* error) {
    VkExternalMemoryBufferCreateInfo external{};
    external.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO;
    external.handleTypes = kHost;
    if (ext) {
        VkPhysicalDeviceExternalBufferInfo query{};
        query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO;
        query.usage = usage;
        query.handleType = kHost;
        VkExternalBufferProperties result{};
        result.sType = VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES;
        external_properties_(physical, &query, &result);
        const auto& p = result.externalMemoryProperties;
        if (!(p.compatibleHandleTypes & kHost) || !(p.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) ||
            (p.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT))
            return fail(error, "The Vulkan device cannot import host storage for this usage.");
    }
    VulkanBuffer b;
    b.device_ = this;
    b.size = bytes;
    VkBufferCreateInfo desc{};
    desc.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    desc.pNext = ext ? &external : nullptr;
    desc.size = bytes;
    desc.usage = usage;
    desc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkResult r = vk.vkCreateBuffer(device, &desc, nullptr, &b.buffer);
    if (r != VK_SUCCESS) return fail(error, "Vulkan could not create the buffer.", r);
    VkMemoryDedicatedRequirements dedicated{};
    dedicated.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS;
    VkMemoryRequirements2 req{};
    req.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2;
    req.pNext = &dedicated;
    VkBufferMemoryRequirementsInfo2 query{};
    query.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2;
    query.buffer = b.buffer;
    vk.vkGetBufferMemoryRequirements2(device, &query, &req);
    VkMemoryAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.memoryRequirements.size;
    uint32_t types = req.memoryRequirements.memoryTypeBits;
    VkImportMemoryHostPointerInfoEXT host{};
    VkMemoryDedicatedAllocateInfo single{};
    if (ext) {
        if (dedicated.requiresDedicatedAllocation || alloc.allocationSize > ext->size)
            return fail(error, "Vulkan needs a dedicated allocation or more bytes than this mapping supplies.");
        VkMemoryHostPointerPropertiesEXT p{};
        p.sType = VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT;
        r = vk.vkGetMemoryHostPointerPropertiesEXT(device, kHost, ext->handle, &p);
        if (r != VK_SUCCESS) return fail(error, "Vulkan refused this host pointer.", r);
        types &= p.memoryTypeBits;
        host.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT;
        host.handleType = kHost;
        host.pHostPointer = ext->handle;
        alloc.pNext = &host;
        alloc.allocationSize = ext->size;
        b.owner_ = ext->owner;
    } else if (dedicated.requiresDedicatedAllocation) {
        single.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
        single.buffer = b.buffer;
        alloc.pNext = &single;
    }
    alloc.memoryTypeIndex = memory_type(types, kCoherent);
    if (alloc.memoryTypeIndex == VK_MAX_MEMORY_TYPES)
        return fail(error, "No coherent host-visible memory type fits the buffer.");
    r = vk.vkAllocateMemory(device, &alloc, nullptr, &b.memory);
    if (r != VK_SUCCESS) return fail(error, "Vulkan could not allocate buffer memory.", r);
    r = vk.vkBindBufferMemory(device, b.buffer, b.memory, 0);
    if (r != VK_SUCCESS) return fail(error, "Vulkan could not bind buffer memory.", r);
    if (ext) {
        b.mapped = ext->handle;
    } else {
        r = vk.vkMapMemory(device, b.memory, 0, bytes, 0, &b.mapped);
        if (r != VK_SUCCESS) return fail(error, "Vulkan could not map the buffer.", r);
        std::memset(b.mapped, 0, bytes);
    }
    out = std::move(b);
    return true;
}

}  // namespace caliper_gfx
