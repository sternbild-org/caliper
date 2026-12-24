# The live reader and VM both need audio preferences without a playback engine.
include_guard(GLOBAL)
if(EMSCRIPTEN)
    set(_audio_gate audio_gate_web.cpp)
else()
    set(_audio_gate audio_gate_native.cpp)
endif()
add_library(caliper_audio_config STATIC "${CMAKE_CURRENT_LIST_DIR}/platform/${_audio_gate}")
target_include_directories(caliper_audio_config PUBLIC "${CMAKE_CURRENT_LIST_DIR}/../..")
target_compile_features(caliper_audio_config PUBLIC cxx_std_17)
# Both the embed library and the Python live module use this configuration.
set_target_properties(caliper_audio_config PROPERTIES POSITION_INDEPENDENT_CODE ON)
