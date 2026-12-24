# Locale APIs differ between the Microsoft CRT and POSIX.
if(WIN32)
    set(_net_api win)
else()
    set(_net_api posix)
endif()

# Native clients and WebAssembly decode the same frames. The browser provides
# its own transport, so the codec has no socket dependency.
add_library(caliper_wire STATIC
    ${CMAKE_CURRENT_LIST_DIR}/wire.cpp
    ${CMAKE_CURRENT_LIST_DIR}/wire_controls.cpp
    ${CMAKE_CURRENT_LIST_DIR}/wire_scene.cpp
    ${CMAKE_CURRENT_LIST_DIR}/wire_timelines.cpp
    ${CMAKE_CURRENT_LIST_DIR}/wire_programs.cpp
    ${CMAKE_CURRENT_LIST_DIR}/platform/decimal_${_net_api}.cpp
    ${CMAKE_CURRENT_LIST_DIR}/json.cpp)
target_include_directories(caliper_wire PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/../..
    ${CMAKE_CURRENT_LIST_DIR}/../../../sdk/c/include)
# The codec uses string_view and goes into the shared sender library.
target_compile_features(caliper_wire PUBLIC cxx_std_17)
set_target_properties(caliper_wire PROPERTIES POSITION_INDEPENDENT_CODE ON)
