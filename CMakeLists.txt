cmake_minimum_required(VERSION 3.20...4.2)
# Every Apple binary is built for macOS 14.0 (Sonoma) or later; it must be set
# before project(). cmake/CaliperMacOSTarget.cmake says why 14.0.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/CaliperMacOSTarget.cmake)
project(caliper CXX C)

if(APPLE)
    enable_language(OBJC OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# The project uses no C++ modules. Clang does not need clang-scan-deps.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# Suppress CLion compiler info warnings
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Use all available cores for building
include(ProcessorCount)
ProcessorCount(N)
if(NOT N EQUAL 0)
    set(CMAKE_BUILD_PARALLEL_LEVEL ${N})
    message(STATUS "Building with ${N} parallel jobs")
endif()

# ============================================================================
# Build Options (PyTorch-style)
# ============================================================================

# Dynamic CRT so host + instrument DLLs share one heap (docs/development/compatibility-and-epochs.md). DuckDB
# under /MD is unverified until the first Windows session — CALIPER_STATIC_CRT
# is the escape hatch if it breaks.
option(CALIPER_STATIC_CRT "Use static MSVC runtime (/MT) — pre-D7 behavior" OFF)
if(CALIPER_STATIC_CRT)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

# MSVC reports C1128 when a translation unit needs more sections than the default
# object format holds. /bigobj selects the format that has room for them.
if(MSVC)
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/bigobj>)
endif()

set(BUILD_SHARED_LIBS OFF)

# CUDA enabled
option(USE_CUDA "Build with CUDA support" ON)

if(USE_CUDA)
    find_package(CUDAToolkit QUIET)
    if(CUDAToolkit_FOUND)
        set(CMAKE_CUDA_FLAGS "${CMAKE_CUDA_FLAGS} -allow-unsupported-compiler")

        if(NOT TARGET CUDA::nvToolsExt)
            add_library(CUDA::nvToolsExt INTERFACE IMPORTED)
        endif()

        message(STATUS "CUDA support: ENABLED (CUDA ${CUDAToolkit_VERSION})")
    else()
        message(WARNING "USE_CUDA is ON but no CUDA toolkit found — falling back to CPU")
        set(USE_CUDA OFF)
    endif()
endif()
if(NOT USE_CUDA)
    message(STATUS "CUDA support: DISABLED (CPU/MPS only)")
endif()

# Auto-enable MPS on macOS if Metal compiler is available
if(APPLE)
    execute_process(
        COMMAND xcrun --find metal
        RESULT_VARIABLE METAL_FOUND
        OUTPUT_QUIET ERROR_QUIET
    )
    if(METAL_FOUND EQUAL 0)
        option(USE_MPS "Build with MPS (Metal Performance Shaders) support for Apple Silicon" ON)
    else()
        option(USE_MPS "Build with MPS (Metal Performance Shaders) support for Apple Silicon" OFF)
        message(STATUS "Metal compiler not found. MPS support disabled.")
    endif()
else()
    option(USE_MPS "Build with MPS (Metal Performance Shaders) support for Apple Silicon" OFF)
endif()

option(BUILD_TESTS "Build tests" OFF)

# ---- Python-entry-point spike (caliper-python) ------------------------------
# libcaliper (core + Metal renderer + embed ABI) never includes a torch header:
# its renderers consume raw MTLBuffer / CUDA pointers through CaliperTensor, and
# only INSTRUMENTS (and the instrument-side adapter tests) link libtorch. These
# options make that boundary buildable: OFF skips the libtorch download/find_package
# and every torch-linking target, so one process can host libcaliper next to
# Python's own PyTorch installation.
option(CALIPER_WITH_TORCH   "Resolve and link LibTorch for torch instruments and adapter tests" ON)
# The core build compiles no instruments. ON also builds the example instruments
# (examples/hello_world and, with libtorch, examples/mnist) here,
# through the same caliper_add_instrument() that builds them against the installed SDK.
option(CALIPER_BUILD_INSTRUMENTS "Also build the example instruments in the core build" OFF)
option(CALIPER_BUILD_VIEWER "Build the caliper-viewer live-viewer process" ON)
option(CALIPER_BUILD_EXAMPLES "Build the embedder example (examples/embed_host)" ON)
option(CALIPER_BUILD_PYTHON  "Build the caliper Python extension (sdk/python/, nanobind)" OFF)
# The sanitizer script sets this factor to 4 for the waits in tests/support/test_wait.h.
set(CALIPER_TEST_TIMEOUT_SCALE 1 CACHE STRING "Factor for waits inside tests (sanitizer builds)")
if(NOT CALIPER_TEST_TIMEOUT_SCALE MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "CALIPER_TEST_TIMEOUT_SCALE must be a positive integer, not '${CALIPER_TEST_TIMEOUT_SCALE}'")
endif()
option(CALIPER_PACKAGE_BUILD "Omit local source and build-tree fallback paths for distributable packages" OFF)
# The builder (src/core, design/builder-overview.md): the blueprint, catalog,
# command, loaders, ACP, session, MCP and agent libraries, caliper-mcp,
# caliper-acp-harness, caliper-builder-host and their tests. ON also links
# DuckDB's json extension into the host's DuckDB, for the loaders' JSON and
# JSONL readers (cmake/Dependencies.cmake). It is OFF by default on Windows:
# its sources have not been compiled with MSVC yet, and the Windows CI lane
# builds every target and runs every test, so a Windows session turns it on
# with -DCALIPER_WITH_BUILDER=ON and fixes what fails there.
if(WIN32)
    set(_caliper_builder_default OFF)
else()
    set(_caliper_builder_default ON)
endif()
option(CALIPER_WITH_BUILDER "Build the builder libraries, tools and tests (src/core)" ${_caliper_builder_default})
if(CALIPER_BUILD_INSTRUMENTS AND NOT CALIPER_WITH_TORCH)
    message(STATUS "CALIPER_WITH_TORCH=OFF: skipping examples/mnist; building torch-free example instruments only")
endif()

# ============================================================================
# Include Dependencies (PyTorch-style architecture)
# ============================================================================

# Definitions that change how ImGui, ImPlot or ImPlot3D are compiled. The
# host's imgui target and every instrument's caliper::ui_stack get the same list,
# and it is an input of the UI-stack hash (cmake/CaliperUiStack.cmake).
set(CALIPER_IMGUI_USER_CONFIG caliper_imgui_config.h)
set(CALIPER_UI_STACK_DEFINITIONS "IMGUI_USER_CONFIG=<${CALIPER_IMGUI_USER_CONFIG}>")

# This file handles all third-party dependencies
# A normal build produces the app. A lower ceiling omits every target
# above it, so a missing dependency fails during configuration or linking.
set(CALIPER_TOP_LAYER app CACHE STRING "Highest layer to build")
set(_layers protocol compute core gpu runtime agent cli app)
set_property(CACHE CALIPER_TOP_LAYER PROPERTY STRINGS ${_layers})
if(NOT CALIPER_TOP_LAYER IN_LIST _layers)
    message(FATAL_ERROR "Unknown Caliper layer: ${CALIPER_TOP_LAYER}")
endif()
foreach(layer IN LISTS _layers)
    set(CALIPER_BUILD_${layer} ON)
    if(layer STREQUAL CALIPER_TOP_LAYER)
        break()
    endif()
endforeach()
# The wire and sender builds need no window system or store.
if(NOT CALIPER_BUILD_core)
    set(CALIPER_DEPENDENCIES_DECLARATIONS_ONLY ON)
endif()
include(cmake/Dependencies.cmake)
# A sender build on Linux can also build the Vulkan backend. It needs no desktop shaders.
if(CALIPER_BUILD_compute AND NOT CALIPER_BUILD_core)
    caliper_fetch_vulkan()
    # The instrument wrappers set the three current contexts even in a
    # fixture host. They need the libraries without any platform backend.
    if(BUILD_TESTS)
        set(THIRD_PARTY_DIR "${PROJECT_SOURCE_DIR}/third_party")
        include(cmake/CaliperPlots.cmake)
    endif()
    # The torch adapter needs the host package, absent from a sender build.
    set(CALIPER_WITH_TORCH OFF)
endif()
# The factor for tests/support/test_wait.h. It comes after the dependencies, thus no third-party target gets it.
if(NOT CALIPER_TEST_TIMEOUT_SCALE EQUAL 1)
    add_compile_definitions(CALIPER_TEST_TIMEOUT_SCALE=${CALIPER_TEST_TIMEOUT_SCALE})
endif()

if(BUILD_TESTS)
    enable_testing()
    include(cmake/HeadlessTests.cmake)
    include(cmake/CaliperModuleTests.cmake)
endif()
add_subdirectory(src/protocol)
if(CALIPER_TOP_LAYER STREQUAL "protocol")
    return()
endif()

# ============================================================================
# Caliper SDK (installable package, in-tree source)
# ============================================================================

# `cmake --install <build> --prefix <prefix> --component sdk` installs the
# caliper-sdk package that instruments outside this repository build against with
# find_package(caliper-sdk CONFIG): caliper::sdk, caliper::ui_stack,
# caliper::sdk_testing and caliper_add_instrument() (sdk/instrument/cmake/caliper-sdk-config.cmake
# lists what each holds). The core build uses the same targets and function.

# A component install must supply the headers, sources and metadata together.
set(CALIPER_SDK_COMPONENT sdk)
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/caliper_names.gen.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/caliper_versions.gen.cmake")

# The host's libtorch. The package records its version and location, and
# caliper_add_instrument(... TORCH) links exactly that libtorch.
if(CALIPER_WITH_TORCH)
    set(CALIPER_TORCH_VERSION "${Torch_VERSION}")
    set(CALIPER_TORCH_DIR "${LIBTORCH_DIR}")
else()
    set(CALIPER_TORCH_VERSION "")
    set(CALIPER_TORCH_DIR "")
endif()

add_library(caliper_sdk INTERFACE)
add_library(caliper::sdk ALIAS caliper_sdk)
include(sdk/instrument/adapters.cmake)
target_include_directories(caliper_sdk INTERFACE
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/sdk/instrument/include>
    $<INSTALL_INTERFACE:include>
)

# doctest backs the tests here and ships in the package for an instrument's own
# tests (declared and fetched in cmake/Dependencies.cmake).
caliper_fetch_doctest()

# Fixture host for TDD of instruments and the sugar, plus doctest.
add_library(caliper_sdk_testing INTERFACE)
add_library(caliper::sdk_testing ALIAS caliper_sdk_testing)
target_include_directories(caliper_sdk_testing INTERFACE
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/sdk/instrument/testing>
    $<INSTALL_INTERFACE:include/caliper-testing>)
target_link_libraries(caliper_sdk_testing INTERFACE
    caliper::sdk $<BUILD_INTERFACE:doctest::doctest>)

if(BUILD_TESTS)
    caliper_module_tests(instrument SOURCES
        sdk/instrument/tests/test_abi.cpp tests/install/abi_c_check.c
        sdk/instrument/tests/test_sugar.cpp sdk/instrument/tests/test_sugar_services.cpp
        sdk/instrument/tests/test_alloc_registry.cpp sdk/instrument/tests/test_obj.cpp
        LIBS caliper::sdk_testing implot implot3d)
endif()

include(src/compute/targets.cmake)

# The public embed wrapper needs a runtime. The sender works on its own.
if(NOT CALIPER_BUILD_core)
    add_subdirectory(sdk/cpp cpp)
    if(CALIPER_BUILD_PYTHON)
        include(cmake/CaliperPython.cmake)
    endif()
    return()
endif()

# CALIPER_UI_STACK_HASH, and the install rules for the pinned UI-stack sources.
include(cmake/CaliperUiStack.cmake)

# UI stack: the pinned ImGui, ImPlot, ImPlot3D and ImGuiFileDialog, without
# any backend. Here it is the host's own libraries; the installed package
# builds the same sources inside the instrument's build (sdk/instrument/cmake/caliper-ui-stack.cmake).
add_library(caliper_ui_stack INTERFACE)
add_library(caliper::ui_stack ALIAS caliper_ui_stack)
target_include_directories(caliper_ui_stack INTERFACE
    ${THIRD_PARTY_DIR}/imgui
    ${THIRD_PARTY_DIR}/implot
    ${THIRD_PARTY_DIR}/implot3d
    ${THIRD_PARTY_DIR}/ImGuiFileDialog
)
target_link_libraries(caliper_ui_stack INTERFACE
    imgui implot implot3d ImGuiFileDialog
)

# caliper_add_instrument(), shared with the installed package.
include(sdk/instrument/cmake/CaliperAddInstrument.cmake)

# ---- SDK install rules ----
include(CMakePackageConfigHelpers)
install(DIRECTORY sdk/instrument/include/ DESTINATION include COMPONENT ${CALIPER_SDK_COMPONENT})
install(DIRECTORY sdk/instrument/testing/ DESTINATION include/caliper-testing COMPONENT ${CALIPER_SDK_COMPONENT})
install(FILES "${doctest_SOURCE_DIR}/doctest/doctest.h"
    DESTINATION include/caliper-testing/doctest COMPONENT ${CALIPER_SDK_COMPONENT})
install(FILES "${doctest_SOURCE_DIR}/LICENSE.txt"
    DESTINATION share/caliper-sdk/licenses RENAME doctest-LICENSE.txt COMPONENT ${CALIPER_SDK_COMPONENT})
# ALIAS targets are build-tree-only; without EXPORT_NAME the installed export
# would be caliper::caliper_sdk.
set_target_properties(caliper_sdk PROPERTIES EXPORT_NAME sdk)
set_target_properties(caliper_sdk_testing PROPERTIES EXPORT_NAME sdk_testing)
install(TARGETS caliper_sdk caliper_sdk_testing EXPORT CaliperSDKTargets
        COMPONENT ${CALIPER_SDK_COMPONENT})
install(EXPORT CaliperSDKTargets NAMESPACE caliper::
        DESTINATION "lib/cmake/${CALIPER_SDK_PACKAGE}" COMPONENT ${CALIPER_SDK_COMPONENT})
write_basic_package_version_file(
    "${CMAKE_BINARY_DIR}/${CALIPER_SDK_PACKAGE}-config-version.cmake"
    VERSION ${CALIPER_SDK_VERSION} COMPATIBILITY SameMajorVersion)
# The libtorch path recorded here is the build's own; a consumer overrides it
# with -DCALIPER_TORCH_DIR=<libtorch root>.
configure_file(sdk/instrument/cmake/caliper-sdk-info.cmake.in
    "${CMAKE_BINARY_DIR}/caliper-sdk-info.cmake" @ONLY)
install(FILES
    "${CMAKE_SOURCE_DIR}/sdk/instrument/cmake/${CALIPER_SDK_PACKAGE}-config.cmake"
    "${CMAKE_SOURCE_DIR}/sdk/instrument/cmake/caliper-ui-stack.cmake"
    "${CMAKE_SOURCE_DIR}/sdk/instrument/cmake/CaliperAddInstrument.cmake"
    "${CMAKE_BINARY_DIR}/caliper-sdk-info.cmake"
    "${CMAKE_BINARY_DIR}/${CALIPER_SDK_PACKAGE}-config-version.cmake"
    DESTINATION "lib/cmake/${CALIPER_SDK_PACKAGE}" COMPONENT ${CALIPER_SDK_COMPONENT})
install(FILES
    "${CMAKE_SOURCE_DIR}/examples/hello_world/CMakeLists.txt"
    "${CMAKE_SOURCE_DIR}/examples/hello_world/hello_world.caliper.toml"
    "${CMAKE_SOURCE_DIR}/examples/hello_world/hello_world.cpp"
    DESTINATION share/caliper-sdk/examples/hello_world COMPONENT ${CALIPER_SDK_COMPONENT})
install(FILES
    "${CMAKE_SOURCE_DIR}/examples/hello_world/tests/test_hello_world.cpp"
    DESTINATION share/caliper-sdk/examples/hello_world/tests COMPONENT ${CALIPER_SDK_COMPONENT})
install(FILES
    "${CMAKE_SOURCE_DIR}/examples/mnist/CMakeLists.txt"
    "${CMAKE_SOURCE_DIR}/examples/mnist/mnist.caliper.toml"
    "${CMAKE_SOURCE_DIR}/examples/mnist/mnist_common.hpp"
    "${CMAKE_SOURCE_DIR}/examples/mnist/mnist.cpp"
    "${CMAKE_SOURCE_DIR}/examples/mnist/platform.cmake"
    DESTINATION share/caliper-sdk/examples/mnist COMPONENT ${CALIPER_SDK_COMPONENT})
# The standalone instrument selects these headers at configure time. The other
# platform files belong to the separate mnist_train program.
install(DIRECTORY "${CMAKE_SOURCE_DIR}/examples/mnist/platform"
    DESTINATION share/caliper-sdk/examples/mnist COMPONENT ${CALIPER_SDK_COMPONENT}
    FILES_MATCHING PATTERN "device_*.hpp" PATTERN "environment_*.hpp")

# Host library: loader/negotiation logic, unit-testable without a renderer.
# tomlplusplus::tomlplusplus is declared and fetched in cmake/Dependencies.cmake.
caliper_fetch_tomlplusplus()

include(src/core/services.cmake)
if(CALIPER_BUILD_runtime)
    include(src/runtime/view_sources.cmake)
    include(src/runtime/ui/style.cmake)
    caliper_fetch_luau()
    add_subdirectory(src/runtime/interface_engine)
endif()
# The server needs the pages with the Builder on. The Mac bundle also
# includes them when the Builder is off.
if(CALIPER_BUILD_agent AND (CALIPER_WITH_BUILDER OR APPLE))
    include(cmake/CaliperDocs.cmake)
endif()
if(CALIPER_WITH_BUILDER)
    add_subdirectory(src/core)
    # Session consumers compile the builder paths only when the session exists.
    target_compile_definitions(caliper_builder_session PUBLIC CALIPER_WITH_BUILDER=1)
    include(src/core/runner/runner.cmake)

    # This interpreter fixture drives real session commands through POSIX pipes.
    if(BUILD_TESTS AND NOT WIN32 AND CALIPER_BUILD_runtime)
        add_executable(caliper-interpret-command-host ${CMAKE_SOURCE_DIR}/tests/commands/interp/command_host.cpp)
        target_link_libraries(caliper-interpret-command-host PRIVATE caliper_runner caliper_builder_session_host caliper_ui_vm)
        target_compile_features(caliper-interpret-command-host PRIVATE cxx_std_17)
    endif()
elseif(WIN32 AND BUILD_TESTS AND CALIPER_BUILD_agent)
    # The default Windows build omits the builder. Its agent services must
    # still report that process channels and the key store are unavailable.
    add_subdirectory(src/agent/sidecar)
endif()
if(CALIPER_BUILD_gpu)
    add_subdirectory(src/gpu)
endif()
if(NOT CALIPER_BUILD_runtime)
    return()
endif()

# The refusal fixture compiles this loader without blueprint support.
if(WIN32)
    set(_loader_os win)
else()
    set(_loader_os posix)
endif()
if(WIN32)
    # Older SDKs expose only MoveFileEx. Probe the two rename flags together.
    include(CheckCXXSourceCompiles)
    check_cxx_source_compiles("
        #include <windows.h>
        int main() { return FILE_RENAME_FLAG_POSIX_SEMANTICS | FILE_RENAME_FLAG_REPLACE_IF_EXISTS; }"
        CALIPER_HAVE_FILE_RENAME_INFO_EX)
endif()
function(caliper_loader_settings target)
    # Use the same names as the instrument build, including the optional lib prefix.
    target_compile_definitions(${target} PRIVATE
        CALIPER_LIBRARY_PREFIX="${CMAKE_SHARED_LIBRARY_PREFIX}"
        CALIPER_LIBRARY_SUFFIX="${CMAKE_SHARED_LIBRARY_SUFFIX}")
    if(WIN32)
        # The Windows header macros for min and max conflict with the standard library.
        target_compile_definitions(${target} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
        if(CALIPER_HAVE_FILE_RENAME_INFO_EX)
            target_compile_definitions(${target} PRIVATE CALIPER_HAVE_FILE_RENAME_INFO_EX)
        endif()
    endif()
endfunction()
set(CALIPER_LOADER_SOURCES
    ${PROJECT_SOURCE_DIR}/src/runtime/instrument_host/platform/loader_${_loader_os}.cpp
    ${PROJECT_SOURCE_DIR}/src/runtime/instrument_host/instrument_manifest.cpp
    ${PROJECT_SOURCE_DIR}/src/runtime/instrument_host/negotiation.cpp
    ${PROJECT_SOURCE_DIR}/src/runtime/instrument_host/instrument_loader.cpp)
add_library(caliper_host_lib STATIC ${CALIPER_LOADER_SOURCES})
caliper_loader_settings(caliper_host_lib)
target_include_directories(caliper_host_lib PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(caliper_host_lib
    PRIVATE caliper_workspace_files tomlplusplus::tomlplusplus ${CMAKE_DL_LIBS}
    PUBLIC caliper::sdk caliper_jobs)
set_target_properties(caliper_host_lib PROPERTIES
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
# What the host was built with, for the loader to compare with the [build] and
# [compat] tables that caliper_add_instrument() stamps into each instrument's
# manifest. CALIPER_HOST_TORCH_VERSION is defined only in a build with
# libtorch; the host never links libtorch, it only names the version its
# instruments must use.
target_compile_definitions(caliper_host_lib PUBLIC
    CALIPER_HOST_UI_STACK_HASH="${CALIPER_UI_STACK_HASH}"
    CALIPER_HOST_SDK_VERSION="${CALIPER_SDK_VERSION}")
if(CALIPER_WITH_TORCH)
    target_compile_definitions(caliper_host_lib PUBLIC
        CALIPER_HOST_TORCH_VERSION="${CALIPER_TORCH_VERSION}")
endif()

# The placement of labels and the cut of a text. The interface engine cuts its texts with it and must not
# link the graphics layer, thus it is a library of its own.
add_library(caliper_label_layout STATIC ${CALIPER_LABEL_SOURCES})
target_include_directories(caliper_label_layout PUBLIC ${CMAKE_SOURCE_DIR}/src)
set_target_properties(caliper_label_layout PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)

# The scene store, transforms, cameras, labels, and frame picks. Library pieces draw the batches.
add_library(caliper_scene STATIC ${CALIPER_SCENE_SOURCES})
target_include_directories(caliper_scene PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(caliper_scene PUBLIC caliper_gfx caliper_label_layout caliper::sdk)
set_target_properties(caliper_scene PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
# No floating-point contraction: the scene core composes cameras and normal matrices in double, and
# without fused multiply-adds its arithmetic is the same IEEE sequence natively as in WebAssembly,
# which has none. Camera matrices use the same floating-point rules on each backend.
if(NOT MSVC)
    target_compile_options(caliper_scene PRIVATE -ffp-contract=off)
    target_compile_options(caliper_label_layout PRIVATE -ffp-contract=off)
endif()

# ============================================================================
# Renderers validate the span of an imported tensor without the upload service.
add_library(caliper_tensor_extent STATIC src/runtime/renderer/tensor_extent.cpp)
target_include_directories(caliper_tensor_extent PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(caliper_tensor_extent PUBLIC caliper::sdk)
target_compile_features(caliper_tensor_extent PUBLIC cxx_std_17)
set_target_properties(caliper_tensor_extent PROPERTIES POSITION_INDEPENDENT_CODE ON)

# The tensor bridge uploads the pixels from the shared CPU conversions.
add_library(caliper_tensor_bridge STATIC src/runtime/tensor_bridge/tensor_bridge.cpp)
target_include_directories(caliper_tensor_bridge PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(caliper_tensor_bridge PUBLIC caliper_colormaps caliper_device PRIVATE caliper_tensor_extent)
set_target_properties(caliper_tensor_bridge PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)

# ============================================================================
# Metal renderer backend (C2, Apple only)
# ============================================================================
# The Metal HostRenderer backend + the ImGui Metal backend live in their own
# Objective-C++ static lib compiled with ARC (-fobjc-arc). Keeping it separate
# scopes ARC to these .mm files and keeps the exe a plain C++/OBJC build.
# The vendored imgui_impl_metal.mm compiles here rather than into the exe.
#
if(APPLE)
    add_library(caliper_metal_backend STATIC
        src/runtime/renderer/platform/metal_renderer_mac.mm
        ${THIRD_PARTY_DIR}/imgui/backends/imgui_impl_metal.mm
    )
    target_include_directories(caliper_metal_backend PRIVATE
        ${CMAKE_SOURCE_DIR}/src)
    target_link_libraries(caliper_metal_backend
        PUBLIC caliper::sdk
               "-framework Metal" "-framework QuartzCore"
               "-framework Foundation" "-framework Cocoa"
        PRIVATE caliper::ui_stack imgui_backends glfw caliper_gfx caliper_mouse_latency
                caliper_tensor_extent caliper_colormaps caliper_device)
    target_compile_definitions(caliper_metal_backend PUBLIC CALIPER_HAVE_METAL=1)
    set_source_files_properties(
        src/runtime/renderer/platform/metal_renderer_mac.mm
        ${THIRD_PARTY_DIR}/imgui/backends/imgui_impl_metal.mm
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set_target_properties(caliper_metal_backend PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
        POSITION_INDEPENDENT_CODE ON)
endif()

# ============================================================================
# Vulkan renderer backend
# ============================================================================
# The Windows target below and the Linux renderer use the same ImGui backend.
set(CALIPER_IMGUI_VULKAN_SOURCE "${THIRD_PARTY_DIR}/imgui/backends/imgui_impl_vulkan.cpp")

# Sibling of the Metal backend: its own static lib holding the Vulkan
# HostRenderer + the vendored ImGui Vulkan backend (compiled against volk, so
# no Vulkan SDK / import lib is needed — vulkan-1.dll is loaded at runtime).
# The colormap compute shader compiles to a SPIR-V header at build time via
# the in-tree glslang (§16: byte-identical output to the CPU reference).
if(WIN32)
    set(CALIPER_SPV_DIR "${CMAKE_BINARY_DIR}/generated")

    # One glslang invocation, captured once. NAME is the output header basename,
    # SRC the shader file under src/runtime/renderer/shaders, VN the emitted C var.
    # The flags here are load-bearing: the colormap's byte-exact contract (§16)
    # means the generated headers must stay bit-identical, so every shader rule
    # MUST route through this one function — never a hand-tuned add_custom_command.
    function(caliper_compile_shader NAME SRC VN)
        add_custom_command(
            OUTPUT "${CALIPER_SPV_DIR}/${NAME}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CALIPER_SPV_DIR}"
            COMMAND $<TARGET_FILE:glslang-standalone> -V --target-env vulkan1.1
                    --vn ${VN} -o "${CALIPER_SPV_DIR}/${NAME}"
                    "${CMAKE_SOURCE_DIR}/src/runtime/renderer/shaders/${SRC}"
            DEPENDS "${CMAKE_SOURCE_DIR}/src/runtime/renderer/shaders/${SRC}"
                    glslang-standalone
            COMMENT "Compiling ${SRC} -> SPIR-V header")
    endfunction()

    caliper_compile_shader(colormap_spv.h    colormap.comp kColormapSpv)
    add_custom_target(caliper_shaders
        DEPENDS "${CALIPER_SPV_DIR}/colormap_spv.h"
        SOURCES src/runtime/renderer/shaders/colormap.comp)

    add_library(caliper_vulkan_backend STATIC
        src/runtime/renderer/platform/vulkan_renderer_win.cpp
        ${CALIPER_IMGUI_VULKAN_SOURCE}
    )
    add_dependencies(caliper_vulkan_backend caliper_shaders)
    target_include_directories(caliper_vulkan_backend PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/src
        ${CALIPER_SPV_DIR})
    target_compile_definitions(caliper_vulkan_backend
        PUBLIC CALIPER_HAVE_VULKAN=1
        PRIVATE IMGUI_IMPL_VULKAN_USE_VOLK
                VK_USE_PLATFORM_WIN32_KHR)
    target_link_libraries(caliper_vulkan_backend
        PUBLIC caliper::sdk
        PRIVATE caliper_device caliper_gfx volk::volk caliper::ui_stack imgui_backends glfw
                caliper_tensor_extent caliper_colormaps)
    set_target_properties(caliper_vulkan_backend PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
        POSITION_INDEPENDENT_CODE ON)
endif()

# ============================================================================
# libcaliper — the embeddable platform core (R4 / Compass, L1 self-host)
# ============================================================================
# The successor of caliper_host_lib for embedders: it aggregates the inner
# headless layer (caliper_host_lib) with the renderer/bridge/service-vending
# layer that used to be pinned in the caliper exe — host_services (service
# registry + vending), tensor_bridge (bridge v1–v1.2) — plus
# the ordered core lifecycle (core_lifecycle: renderer selection +
# instrument-canvas ImGui context). The caliper exe is now its first embedder.
#
# The loader stays usable without a renderer. Only the embed host and
# the app need the tensor bridge and the native graphics backend.
# src/runtime/live: the live-streaming attach (typed views fed from shared-memory
# or network snapshots). Listed explicitly so new files enter libcaliper and
# caliper_embed only by design; its .mm files compile with ARC like the backend.
# viewer_main.mm belongs only to caliper-viewer below.
set(CALIPER_LIVE_SOURCES
    ${CALIPER_VIEW_SOURCES}
    src/runtime/live/live_controls.cpp
    src/runtime/live/live_programs.cpp
    src/runtime/live/stream_url.cpp)
# The Linux renderer adds these sources from a different CMake directory.
set(CALIPER_LIVE_VALUE_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/live/live_net_control_decode.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/live/live_net_control_exchange.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/live/live_net_outbox.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/live/live_net_program_mailbox.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/live/live_net_publication.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/live/live_net_resource_inbox.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/live/live_net_scene_inbox.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/live/live_net_selection_map.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/live/live_net_selection_state.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/live/live_net_series_inbox.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/live/live_net_snapshot_slots.cpp")
set(CALIPER_LIVE_ATTACH_SOURCES
    ${CALIPER_LIVE_VALUE_SOURCES}
    "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/live/live_attach.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/live/live_core.cpp")
set(CALIPER_LIVE_NET_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/live/live_net_source.mm")
if(APPLE)
    set(CALIPER_LIVE_OBJCXX_SOURCES
        src/runtime/live/platform/live_activity_mac.mm
        ${CALIPER_LIVE_NET_SOURCE}
    )
    set_source_files_properties(${CALIPER_LIVE_OBJCXX_SOURCES}
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    # These sources compile with Clang Thread Safety Analysis (src/protocol/base/thread_safety.h), because their guarded
    # members carry annotations. An access outside the mutex is a compile error there. The definition turns
    # on the mutex annotations of a libc++ that needs it, and a newer libc++ ignores it. A source property
    # reaches only the targets of this directory, thus a source of a target in a subdirectory needs the same
    # two calls in its own CMakeLists.txt.
    set(CALIPER_THREAD_SAFETY_SOURCES ${CALIPER_LIVE_NET_SOURCE} src/runtime/live/live_net_outbox.cpp)
    if(CMAKE_OBJCXX_COMPILER_ID MATCHES "Clang")
        set_property(SOURCE ${CALIPER_THREAD_SAFETY_SOURCES} APPEND PROPERTY COMPILE_OPTIONS
            "-Wthread-safety" "-Werror=thread-safety")
        set_property(SOURCE ${CALIPER_THREAD_SAFETY_SOURCES} APPEND PROPERTY COMPILE_DEFINITIONS
            "_LIBCPP_ENABLE_THREAD_SAFETY_ANNOTATIONS")
    endif()
    list(APPEND CALIPER_LIVE_SOURCES
        ${CALIPER_LIVE_ATTACH_SOURCES}
        src/runtime/live/platform/viewer_mac.cpp
        ${CALIPER_LIVE_OBJCXX_SOURCES}
    )
elseif(NOT (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CALIPER_WITH_VULKAN AND NOT SKBUILD))
    # The Linux display target supplies the attachment when it builds the renderer.
    list(APPEND CALIPER_LIVE_SOURCES
        src/runtime/live/live_unsupported.cpp
    )
endif()
add_library(libcaliper STATIC
    src/runtime/instrument_host/host_services.cpp
    src/runtime/embed/core_lifecycle.cpp
    src/runtime/renderer/renderer_factory.cpp
    src/runtime/embed/embed_core.cpp
    src/runtime/embed/embed_views.cpp
    ${CALIPER_LIVE_SOURCES}
)
# stb_image_write (vendored, third_party/stb) backs the host's PNG writers
# (export_service.cpp); build-time generated sources live in
# ${CMAKE_BINARY_DIR}/generated.
target_include_directories(libcaliper PRIVATE ${THIRD_PARTY_DIR}/stb
    ${CMAKE_BINARY_DIR}/generated)
# Namespaced alias for the inner headless layer, kept so any consumer can name
# it as caliper::host_lib (test CMake still links the raw caliper_host_lib).
add_library(caliper::host_lib ALIAS caliper_host_lib)
# src: internal host headers. sdk/c/include/: the embed C ABI root (caliper/
# embed.h) — a PUBLIC dir of THIS target ONLY, so embedders (who link
# libcaliper) can #include <caliper/embed.h> while instruments (who link only
# caliper::sdk = sdk/instrument/include, never libcaliper) physically cannot. The embed
# ABI is off the instrument include path by construction.
target_include_directories(libcaliper PUBLIC
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/sdk/c/include)
# caliper_app_paths: host_services + embed_core resolve caliper::app_data_path
# through this target (its own comment: "link this TARGET instead of compiling
# src/protocol/base/app_paths.cpp by path"). PUBLIC so the caliper exe gets it transitively —
# the exe no longer compiles app_paths.cpp by path (below).
# The renderer needs the native window backend. The stores own DuckDB.
# caliper_scene (with caliper_gfx): the scene view of the live views draws scenes through the
# scene core and the graphics layer (src/runtime/live/live_scene.h).
target_link_libraries(libcaliper
    PUBLIC caliper_host_lib caliper_tensor_bridge caliper::sdk caliper::ui_stack caliper_app_paths caliper_net caliper_scene
    PUBLIC caliper_sternbild_ui
    PRIVATE caliper_time caliper_stores caliper_platform ${CALIPER_WINDOW_LIBS})
if(TARGET caliper_live_posix)
    target_link_libraries(libcaliper PRIVATE caliper_live_posix)
endif()
if(APPLE)
    target_link_libraries(libcaliper PUBLIC caliper_metal_backend)
    target_sources(libcaliper PRIVATE src/runtime/renderer/platform/backend_mac.cpp)
elseif(WIN32)
    target_link_libraries(libcaliper PUBLIC caliper_vulkan_backend)
    target_sources(libcaliper PRIVATE src/runtime/renderer/platform/backend_win.cpp)
elseif(NOT (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CALIPER_WITH_VULKAN AND NOT SKBUILD))
    target_sources(libcaliper PRIVATE src/runtime/renderer/platform/backend_unsupported.cpp)
endif()
set_target_properties(libcaliper PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
# OUTPUT_NAME caliper collides with caliper.exe's import lib on MSVC (LNK1149:
# both would be caliper.lib in the build root). Windows keeps the target name
# (libcaliper.lib); Unix keeps the mac-proven libcaliper.a spelling via prefix.
if(NOT WIN32)
    set_target_properties(libcaliper PROPERTIES OUTPUT_NAME caliper)
endif()

# caliper_embed (caliper::embed): libcaliper and its static dependencies in one
# shared library that exports only the embed C functions, and the caliper-embed
# package that installs it (`cmake --install <build> --component embed`).
# cmake/CaliperEmbed.cmake describes the package. macOS and Windows only.
include(cmake/CaliperEmbed.cmake)

# caliper-viewer — the standalone live viewer process (src/runtime/live/
# viewer_main.mm): an AppKit window hosting the embed core attached to a
# training process's live session. Thin shell; the attach logic is in libcaliper.
if(APPLE AND CALIPER_BUILD_VIEWER)
    add_executable(caliper-viewer src/runtime/live/viewer_main.mm)
    set_source_files_properties(src/runtime/live/viewer_main.mm
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(caliper-viewer PRIVATE libcaliper caliper::sdk caliper_signal_handler
        "-framework Cocoa" "-framework QuartzCore" "-framework Metal")
    set_target_properties(caliper-viewer PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
        OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)

    if(BUILD_TESTS)
        caliper_module_tests(viewer_stop KEEP_MAC SOURCES src/runtime/live/tests/test_viewer_stop.mm
            LIBS libcaliper caliper::sdk caliper_signal_handler "-framework Cocoa" "-framework QuartzCore" "-framework Metal")
        set_source_files_properties(src/runtime/live/tests/test_viewer_stop.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
        set_target_properties(caliper_viewer_stop_tests PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
    endif()
endif()

# ============================================================================
# Main Application (host — first embedder of libcaliper)
# ============================================================================


# Desktop miniaudio playback engine (linked only into desktop playback targets).
include(cmake/CaliperAudio.cmake)

if(CALIPER_WITH_BUILDER)
    # The draw half of programs in a viewer (src/runtime/draw/draw_runtime.h,
    # design/programmable-graphics.md): the render graph on the graphics
    # layer, over the composer of the builder's programs library. The browser
    # module compiles the same source (web/wasm/CMakeLists.txt).
    add_library(caliper_draw STATIC ${CALIPER_DRAW_SOURCES} src/runtime/draw/scene_compiler.cpp)
    target_compile_definitions(caliper_draw PUBLIC CALIPER_SCENE_COMPILER=1)
    target_include_directories(caliper_draw PUBLIC ${CMAKE_SOURCE_DIR}/src)
    target_link_libraries(caliper_draw PUBLIC caliper_gfx caliper_programs PRIVATE caliper_ui_vm)
    # On Metal the runtime translates each composed pass with caliper-wgsl and its bounds
    # checks (CALIPER_HAS_WGSL); without the library a program is refused with
    # program.compiler_unavailable, and the browser module takes the WGSL as it is.
    if(TARGET caliper::wgsl)
        target_link_libraries(caliper_draw PRIVATE caliper::wgsl)
    endif()
    set_target_properties(caliper_draw PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
    # The app's host of draw halves (src/runtime/draw/draw_host.h): the programs of a blueprint for the
    # scene views, their resources, params and events. The scene view of the live views draws
    # programs where the build has it (CALIPER_HAVE_DRAW).
    add_library(caliper_draw_host STATIC src/runtime/draw/draw_host.cpp src/runtime/draw/scene_pieces.cpp)
    target_link_libraries(caliper_draw_host PUBLIC caliper_draw caliper_builder_blueprint caliper_scene caliper_net)
    # The scene view draws its shapes with the library pieces (draw/scene_pieces.h) wherever it is
    # compiled with the draw layer and linked with this library; the browser module compiles the same
    # converter (web/wasm/CMakeLists.txt).
    target_sources(caliper_draw_host PRIVATE src/runtime/draw/library_pieces.cpp)
    target_compile_definitions(caliper_draw_host PUBLIC
        CALIPER_HAVE_DRAW=1
        CALIPER_HAVE_SCENE_PIECES=1
        CALIPER_HAVE_LIBRARY_PIECES=1)
    set_target_properties(caliper_draw_host PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
    target_link_libraries(libcaliper PUBLIC caliper_draw_host)
    if(BUILD_TESTS)
        add_executable(caliper_gfx_draw_tests
            src/runtime/draw/tests/test_draw_runtime.cpp
            src/runtime/draw/tests/test_draw_passes.cpp
            src/runtime/draw/tests/test_draw_programs.cpp
            src/runtime/draw/tests/test_draw_completion.cpp
            src/runtime/draw/tests/test_draw_selection.cpp
            src/runtime/draw/tests/test_draw_text.cpp
            src/runtime/draw/tests/test_draw_host.cpp
            src/runtime/draw/tests/test_key_mask.cpp
            src/runtime/draw/tests/test_scene_compile.cpp
        )
        target_include_directories(caliper_gfx_draw_tests PRIVATE ${CMAKE_SOURCE_DIR}/tests)
        target_link_libraries(caliper_gfx_draw_tests PRIVATE caliper_draw_host caliper_builder_commands caliper_test_support)
        add_test(NAME caliper_gfx_draw_tests COMMAND caliper_gfx_draw_tests)
        set_tests_properties(caliper_gfx_draw_tests PROPERTIES LABELS "gfx" TIMEOUT 0)
        caliper_headless_test(caliper_gfx_draw_tests)
    endif()
    # The blueprint kind in the loader (src/runtime/instrument_host/instrument_blueprint.h): with the
    # builder, caliper_host_lib validates a blueprint-based instrument's blueprint with
    # the blueprint library and lists it Ready; without it the loader lists every
    # blueprint-based instrument as refused, and instrument_loader.cpp has no
    # builder dependency.
    target_sources(caliper_host_lib PRIVATE src/runtime/instrument_host/instrument_blueprint.cpp)
    # The loader supplies the runtime source check when it validates an instrument.
    target_link_libraries(caliper_host_lib PUBLIC caliper_builder_blueprint PRIVATE caliper_ui_vm)
    target_compile_definitions(caliper_host_lib PRIVATE CALIPER_HOST_BLUEPRINT_RUNTIME=1)
    # The blueprint runtime, which draws a blueprint's panels from the session's data,
    # with its harness caliper-blueprint-shot and its tests.
    add_subdirectory(src/runtime/blueprint_runtime)
    add_subdirectory(src/runtime/catalog_providers)
endif()

set(CALIPER_CPP_DEFER_PRODUCER_AND_TESTS ON)
# The build tree loader looks for the producer next to the C++ library in cpp/.
add_subdirectory(sdk/cpp cpp)

# ============================================================================
# Instruments and MNIST Example
# ============================================================================
# The core build compiles no instruments, and the caliper target depends on
# none. Instruments build in their own repositories against the installed SDK
# with caliper_add_instrument(), and the example instruments under examples/
# build standalone the same way (cmake -S <folder> -DCMAKE_PREFIX_PATH=<sdk prefix>).
# BUILD_TESTS=ON or CALIPER_BUILD_INSTRUMENTS=ON also builds them here:
# examples/hello_world is the loader-test fixture (torch-free), and
# examples/mnist builds both the MNIST instrument (when BUILD_TESTS or
# CALIPER_BUILD_INSTRUMENTS is ON) and the Caliper C++ mnist_train executable
# whenever CALIPER_WITH_TORCH=ON.
if(BUILD_TESTS OR CALIPER_BUILD_INSTRUMENTS)
    add_subdirectory(examples/hello_world)
endif()
if(CALIPER_WITH_TORCH)
    add_subdirectory(examples/mnist)
endif()

# embed_host: the second embedder of libcaliper, linked to caliper::embed. A
# bare native-window host with an offscreen mode; not an instrument, not linked
# into `caliper`. It also builds on its own against the installed caliper-embed
# package (caliper_embed_install does that).
if(CALIPER_BUILD_EXAMPLES)
    add_subdirectory(examples/embed_host)
endif()

include(sdk/cpp/producer_and_tests.cmake)
# The Vulkan slot belongs to the runtime renderer, outside the sender.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CALIPER_WITH_VULKAN)
    add_subdirectory(src/runtime/renderer)
endif()

# The parent and the child load the same instrument libraries. Both resolve
# bundled libraries beside the executable and development Torch from its prefix.
function(caliper_host_paths target)
    if(APPLE)
        set(paths "@executable_path;@executable_path/../Frameworks")
    elseif(UNIX)
        set(paths "$ORIGIN")
    else()
        return()
    endif()
    set_property(TARGET ${target} PROPERTY INSTALL_RPATH "${paths}")
    if(CALIPER_WITH_TORCH AND NOT (APPLE AND CALIPER_PACKAGE_BUILD))
        list(APPEND paths "${LIBTORCH_DIR}/lib")
    endif()
    set_property(TARGET ${target} PROPERTY BUILD_RPATH "${paths}")
endfunction()

# Only the IOSurface and Linux Vulkan backends can share a surface across processes.
if(APPLE OR (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET caliper_vulkan_backend))
    include(src/runtime/instrument_process/services.cmake)
endif()

if(BUILD_TESTS)
    include(tests/runtime.cmake)
endif()

# The embed extension binds the runtime, without app or CLI code.
if(CALIPER_BUILD_PYTHON)
    include(cmake/CaliperPython.cmake)
endif()

# Only the command line and the app need the embedded project template.
if(NOT CALIPER_BUILD_cli)
    return()
endif()

include(src/cli/targets.cmake)

if(NOT CALIPER_BUILD_app)
    return()
endif()

# Caliper API v0 (src/app/api/api_server.h): the routes, the token, Host and
# Origin checks of the HTTP interface to the running app, and its server around
# the hub. Headless, like caliper_net, so the unit tests link it directly; the
# app's side (src/app/api/app_api.cpp) is in the caliper executable.
add_library(caliper_api STATIC src/app/api/api_server.cpp)
target_link_libraries(caliper_api PUBLIC caliper_net PRIVATE caliper_audio_config caliper_sha256)
set_target_properties(caliper_api PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)

# The browser viewer of instruments that GET /v0/blueprint answers
# (src/app/api/blueprint_page.h): the checked-in build of the web package's blueprint
# page, sdk/python/caliper/_web/blueprint.html, embedded as bytes, so the C++ build
# needs no Node. tools/package/build_web.py refreshes that copy.
set(_blueprint_page_html "${CMAKE_SOURCE_DIR}/sdk/python/caliper/_web/blueprint.html")
set(_blueprint_page_cpp "${CMAKE_BINARY_DIR}/generated/caliper_blueprint_page.cpp")
add_custom_command(OUTPUT "${_blueprint_page_cpp}"
    COMMAND ${CMAKE_COMMAND} -DIN=${_blueprint_page_html} -DOUT=${_blueprint_page_cpp}
            -P "${CMAKE_SOURCE_DIR}/cmake/embed_blueprint_page.cmake"
    DEPENDS "${CMAKE_SOURCE_DIR}/cmake/embed_blueprint_page.cmake" "${_blueprint_page_html}"
    COMMENT "Embedding the blueprint page"
    VERBATIM)
add_library(caliper_blueprint_page STATIC "${_blueprint_page_cpp}")
target_include_directories(caliper_blueprint_page PRIVATE "${CMAKE_SOURCE_DIR}/src")
set_target_properties(caliper_blueprint_page PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)

# Desktop preferences and demo publication belong to the app. Neither
# the renderer nor a host that embeds a view needs the desktop state.
add_library(caliper_desktop_settings STATIC src/app/shell/desktop_settings.cpp)
# File identity and exclusive publication use the native handle. Keep the
# selected handle definition private to the settings implementation.
set(_settings_dir "${PROJECT_SOURCE_DIR}/src/app/shell/platform")
if(WIN32)
    set(_settings_api win)
else()
    set(_settings_api posix)
    if(APPLE)
        set(_settings_os mac)
    else()
        set(_settings_os linux)
    endif()
    set(_times_header "${_settings_dir}/times_${_settings_os}.h")
    target_sources(caliper_desktop_settings PRIVATE "${_times_header}")
    configure_file("${_times_header}" settings_times.h COPYONLY)
endif()
set(_settings_header "${_settings_dir}/settings_${_settings_api}.h")
target_sources(caliper_desktop_settings PRIVATE "${_settings_header}")
configure_file("${_settings_header}" settings_file.h COPYONLY)
target_include_directories(caliper_desktop_settings PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(caliper_desktop_settings PUBLIC caliper_sternbild_ui caliper_workspace_files PRIVATE caliper_net)
add_library(caliper_demo_workspace STATIC src/app/shell/demo_workspace.cpp src/app/builder/demo_files.cpp)
target_link_libraries(caliper_demo_workspace PUBLIC caliper_app_paths
    PRIVATE caliper_cli_setup caliper_workspace_files caliper_wire caliper_sha256 tomlplusplus::tomlplusplus)
# File names use the C++20 char8_t and u8string types.
target_compile_features(caliper_demo_workspace PRIVATE cxx_std_20)
# A verified demo update compares the old blueprint with its canonical
# form. The build without the parser can compare only file digests.
if(TARGET caliper_builder_blueprint)
    target_link_libraries(caliper_demo_workspace PRIVATE caliper_builder_blueprint)
    target_compile_definitions(caliper_demo_workspace PRIVATE CALIPER_HOST_BLUEPRINT_RUNTIME=1)
endif()

# The launch handler also serves the crash recovery tests.
add_library(caliper_process_start STATIC src/app/api/process_start.cpp)
target_link_libraries(caliper_process_start PUBLIC caliper_host_lib caliper_net)


if(WIN32)
    set(_recent_api win)
else()
    set(_recent_api posix)
endif()
set(_desktop "${CMAKE_CURRENT_SOURCE_DIR}/src/app/platform")
if(APPLE)
    set(_desktop_platform mac)
elseif(WIN32)
    set(_desktop_platform win)
else()
    set(_desktop_platform linux)
endif()
add_library(caliper_shortcuts STATIC "${_desktop}/shortcuts_${_desktop_platform}.cpp")
target_include_directories(caliper_shortcuts PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(caliper_shortcuts PUBLIC caliper_sternbild_ui)
target_compile_features(caliper_shortcuts PUBLIC cxx_std_17)
# The app draws workspace loading controls. The landing tests compile
# the same sources without a session or a loading UI.
set(CALIPER_LANDING_SOURCES
    ${PROJECT_SOURCE_DIR}/src/app/pages/platform/recent_lock_${_recent_api}.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_filter.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/demo_feature_guidance.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/host_status_items.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_event_log.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_command_editor.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_navigation.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_observations.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_recent_model.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_demo_model.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_instrument_model.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_session_model.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_project_form.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_controls.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_projects_view.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_demo_view.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_instruments_view.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_sessions_view.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_project_form_view.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_run_preview.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_status_view.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/landing_screen.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/recent_workspaces.cpp
    ${PROJECT_SOURCE_DIR}/src/app/pages/app_icon.cpp)

# The headless session fixture omits the app's native graphics definitions.
set(CALIPER_APP_SESSION_SOURCE src/app/builder/app_session.cpp)
add_executable(caliper
    src/app/main.cpp
    src/app/application/api.cpp
    src/app/application/application.cpp
    src/app/application/application.h
    src/app/application/demo_feature_probe.h
    src/app/application/demos.cpp
    src/app/application/frame_loop.cpp
    src/app/application/instrument_start.h
    src/app/application/instruments.cpp
    src/app/application/live.cpp
    src/app/application/ui_drivers.cpp
    src/app/application/window_input.h
    src/app/application/workspace.cpp
    src/app/application/workspace_change.h
    ${CALIPER_LANDING_SOURCES}
    src/app/builder/instrument_actions.cpp
    src/app/builder/save_prompt.cpp
    src/app/builder/save_prompt_view.cpp
    src/app/builder/demo_navigation.cpp
    src/runtime/loading/workspace_loading.cpp
    src/app/pages/workspace_restore.cpp
    src/app/pages/workspace_tabs.cpp
    # The instrument page (page bar, status bar, dock space, docking by role,
    # the instrument's frame, the jobs tray), drawn by the app and by
    # `caliper shot`, which renders it into an offscreen canvas and writes a PNG.
    src/app/pages/instrument_page.cpp
    src/app/shot.cpp
    src/app/shell/stop_request.cpp
    # Caliper API v0 for the app and for `caliper shot` (--api), and the
    # blueprint page's Open in browser, which hands the viewer's link to the
    # default browser.
    src/app/api/app_api.cpp
    # The builder session in the app (src/app/builder/app_session.h) and the
    # blueprint page that draws its open blueprint (blueprint_page.h): the session and the
    # page when the builder is built (below), stubs that open nothing when it
    # is not.
    ${CALIPER_APP_SESSION_SOURCE}
    src/app/builder/blueprint_page.cpp
    src/app/builder/app_providers.cpp
    # The approval cards of agents' requests that wait for the person
    # (src/app/builder/approval_cards.h); a stub without the builder.
    src/app/builder/approval_cards.cpp
    # The side chat in the app (src/app/builder/chat_pane.h); a stub without
    # the builder.
    src/app/builder/chat_pane.cpp
)
# app_paths.cpp is no longer compiled by path here: it arrives via
# libcaliper -> caliper_app_paths (PUBLIC). Compiling it here too would be an
# ODR duplicate of that target's object.
target_include_directories(caliper PRIVATE ${CMAKE_SOURCE_DIR}/src)

# The house fonts and application wordmark faces come from the design token
# package (sternbild::tokens). They ship beside the executable like instruments
# do: <exe dir>/assets/fonts. A development build also reads the token fonts
# where the package keeps them (CALIPER_TOKEN_FONTS_DIR).
sternbild_tokens_copy_assets(caliper FONTS_DIR "$<TARGET_FILE_DIR:caliper>/assets/fonts")
# The start screen's rail shows the Caliper icon in full colour (pages/app_icon.h),
# from the token package's PNG, beside the executable in assets/icons.
get_target_property(_caliper_icon_png sternbild::tokens STERNBILD_ICON_CALIPER_PNG_256)
add_custom_command(TARGET caliper POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:caliper>/assets/icons"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_caliper_icon_png}" "$<TARGET_FILE_DIR:caliper>/assets/icons"
    COMMENT "Copying the Caliper icon for caliper"
)
unset(_caliper_icon_png)
# pages/app_icon.cpp decodes the icon with the vendored stb_image.
target_include_directories(caliper PRIVATE ${THIRD_PARTY_DIR}/stb)

# The host links the platform core (libcaliper, which PUBLIC-propagates
# caliper_host_lib + ui_stack + the per-OS renderer backend) plus the UI/platform
# libs it uses directly (imgui/glfw/implot chrome).
target_link_libraries(caliper PRIVATE caliper_shortcuts caliper_desktop_settings caliper_demo_workspace caliper_process_start
    libcaliper caliper_api caliper_cli caliper_signal_handler caliper_blueprint_page caliper_audio_engine ${CALIPER_WINDOW_LIBS})
if(WIN32)
    target_sources(caliper PRIVATE src/app/api/platform/startup_win.cpp)
else()
    target_sources(caliper PRIVATE src/app/api/platform/startup_posix.cpp)
endif()
# The login shell fixtures distinguish the Mac loader from the two empty adapters.
if(APPLE)
    set(_desktop_os mac)
else()
    set(_desktop_os other)
endif()
set(_login_shell "${_desktop}/login_shell_env_${_desktop_platform}.cpp")
add_library(caliper_browser STATIC "${_desktop}/open_url.cpp" "${_desktop}/browser_${_desktop_platform}.cpp")
target_include_directories(caliper_browser PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_compile_features(caliper_browser PUBLIC cxx_std_17)
if(UNIX)
    target_sources(caliper_browser PRIVATE "${_desktop}/detached_posix.cpp")
    target_link_libraries(caliper_browser PRIVATE caliper_spawn)
    if(APPLE)
        target_sources(caliper_browser PRIVATE "${_desktop}/detached_mac.cpp")
        # The Mac opener reads BrowserLink through app_api.h, which includes both SDK headers.
        target_link_libraries(caliper_browser PRIVATE caliper_wire caliper::sdk "-framework CoreServices")
    else()
        target_sources(caliper_browser PRIVATE "${_desktop}/detached_linux.cpp")
    endif()
endif()
target_link_libraries(caliper PRIVATE caliper_browser)
target_sources(caliper PRIVATE "${_desktop}/desktop_${_desktop_platform}.cpp" "${_login_shell}")
if(UNIX)
    target_sources(caliper PRIVATE "${_desktop}/process_cpu_posix.cpp")
endif()
if(_desktop_platform STREQUAL "linux")
    target_sources(caliper PRIVATE "${_desktop}/desktop_menu_linux.cpp")
endif()
if(NOT APPLE)
    # Test hosts call the same activation policy as the app.
    add_library(caliper_background STATIC "${_desktop}/background_process_${_desktop_platform}.cpp")
    target_include_directories(caliper_background PUBLIC "${PROJECT_SOURCE_DIR}/src")
    if(_desktop_platform STREQUAL "linux")
        # The Linux session check asks GLFW which window systems it supports.
        target_link_libraries(caliper_background PRIVATE glfw)
    endif()
    target_link_libraries(caliper PRIVATE caliper_background)
endif()
if(APPLE)
    # Only the Mac adapter offers the live demo. Other hosts return an empty link.
    target_sources(caliper PRIVATE src/app/application/session_link.cpp)
    # Hidden GLFW processes must opt out of Dock activation before creating a window.
    add_library(caliper_background STATIC src/app/platform/background_process_mac.mm)
    target_include_directories(caliper_background PUBLIC ${PROJECT_SOURCE_DIR}/src)
    target_link_libraries(caliper_background PRIVATE glfw "-framework Cocoa")
    target_link_libraries(caliper PRIVATE caliper_background)
    target_sources(caliper PRIVATE src/app/platform/desktop_menu_mac.mm src/app/platform/folder_picker_mac.mm)
    # AppKit owns the asynchronous folder sheet through ARC.
    set_source_files_properties(src/app/platform/background_process_mac.mm src/app/platform/folder_picker_mac.mm
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set_source_files_properties(src/app/platform/desktop_menu_mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set_target_properties(caliper PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
    target_link_libraries(caliper PRIVATE "-framework Cocoa")
endif()

if(USE_CUDA)
    target_compile_definitions(caliper PRIVATE USE_CUDA)
endif()

set_target_properties(caliper PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)

if(MSVC)
    target_compile_options(caliper PRIVATE /W3 /MP /wd4251 /wd4275)
endif()
if(MSVC AND CALIPER_WITH_TORCH)
    # LIBTORCH_DIR is resolved by Dependencies.cmake (CALIPER_TORCH_DIR or the
    # shared cache entry, with separate Debug and Release entries on Windows).
    add_custom_command(TARGET caliper POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            "-DSRC_DIR=${LIBTORCH_DIR}/lib"
            "-DDST_DIR=$<TARGET_FILE_DIR:caliper>"
            -P "${CMAKE_SOURCE_DIR}/cmake/copy_torch_dlls.cmake"
        COMMENT "Copying PyTorch DLLs to executable directory"
    )
endif()

caliper_host_paths(caliper)

# ============================================================================
# Summary
# ============================================================================

message(STATUS "")
message(STATUS "========================================")
message(STATUS "Caliper Build Configuration")
message(STATUS "========================================")
message(STATUS "  C++ Standard: ${CMAKE_CXX_STANDARD}")
message(STATUS "  Build Type: ${CMAKE_BUILD_TYPE}")
message(STATUS "  CUDA Support: ${USE_CUDA}")
message(STATUS "  MPS Support: ${USE_MPS}")
message(STATUS "  Parallel Jobs: ${N}")
message(STATUS "========================================")
message(STATUS "")

if(BUILD_TESTS)
    # Every test of the tree runs with the sidecar's offline switch, inherited
    # from ctest's own environment (src/core/cmake/CaliperOfflineTests.cmake);
    # the entry builder_offline_switch checks it.
    include(src/core/cmake/CaliperOfflineTests.cmake)
    caliper_offline_tests()
    add_subdirectory(tests)
    if(TARGET caliper_pages_tests)
        target_sources(caliper_pages_tests PRIVATE src/app/pages/tests/test_stream_status.cpp)
        if(TARGET caliper_live_posix)
            # The list accepts only the stream record of the host platform.
            target_include_directories(caliper_pages_tests PRIVATE tests)
            target_sources(caliper_pages_tests PRIVATE
                src/app/pages/tests/platform/test_session_rows_posix.cpp
                tests/support/platform/stream_file_${_live_os}.cpp)
        endif()
    endif()
    # Only the Mac and Linux display builds supply the network source in libcaliper.
    if(APPLE OR (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET caliper_vulkan_backend))
        if(TARGET caliper_live_controls_tests AND CALIPER_WITH_BUILDER)
            # The hidden app and the scripted input driver exercise the frame thread together.
            target_sources(caliper_live_controls_tests PRIVATE tests/interface/test_stream_attach.cpp)
            target_link_libraries(caliper_live_controls_tests PRIVATE nlohmann_json::nlohmann_json caliper_live_posix)
        endif()
        if(TARGET caliper_embed_tests)
            target_sources(caliper_embed_tests PRIVATE
                src/runtime/live/tests/test_live_net_source.cpp
                tests/interface/test_eval_reconnect.cpp tests/interface/test_stream_start.cpp)
        endif()
    endif()

    # caliper_sdk_install: install the SDK component and build the probe and a
    # copy of examples/hello_world against it, using only find_package(caliper-sdk),
    # then check that an instrument source cannot include caliper/embed.h even with
    # the embed package in the same prefix (tests/install/sdk_install_probe/run.cmake).
    # The work folder holds those copies and builds; CI points it outside the
    # checkout.
    set(CALIPER_SDK_PROBE_DIR "${CMAKE_BINARY_DIR}/sdk-probe" CACHE PATH
        "Work folder of the caliper_sdk_install test")

    # The standalone MNIST instrument links the LibTorch recorded by the SDK.
    if(CALIPER_WITH_TORCH)
        add_test(NAME caliper_sdk_mnist_install COMMAND "${CMAKE_COMMAND}"
            "-DCALIPER_BUILD_DIR=${CMAKE_BINARY_DIR}"
            "-DWORK_DIR=${CALIPER_SDK_PROBE_DIR}/mnist-install"
            "-DGENERATOR=${CMAKE_GENERATOR}"
            "-DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
            "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "-DBUILD_TYPE=$<CONFIG>"
            -P "${CMAKE_SOURCE_DIR}/tests/install/mnist_sdk_install.cmake")
        # The install commands share a manifest in the build folder.
        set_tests_properties(caliper_sdk_mnist_install PROPERTIES LABELS "sdk;torch" RESOURCE_LOCK cmake_install)
    endif()

    if(TARGET caliper_embed)
        set(_sdk_probe_with_embed ON)
    else()
        set(_sdk_probe_with_embed OFF)
    endif()
    add_test(NAME caliper_sdk_install COMMAND "${CMAKE_COMMAND}"
        "-DCALIPER_BUILD_DIR=${CMAKE_BINARY_DIR}"
        "-DCALIPER_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
        "-DWORK_DIR=${CALIPER_SDK_PROBE_DIR}"
        "-DGENERATOR=${CMAKE_GENERATOR}"
        "-DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
        "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
        "-DBUILD_TYPE=$<CONFIG>"
        "-DEXPECT_SDK_VERSION=${CALIPER_SDK_VERSION}"
        "-DEXPECT_UI_STACK_HASH=${CALIPER_UI_STACK_HASH}"
        "-DLIB_PREFIX=${CMAKE_SHARED_LIBRARY_PREFIX}"
        "-DLIB_SUFFIX=${CMAKE_SHARED_LIBRARY_SUFFIX}"
        "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
        "-DWITH_EMBED=${_sdk_probe_with_embed}"
        -P "${CMAKE_SOURCE_DIR}/tests/install/sdk_install_probe/run.cmake")
    set_tests_properties(caliper_sdk_install PROPERTIES LABELS "sdk" TIMEOUT 0 COST 68
        RESOURCE_LOCK cmake_install)

    # caliper_embed_install: install the embed component alone to its own
    # prefix, check the installed tree and, on macOS, that the library exports
    # exactly the C functions of libcaliper.a; then build a copy of
    # examples/embed_host against the package with only find_package(caliper-embed)
    # and run it in its offscreen mode, which creates no window, on a copy of
    # the hello_world fixture (tests/install/embed_install/run.cmake). Without a GPU the run
    # is reported as skipped, as the GPU suites do. CI points the work folder
    # outside the checkout.
    if(TARGET caliper_embed)
        set(CALIPER_EMBED_PROBE_DIR "${CMAKE_BINARY_DIR}/embed-probe" CACHE PATH
            "Work folder of the caliper_embed_install test")
        set(_embed_probe_exports "")
        if(APPLE)
            set(_embed_probe_exports "-DNM=${CMAKE_NM}" "-DCORE_LIBRARY=$<TARGET_FILE:libcaliper>"
                "-DOBJCXX_COMPILER=${CMAKE_OBJCXX_COMPILER}")
        endif()
        add_test(NAME caliper_embed_install COMMAND "${CMAKE_COMMAND}"
            "-DCALIPER_BUILD_DIR=${CMAKE_BINARY_DIR}"
            "-DCALIPER_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
            "-DWORK_DIR=${CALIPER_EMBED_PROBE_DIR}"
            "-DEXPECT_VERSION=${CALIPER_EMBED_PACKAGE_VERSION}"
            "-DINSTRUMENTS_DIR=${CMAKE_BINARY_DIR}/instruments"
            "-DGENERATOR=${CMAKE_GENERATOR}"
            "-DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
            "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "-DBUILD_TYPE=$<CONFIG>"
            "-DLIB_PREFIX=${CMAKE_SHARED_LIBRARY_PREFIX}"
            "-DLIB_SUFFIX=${CMAKE_SHARED_LIBRARY_SUFFIX}"
            "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
            ${_embed_probe_exports}
            -P "${CMAKE_SOURCE_DIR}/tests/install/embed_install/run.cmake")
        set_tests_properties(caliper_embed_install PROPERTIES LABELS "embed" TIMEOUT 0
            RESOURCE_LOCK "cmake_install;gpu"
            SKIP_REGULAR_EXPRESSION "headless run skipped: no GPU")
    endif()

    # caliper_host_names_no_instrument: no instrument id, name or window title
    # from examples/ may appear in the general host code.
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME caliper_host_names_no_instrument COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/boundaries/check_app_names_no_instrument.py"
            --root "${CMAKE_SOURCE_DIR}")
        set_tests_properties(caliper_host_names_no_instrument PROPERTIES LABELS "boundary" TIMEOUT 0)
        # caliper_theme_colors: the theme holds no raw colour literal outside the generated
        # header of the design tokens. caliper_theme_colors_script tests the check itself.
        add_test(NAME caliper_theme_colors COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/colors/check_theme_colors.py" --root "${CMAKE_SOURCE_DIR}")
        add_test(NAME caliper_theme_colors_script COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/commands/tools/test_check_theme_colors.py")
        set_tests_properties(caliper_theme_colors caliper_theme_colors_script PROPERTIES LABELS "boundary" TIMEOUT 0)
        # Dispatch outside the adapter would require binding edits for each new device.
        add_test(NAME caliper_device_names COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/boundaries/check_device_names.py" --root "${CMAKE_SOURCE_DIR}")
        add_test(NAME caliper_device_names_script COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/commands/tools/test_check_device_names.py")
        # The full scan must finish even when a busy machine delays the parser.
        set_tests_properties(caliper_device_names caliper_device_names_script PROPERTIES LABELS "boundary" TIMEOUT 0)
        # caliper_registry: tools/registry/registry.py validates and checks copies for
        # registry/versions.toml, registry/env.toml, registry/names.toml, and registry/limits.toml.
        # caliper_registry_script tests tools/registry/registry.py.
        add_test(NAME caliper_registry COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/registry/registry.py" --check --root "${CMAKE_SOURCE_DIR}")
        add_test(NAME caliper_registry_script COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/commands/tools/test_registry.py")
        add_test(NAME caliper_intervention_limit COMMAND "${Python3_EXECUTABLE}"
            -m unittest tests.commands.tools.test_intervention_limit
            WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
        set_tests_properties(caliper_intervention_limit PROPERTIES LABELS "boundary" TIMEOUT 0)
        set_tests_properties(caliper_registry caliper_registry_script PROPERTIES LABELS "boundary" TIMEOUT 0)
        # The native jobs can test the host services without Torch or a Python extension.
        add_test(NAME caliper_python_host_services COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/sdk/python/tests/_platform/test_host_services.py")
        set_tests_properties(caliper_python_host_services PROPERTIES LABELS "sdk" TIMEOUT 0
            ENVIRONMENT "PYTHONPATH=${CMAKE_SOURCE_DIR}/sdk/python")
    else()
        message(STATUS "Python 3 not found: caliper_host_names_no_instrument is not registered")
    endif()
endif()

if(CALIPER_WITH_BUILDER)
    # UBSan checks virtual calls in caliper_ui_imgui. Standalone UI tests need
    # the RunControl type information from run_control.cpp at link time.
    target_link_libraries(caliper_ui_imgui PRIVATE "$<LINK_ONLY:caliper_builder_session>")
    # The graphics integration tests need both the draw host and the app fixtures.
    if(BUILD_TESTS)
        # The graphics suite draws the two worked examples of pieces on Metal
        # (tests/interface/gfx/platform/gfx_pieces_mac.cpp) in caliper_gfx_tests, which tests/ defines.
        if(APPLE AND TARGET caliper_gfx_tests)
            target_sources(caliper_gfx_tests PRIVATE ${CMAKE_SOURCE_DIR}/tests/interface/gfx/platform/gfx_pieces_mac.cpp)
            target_link_libraries(caliper_gfx_tests PRIVATE caliper_draw_host)
        endif()
    endif()
    # Caliper API's command gateway over the builder session
    # (src/app/api/session_gateway.h), which serves the session's command
    # layer at /v0/commands. caliper_api itself builds without the builder.
    add_library(caliper_api_session STATIC src/app/api/session_gateway.cpp src/app/api/snapshot_encoder.cpp)
    target_link_libraries(caliper_api_session PUBLIC caliper_api caliper_builder_session)
    set_target_properties(caliper_api_session PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
    # The widget agent's inline surface, its agents and caliper-widget-shot.
    include(src/app/builder/inline_chat_surface.cmake)
    # The widget agent's settings, caliper-agent-settings-shot and their tests.
    include(src/app/builder/agent_settings.cmake)
    # The side chat, caliper-chat-shot and their tests.
    include(src/app/builder/side_chat.cmake)
    # The WYSIWYG builder pane and caliper-builder-shot.
    include(src/app/builder/builder_pane.cmake)
endif()

# The unified Caliper C++ CMake package (Caliper::Caliper and Caliper::Embed)
# installed under component `cpp`.
include(cmake/CaliperPackage.cmake)

# The builder session in the app (src/app/builder/app_session.h): with the
# builder, the caliper executable links the session library, the blueprint runtime
# that its blueprint page and panel.render draw with, and Caliper API's command
# gateway over the session, and app_session.cpp and blueprint_page.cpp hold the
# session and the page instead of their stubs. Its tests drive the
# session with a fake frame loop. The POSIX process case drives the hidden app
# with a command script (tests/commands/platform/test_session_hidden_posix.cpp).
# The process case skips without a GPU device.
if(TARGET caliper_builder_session)
    target_link_libraries(caliper PRIVATE caliper_builder_session caliper_blueprint_runtime caliper_api_session
        caliper_catalog_providers)
    if(BUILD_TESTS)
        add_executable(caliper_app_session_tests
            tests/commands/test_app_session.cpp
            tests/commands/test_session_jobs.cpp
            tests/commands/test_session_navigation.cpp
            tests/commands/test_session_documents.cpp
            tests/commands/test_session_attached_runs.cpp
            tests/commands/test_session_permissions.cpp
            src/app/shell/tests/test_stream_attach.cpp
            tests/support/app_fixture.cpp
            tests/support/app_session_fixture.cpp
            tests/support/app_session_run_link.cpp
            ${CALIPER_APP_SESSION_SOURCE})
        if(NOT WIN32)
            target_sources(caliper_app_session_tests PRIVATE tests/commands/platform/test_session_hidden_posix.cpp)
            target_sources(caliper_app_session_tests PRIVATE tests/commands/platform/test_workspace_open_cancel_posix.cpp)
        endif()
        target_link_libraries(caliper_app_session_tests PRIVATE caliper_builder_test_main caliper_test_support
            caliper_builder_session caliper_api_session libcaliper caliper_builder_mcp caliper_sha256)
        target_include_directories(caliper_app_session_tests PRIVATE
            ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/tests ${CMAKE_SOURCE_DIR}/third_party/stb)
        set_target_properties(caliper_app_session_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
        if(TARGET hello_world)
            add_dependencies(caliper_app_session_tests hello_world)   # app.launch in the process test
        endif()
        add_test(NAME caliper_app_session COMMAND caliper_app_session_tests "--test-case-exclude=*hidden app*")
        set_tests_properties(caliper_app_session PROPERTIES LABELS "builder" TIMEOUT 0 RUN_SERIAL TRUE)
        caliper_headless_test(caliper_app_session_tests KEEP_PROGRAM TESTS caliper_app_session)
        # The whole route of an outside agent against the hidden app: Caliper
        # API's command endpoints build, open, render and capture a dashboard,
        # and caliper-mcp calls a command tool (tests/interface/test_app_route.cpp).
        if(NOT WIN32 AND TARGET caliper-mcp)
            add_executable(caliper_app_route_tests tests/interface/test_app_route.cpp)
            target_link_libraries(caliper_app_route_tests PRIVATE caliper_builder_test_main caliper_test_support
                caliper_builder_acp caliper_builder_duckdb)
            target_include_directories(caliper_app_route_tests PRIVATE ${CMAKE_SOURCE_DIR}/tests
                ${CMAKE_SOURCE_DIR}/src/core/session/tests
                ${CMAKE_SOURCE_DIR}/third_party/stb)
            # The Linux feed source has the same interface but supplies no channels.
            target_compile_definitions(caliper_app_route_tests PRIVATE CALIPER_MCP_EXE="$<TARGET_FILE:caliper-mcp>"
                CALIPER_TEST_HAS_FEED_PROVIDER=$<BOOL:$<TARGET_PROPERTY:caliper_platform,CALIPER_HAS_FEED_PROVIDER>>)
            set_target_properties(caliper_app_route_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
            add_dependencies(caliper_app_route_tests caliper caliper-mcp)
            add_test(NAME caliper_app_route COMMAND caliper_app_route_tests "--test-case-exclude=side by side*")
            set_tests_properties(caliper_app_route PROPERTIES LABELS "cli;builder" TIMEOUT 0 RESOURCE_LOCK gpu
                ENVIRONMENT "${CALIPER_ENV_TEST_CALIPER_EXE}=$<TARGET_FILE:caliper>;${CALIPER_ENV_AGENT_OFFLINE}=1"
                SKIP_RETURN_CODE 77)
            # Each of the two hidden apps starts a managed run with the runner's Python fixture.
            if(_runner_python)
                target_compile_definitions(caliper_app_route_tests PRIVATE ${_runner_test_definitions})
                add_test(NAME caliper_side_by_side_runs COMMAND caliper_app_route_tests "--test-case=side by side*")
                set_tests_properties(caliper_side_by_side_runs PROPERTIES LABELS "cli;builder" TIMEOUT 0 RESOURCE_LOCK gpu
                    ENVIRONMENT "${CALIPER_ENV_TEST_CALIPER_EXE}=$<TARGET_FILE:caliper>;${CALIPER_ENV_AGENT_OFFLINE}=1")
            endif()
        endif()
        # The POSIX fixture needs the network source and a desktop renderer.
        if(TARGET caliper_net AND (APPLE OR (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET caliper_vulkan_backend)))
            add_executable(caliper-attention-producer tests/support/live_attention_producer.cpp
                src/runtime/live/stream_url.cpp)
            target_link_libraries(caliper-attention-producer PRIVATE caliper_net caliper_signal_handler)
            target_include_directories(caliper-attention-producer PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/tests)
            set_target_properties(caliper-attention-producer PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
            add_executable(caliper_app_live_tests tests/interface/test_app_live.cpp)
            target_link_libraries(caliper_app_live_tests PRIVATE caliper_builder_test_main caliper_test_support
                nlohmann_json::nlohmann_json caliper_workspace_files caliper_net)
            target_include_directories(caliper_app_live_tests PRIVATE ${CMAKE_SOURCE_DIR}/tests
                ${CMAKE_SOURCE_DIR}/third_party/stb)
            set_target_properties(caliper_app_live_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
            add_dependencies(caliper_app_live_tests caliper caliper-attention-producer)
            if(TARGET hello_world)
                add_dependencies(caliper_app_live_tests hello_world)
            endif()
            # Each entry selects a group of hidden app cases that share a fixture.
            set(_app_live_cases
                "live_entropy|app live: attention entropy per layer*"
                "live_capture|app live: a capture for a script*"
                "live_home_keeps|app live: the stream stays attached*"
                "live_second_stream|app live: a second *"
                "live_drop|app live: files dropped on the live page*"
                "save_open|app save: opening another instrument*"
                "restore|app restore: opening the project*"
                "save_close|app save: closing the window*"
                "launch_agent|app launch: an in-app agent's launch*"
                "launch_reply|app launch: the answer to an outside agent's launch*")
            # The cases of the keys F3, F4 and F5 need the File menu, which only the macOS app has.
            if(APPLE)
                set(_live_renderer metal)
                target_sources(caliper-attention-producer PRIVATE tests/support/platform/stream_file_mac.cpp)
                list(APPEND _app_live_cases
                    "live_f4_stream|app live: F4 lists a caliper.serve() stream*"
                    "save_new|app save: F3 New Instrument over unsaved changes*"
                    "save_dialog|app save: the Save dialog of a first save*")
            else()
                set(_live_renderer vulkan)
                target_sources(caliper-attention-producer PRIVATE tests/support/platform/stream_file_linux.cpp)
                list(APPEND _app_live_cases
                    "save_dialog|app save: the Save dialog of a first save keeps*,app save: the Save dialog of a first save cannot*,app save: the Save dialog of a first save closes*")
            endif()
            target_compile_definitions(caliper_app_live_tests PRIVATE CALIPER_TEST_RENDERER="${_live_renderer}")
            foreach(_case IN LISTS _app_live_cases)
                string(REPLACE "|" ";" _parts "${_case}")
                list(GET _parts 0 _name)
                list(GET _parts 1 _filter)
                add_test(NAME caliper_app_${_name} COMMAND caliper_app_live_tests "--test-case=${_filter}")
                set_tests_properties(caliper_app_${_name} PROPERTIES LABELS "cli;builder;live" TIMEOUT 0 RESOURCE_LOCK gpu
                    ENVIRONMENT "${CALIPER_ENV_TEST_CALIPER_EXE}=$<TARGET_FILE:caliper>;${CALIPER_ENV_TEST_PRODUCER_EXE}=$<TARGET_FILE:caliper-attention-producer>;${CALIPER_ENV_TEST_INSTRUMENTS}=${CMAKE_BINARY_DIR}/instruments;${CALIPER_ENV_AGENT_OFFLINE}=1"
                    SKIP_RETURN_CODE 77)
            endforeach()
        endif()
        if(NOT WIN32)
            add_test(NAME caliper_app_session_hidden
                     COMMAND caliper_app_session_tests "--test-case=app session: the hidden app*")
            set_tests_properties(caliper_app_session_hidden PROPERTIES LABELS "cli;builder" TIMEOUT 0 RESOURCE_LOCK gpu
                ENVIRONMENT "${CALIPER_ENV_TEST_CALIPER_EXE}=$<TARGET_FILE:caliper>;${CALIPER_ENV_TEST_INSTRUMENTS}=${CMAKE_BINARY_DIR}/instruments;${CALIPER_ENV_AGENT_OFFLINE}=1"
                SKIP_RETURN_CODE 77)
        endif()
    endif()
    # The host's catalog providers for live views, feed channels and metrics.
    include(src/app/builder/approval_cards.cmake)
    # The model runner of Hosted Runs and its tests.
    target_link_libraries(caliper PRIVATE caliper_runner)
    # The runs panel, caliper-runs-panel-shot and their tests.
    include(src/app/builder/runs_pane.cmake)
else()
    # SavePrompt stores CommandResult even when the app has no builder session.
    target_link_libraries(caliper PRIVATE nlohmann_json::nlohmann_json)
endif()

if(TARGET caliper-instrument-host)
    target_link_libraries(caliper PRIVATE caliper_surface)
    add_dependencies(caliper caliper-instrument-host)
else()
    # Hosts without a shared surface load instruments in process.
    target_sources(caliper PRIVATE src/runtime/instrument_process/platform/surface_unsupported.cpp)
endif()
if(APPLE)
    include(cmake/CaliperBundle.cmake)
endif()
