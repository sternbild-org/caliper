# Each executable owns its doctest registry. The shared main installs the
# long-test listener without a runtime clock or a graphics dependency.
caliper_fetch_doctest()
add_subdirectory(tests/support)
add_library(caliper_builder_test_main STATIC tests/support/builder/test_main.cpp)
target_link_libraries(caliper_builder_test_main PUBLIC caliper_test_support)
target_include_directories(caliper_builder_test_main PRIVATE ${PROJECT_SOURCE_DIR}/src)

function(caliper_module_tests module)
    cmake_parse_arguments(ARG "KEEP_MAC" "" "SOURCES;LIBS" ${ARGN})
    set(target caliper_${module}_tests)
    add_executable(${target} ${ARG_SOURCES})
    # Module tests share the instrument fixtures. Their descriptor macros
    # use C++20 designated initializers. Portable libraries still target C++17.
    target_compile_features(${target} PRIVATE cxx_std_20)
    target_link_libraries(${target} PRIVATE caliper_builder_test_main ${ARG_LIBS})
    target_compile_definitions(${target} PRIVATE CALIPER_TEST_SOURCE_ROOT="${PROJECT_SOURCE_DIR}")
    # Nightly cases have their own lane. A private data folder keeps each
    # executable out of the user's stores. Zero disables the CTest deadline.
    add_test(NAME ${target} COMMAND ${target} --test-suite-exclude=nightly,gpu)
    set_tests_properties(${target} PROPERTIES TIMEOUT 0 LABELS module
        ENVIRONMENT "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/${target}")
    if(ARG_KEEP_MAC)
        caliper_headless_test(${target} KEEP_MAC)
    else()
        caliper_headless_test(${target})
    endif()
endfunction()

# Device cases share the module executable. Only their entry needs a GPU.
function(caliper_module_gpu_cases target)
    add_test(NAME ${target}_gpu COMMAND ${target} --test-suite=gpu)
    set_tests_properties(${target}_gpu PROPERTIES LABELS gpu TIMEOUT 0 RESOURCE_LOCK gpu SKIP_RETURN_CODE 77
        ENVIRONMENT "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/${target}_gpu")
    caliper_headless_test(${target} KEEP_MAC TESTS ${target}_gpu)
endfunction()

# A mixed binary keeps its behavior cases in the merge lane.
# Its nightly entry runs only cases marked with doctest::test_suite("nightly").
function(caliper_nightly_cases name)
    add_test(NAME ${name}_nightly COMMAND ${name} --test-suite=nightly)
    foreach(prop LABELS ENVIRONMENT SKIP_RETURN_CODE RESOURCE_LOCK RUN_SERIAL TIMEOUT)
        get_test_property(${name} ${prop} value)
        if(NOT value STREQUAL "NOTFOUND")
            set_tests_properties(${name}_nightly PROPERTIES ${prop} "${value}")
        endif()
    endforeach()
    set_property(TEST ${name}_nightly APPEND PROPERTY LABELS nightly)
endfunction()

# The app-data guard's marker (src/protocol/base/app_paths.h, THE GUARD): every test binary
# that can open the stores links it, so a run without CALIPER_DATA_DIR, from a
# shell or an IDE, stops instead of using your own app-data folder. An object
# library, so its static initializer is always linked in.
add_library(caliper_test_run_marker OBJECT tests/support/test_run_marker.cpp)
target_link_libraries(caliper_test_run_marker PRIVATE caliper_app_paths)
