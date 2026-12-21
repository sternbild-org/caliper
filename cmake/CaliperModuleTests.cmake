# Each executable owns its doctest registry. The shared main installs the
# long-test listener without a runtime clock or a graphics dependency.
caliper_fetch_doctest()
add_library(caliper_builder_test_main STATIC tests/support/builder/test_main.cpp)
target_link_libraries(caliper_builder_test_main PUBLIC doctest::doctest)

function(caliper_module_tests module)
    cmake_parse_arguments(ARG "" "" "SOURCES;LIBS" ${ARGN})
    set(target caliper_${module}_tests)
    add_executable(${target} ${ARG_SOURCES})
    target_link_libraries(${target} PRIVATE caliper_builder_test_main ${ARG_LIBS})
    target_compile_definitions(${target} PRIVATE CALIPER_TEST_SOURCE_ROOT="${PROJECT_SOURCE_DIR}")
    # Nightly cases have their own lane. A private data folder keeps each
    # executable out of the user's stores. Zero disables the CTest deadline.
    add_test(NAME ${target} COMMAND ${target} --test-suite-exclude=nightly)
    set_tests_properties(${target} PROPERTIES TIMEOUT 0 LABELS module
        ENVIRONMENT "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/${target}")
endfunction()
