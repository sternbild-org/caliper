# The host and the builder both install stop handlers.
# The standalone builder also enters here without the host services.
include_guard(GLOBAL)
if(WIN32)
    add_library(caliper_signal_handler STATIC "${CMAKE_CURRENT_LIST_DIR}/signal_handler_win.cpp")
else()
    add_library(caliper_signal_handler STATIC "${CMAKE_CURRENT_LIST_DIR}/signal_handler_posix.cpp")
endif()
target_include_directories(caliper_signal_handler PUBLIC "${CMAKE_CURRENT_LIST_DIR}/../..")
target_compile_features(caliper_signal_handler PUBLIC cxx_std_17)
set_target_properties(caliper_signal_handler PROPERTIES POSITION_INDEPENDENT_CODE ON)
