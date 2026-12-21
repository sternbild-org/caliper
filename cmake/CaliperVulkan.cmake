# Vulkan headers and volk must match the SDK used for the device entry
# points. The archive digests pin that pair for desktop and headless builds.
include(FetchContent)
# The headless producer needs only Vulkan headers and the runtime loader.
# The Windows renderer also compiles GLSL for its desktop shaders.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    option(CALIPER_WITH_VULKAN "Build the headless Vulkan compute backend" ON)
endif()
if(WIN32 OR (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CALIPER_WITH_VULKAN))
    set(_VK_TAG "vulkan-sdk-1.3.290.0")
    caliper_declare_archive(vulkan-headers
        URL https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/${_VK_TAG}.tar.gz
        URL_HASH SHA256=5b186e1492d97c44102fe858fb9f222b55524a8b6da940a8795c9e326ae6d722
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    if(WIN32)
        set(VOLK_STATIC_DEFINES VK_USE_PLATFORM_WIN32_KHR)
    endif()
    caliper_declare_archive(volk
        URL https://github.com/zeux/volk/archive/refs/tags/${_VK_TAG}.tar.gz
        URL_HASH SHA256=bb6a6d616c0f2bbd5d180da982a6d92a0948581cec937de69f17883980c6ca06
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(vulkan-headers)
    set(VULKAN_HEADERS_INSTALL_DIR "${vulkan-headers_SOURCE_DIR}" CACHE PATH "" FORCE)
    FetchContent_MakeAvailable(volk)
    set_target_properties(volk PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()
