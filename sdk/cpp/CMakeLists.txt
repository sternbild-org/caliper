# Caliper C++ Sending Library (Caliper::Caliper) and optional lazy GPU producer
# runtime (libcaliper_producer.dylib on macOS).

add_library(caliper_cpp SHARED
    src/tensor_ops.cpp
    src/scene_packer.cpp
    src/controls_state.cpp
    src/selection_details_wait.cpp
    src/program_runtime.cpp
    src/run_impl.cpp
)
add_library("${CALIPER_CPP_TARGET}" ALIAS caliper_cpp)
if(APPLE)
    set(_cpp_host mac)
    target_sources(caliper_cpp PRIVATE src/platform/local_shm_mac.cpp src/platform/producer_mac.cpp)
else()
    target_sources(caliper_cpp PRIVATE src/platform/producer_unsupported.cpp)
    if(WIN32)
        set(_cpp_host win)
        target_sources(caliper_cpp PRIVATE src/platform/local_shm_win.cpp)
    else()
        set(_cpp_host linux)
        target_sources(caliper_cpp PRIVATE src/platform/local_shm_linux.cpp)
    endif()
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(_torch_sender linux)
else()
    set(_torch_sender host)
endif()
if(WIN32)
    target_sources(caliper_cpp PRIVATE src/platform/run_link_win.cpp)
else()
    target_sources(caliper_cpp PRIVATE src/platform/local_shm_posix.cpp src/platform/run_link_posix.cpp)
endif()

set_property(TARGET caliper_cpp PROPERTY CALIPER_CPP_HOST "${_cpp_host}")
# Consumers include the same adapter through the build and install targets.
configure_file("src/platform/torch_${_torch_sender}.hpp" include/caliper/detail/torch_device.hpp COPYONLY)
get_target_property(torch_headers caliper_device torch_headers)
if(torch_headers)
    # The adapter supplies a submission hook only for a deferred framework queue.
    target_include_directories(caliper_cpp PUBLIC $<BUILD_INTERFACE:${torch_headers}>)
endif()

target_include_directories(caliper_cpp
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
        $<INSTALL_INTERFACE:include/caliper-cpp>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/sdk/c/include
        ${CMAKE_SOURCE_DIR}/sdk/instrument/include
)

# The public headers use std::optional. The parent configures CaliperConfig.cmake
# with the same minimum for the installed Caliper::Embed target.
set(CALIPER_CPP_STANDARD 17)
set(CALIPER_CPP_STANDARD ${CALIPER_CPP_STANDARD} PARENT_SCOPE)
target_compile_features(caliper_cpp PUBLIC cxx_std_${CALIPER_CPP_STANDARD})
target_compile_definitions(caliper_cpp PRIVATE CALIPER_CPP_EXPORTS)
if(TARGET caliper_live_posix)
    # Reuse the PIC client and reader without exporting their C API from the sender.
    add_library(caliper_cpp_posix STATIC $<TARGET_OBJECTS:caliper_live_posix>)
endif()
if(APPLE)
    # The sender links no device framework, thus its registry has only the host adapter.
    set(device_root "${CMAKE_SOURCE_DIR}")
    set(device_target caliper_cpp_device)
    add_library(${device_target} STATIC)
    target_include_directories(${device_target} PUBLIC "${device_root}/src" "${device_root}/sdk/instrument/include")
    set_target_properties(${device_target} PROPERTIES
        POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
    caliper_device_folder(host CALIPER_DEV_CPU)
    caliper_device_registry()
    add_dependencies(caliper_cpp caliper_cpp_posix)
    set_property(TARGET caliper_cpp APPEND PROPERTY LINK_DEPENDS $<TARGET_FILE:caliper_cpp_posix>)
    target_link_options(caliper_cpp PRIVATE "LINKER:-load_hidden,$<TARGET_FILE:caliper_cpp_posix>")
    target_link_libraries(caliper_cpp PRIVATE ${device_target})
elseif(TARGET caliper_live_posix)
    target_link_libraries(caliper_cpp PRIVATE caliper_cpp_posix caliper_device)
    target_link_options(caliper_cpp PRIVATE "LINKER:--exclude-libs,$<TARGET_FILE_NAME:caliper_cpp_posix>")
endif()
target_link_libraries(caliper_cpp PRIVATE caliper_net caliper_app_paths caliper_sha256 caliper_audio_config)
if(UNIX)
    target_link_libraries(caliper_cpp PRIVATE ${CMAKE_DL_LIBS})
endif()
if(MSVC)
    target_compile_options(caliper_cpp PRIVATE /W3 /wd4251 /wd4275)
endif()

set_target_properties(caliper_cpp PROPERTIES
    OUTPUT_NAME caliper_cpp
    EXPORT_NAME "${CALIPER_CPP_EXPORT}"
    CXX_STANDARD ${CALIPER_CPP_STANDARD}
    CXX_STANDARD_REQUIRED ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)
if(APPLE)
    set_target_properties(caliper_cpp PROPERTIES
        BUILD_RPATH "@loader_path"
        INSTALL_RPATH "@loader_path"
    )
elseif(UNIX)
    set_target_properties(caliper_cpp PROPERTIES
        BUILD_RPATH "$ORIGIN"
        INSTALL_RPATH "$ORIGIN"
    )
endif()

# Caliper C++ Embed component (Caliper::Embed): header-only C++17 RAII wrapper
# (sdk/cpp/include/caliper/embed.hpp) over caliper_embed and Caliper::Caliper.
# Keep caliper_embed in its existing CaliperEmbedTargets export set so the
# standalone caliper-embed package (caliper_embed_install) stays unchanged.
if(TARGET caliper_embed)
    add_library(caliper_cpp_embed INTERFACE)
    add_library("${CALIPER_CPP_EMBED_TARGET}" ALIAS caliper_cpp_embed)
    target_include_directories(caliper_cpp_embed INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
    )
    target_link_libraries(caliper_cpp_embed INTERFACE
        caliper_embed
        "${CALIPER_CPP_TARGET}"
    )
    target_compile_features(caliper_cpp_embed INTERFACE cxx_std_${CALIPER_CPP_STANDARD})
endif()

# When configured standalone or after src/compute/producer is already available,
# also wire caliper_producer_shared and sdk/cpp/tests directly. In the root build,
# root CMakeLists.txt includes sdk/cpp/producer_and_tests.cmake after src/compute/producer.
if(NOT CALIPER_CPP_DEFER_PRODUCER_AND_TESTS)
    include("${CMAKE_CURRENT_SOURCE_DIR}/producer_and_tests.cmake")
endif()
