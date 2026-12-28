# The native and WebAssembly projects have different roots.
get_filename_component(device_root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(device_target caliper_device)
add_library(${device_target} STATIC)
target_include_directories(${device_target} PUBLIC "${device_root}/src" "${device_root}/sdk/instrument/include")
# Native Python extensions also link this archive.
set_target_properties(${device_target} PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Windows provides the NT handle API.
if(WIN32)
    target_sources(${device_target} PRIVATE platform/handle_win.cpp)
    set_source_files_properties(platform/handle_win.cpp PROPERTIES
        COMPILE_DEFINITIONS "WIN32_LEAN_AND_MEAN;NOMINMAX")
endif()

function(caliper_device_folder folder kind)
    # Public bindings describe all kinds, even those without an implementation.
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${folder}/CMakeLists.txt")
        add_subdirectory("${folder}")
    elseif(folder STREQUAL "host")
        # The isolated test registry uses the same host storage implementation.
        add_subdirectory("${device_root}/src/compute/device/host" host)
    endif()
endfunction()

# A folder registers only when its platform dependencies are available.
function(caliper_register_adapter)
    target_sources(${device_target} PRIVATE ${ARGN})
    set_property(TARGET ${device_target} APPEND_STRING PROPERTY declarations
        "DeviceAdapter& register_${folder}();\n")
    set_property(TARGET ${device_target} APPEND_STRING PROPERTY registrations
        "        case ${kind}: return &register_${folder}();\n")
    set_property(TARGET ${device_target} APPEND PROPERTY adapters "${folder}")
endfunction()

function(caliper_device_registry)
    get_target_property(declarations ${device_target} declarations)
    get_target_property(registrations ${device_target} registrations)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/${device_target}_registry.cpp")
    configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/registry.cpp.in" "${output}" @ONLY)
    target_sources(${device_target} PRIVATE "${output}")
endfunction()

include("${device_root}/src/compute/devices.gen.cmake")
caliper_device_registry()

if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
