# The Linux sanitizer build needs only the dependencies of these executables.
# Keep the build target and CTest selection together at the registration site.
add_custom_target(caliper_headless_tests)
option(CALIPER_SANITIZER_PLATFORM_ONLY "Leave portable unit suites to the Linux sanitizer jobs" OFF)

function(caliper_headless_test target)
    cmake_parse_arguments(ARG "KEEP_MAC" "" "TESTS" ${ARGN})
    if(NOT ARG_TESTS)
        set(ARG_TESTS ${target})
    endif()
    add_dependencies(caliper_headless_tests ${target})
    set_property(TEST ${ARG_TESTS} APPEND PROPERTY LABELS headless)
    # A mixed binary also exercises Mac platform code. Keep it in both builds.
    if(CALIPER_SANITIZER_PLATFORM_ONLY AND NOT ARG_KEEP_MAC)
        set_target_properties(${target} PROPERTIES EXCLUDE_FROM_ALL TRUE)
        set_property(TEST ${ARG_TESTS} APPEND PROPERTY LABELS linux_sanitizer)
    endif()
endfunction()
