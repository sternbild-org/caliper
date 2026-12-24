# Desktop miniaudio playback engine (src/runtime/audio/audio_engine.cpp).
# Linked only into desktop playback targets (caliper, caliper_blueprint_runtime,
# and test_audio_engine). Headless libraries (caliper_host_lib, caliper_sdk,
# caliper_ui_vm, caliper_view_layer) stay free of OS audio link dependencies.

if(TARGET caliper_audio_engine)
    return()
endif()

get_filename_component(_CALIPER_AUDIO_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)


include("${_CALIPER_AUDIO_ROOT}/src/compute/live/audio.cmake")
add_library(caliper_audio_engine STATIC
    "${_CALIPER_AUDIO_ROOT}/src/runtime/audio/audio_engine.cpp"
)
target_link_libraries(caliper_audio_engine PUBLIC caliper_audio_config)
target_include_directories(caliper_audio_engine PUBLIC
    "${_CALIPER_AUDIO_ROOT}/src"
)
target_include_directories(caliper_audio_engine SYSTEM PRIVATE
    "${_CALIPER_AUDIO_ROOT}/third_party/miniaudio"
)
set_target_properties(caliper_audio_engine PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    POSITION_INDEPENDENT_CODE ON
)
if(NOT MSVC)
    target_compile_options(caliper_audio_engine PRIVATE -Wall -Wextra)
endif()

if(APPLE)
    # The Mac links CoreAudio directly. miniaudio must use those symbols.
    target_compile_definitions(caliper_audio_engine PRIVATE MA_NO_RUNTIME_LINKING)
    target_link_libraries(caliper_audio_engine PRIVATE
        "-framework CoreAudio"
        "-framework AudioToolbox"
        "-framework CoreFoundation"
    )
elseif(WIN32)
    # Windows SDK min and max macros conflict with the C++ overloads.
    target_compile_definitions(caliper_audio_engine PRIVATE NOMINMAX)
    target_link_libraries(caliper_audio_engine PRIVATE ole32)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Threads REQUIRED)
    target_link_libraries(caliper_audio_engine PRIVATE
        ${CMAKE_DL_LIBS}
        Threads::Threads
        m
    )
endif()
