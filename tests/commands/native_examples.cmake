# Build the projects that readers copy. The Linux build exposes the same C
# interface through the core but does not export a separate embed package.
add_subdirectory("${CMAKE_SOURCE_DIR}/examples/tensor_views" examples/tensor_views)
add_subdirectory("${CMAKE_SOURCE_DIR}/examples/fixture_instrument" examples/fixture_instrument)

function(caliper_embed_example suite folder program)
    add_subdirectory("${CMAKE_SOURCE_DIR}/${folder}" "${folder}")
    # Compile the same entry point into the suite. Only the suite owns main.
    get_target_property(sources ${program} SOURCES)
    list(TRANSFORM sources PREPEND "${CMAKE_SOURCE_DIR}/${folder}/")
    set_source_files_properties(${sources} TARGET_DIRECTORY ${suite}
        PROPERTIES COMPILE_DEFINITIONS "main=${program}_example")
    target_sources(${suite} PRIVATE ${sources})
endfunction()

if(NOT TARGET caliper::embed)
    add_library(caliper::embed INTERFACE IMPORTED)
    set_property(TARGET caliper::embed PROPERTY INTERFACE_LINK_LIBRARIES libcaliper)
endif()
caliper_embed_example(caliper_embed_tests "examples/offscreen_canvas" my_embedder)
caliper_embed_example(caliper_embed_tests "examples/host_metrics" host_metrics)
target_include_directories(caliper_embed_tests PRIVATE "${CMAKE_SOURCE_DIR}/tests")
target_sources(caliper_embed_tests PRIVATE interface/test_embed_examples.cpp)

if(TARGET caliper_cpp_embed_tests)
    caliper_embed_example(caliper_cpp_embed_tests "examples/offscreen_png" my_viewer)
    target_sources(caliper_cpp_embed_tests PRIVATE "${CMAKE_SOURCE_DIR}/sdk/cpp/tests/test_png_example.cpp")
endif()
