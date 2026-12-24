# Both processes use the same Arrow codec and shared memory transport.
set(_surface_dir ${CMAKE_CURRENT_LIST_DIR})
include(${_surface_dir}/arrow.cmake)
add_library(caliper_process_services STATIC
    ${_surface_dir}/arrow_stream.cpp
    ${_surface_dir}/data_connection.cpp
    ${_surface_dir}/feed_proxy.cpp
    ${_surface_dir}/remote_jobs.cpp
    ${_surface_dir}/service_client.cpp
    ${_surface_dir}/service_server.cpp
    ${_surface_dir}/store_proxy.cpp)
# The server calls the live host's service tables. Only its data connection
# uses DuckDB internals, and the stream codec uses Arrow headers.
target_link_libraries(caliper_process_services PUBLIC libcaliper PRIVATE
    caliper_stores ${CALIPER_DUCKDB_LIBS} arrow_static)
target_include_directories(caliper_process_services PRIVATE
    ${apache_arrow_SOURCE_DIR}/cpp/src ${apache_arrow_BINARY_DIR}/src)

add_executable(caliper-instrument-host)
add_library(caliper_surface STATIC)
add_library(caliper_shared_surface STATIC)
target_link_libraries(caliper_shared_surface PUBLIC caliper_gfx)
target_link_libraries(caliper_surface PUBLIC caliper_shared_surface caliper_process_services
    PRIVATE caliper_child_process caliper_ui_imgui)
target_link_libraries(caliper-instrument-host PRIVATE caliper_shared_surface caliper_process_services)
caliper_host_paths(caliper-instrument-host)
if(APPLE)
    include(${_surface_dir}/surface.cmake)
else()
    include(${_surface_dir}/surface_linux.cmake)
endif()
