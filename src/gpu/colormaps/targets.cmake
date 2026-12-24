# Native renderers and browser fixtures need the same CPU reference.
# The standalone browser job needs only the public instrument headers.
add_library(caliper_colormaps STATIC ${CMAKE_CURRENT_LIST_DIR}/colormap_ref.cpp)
target_include_directories(caliper_colormaps PUBLIC ${CMAKE_CURRENT_LIST_DIR}/../..)
if(TARGET caliper::sdk)
    target_link_libraries(caliper_colormaps PUBLIC caliper::sdk)
else()
    target_include_directories(caliper_colormaps PUBLIC ${CMAKE_CURRENT_LIST_DIR}/../../../sdk/instrument/include)
endif()
# The generated tables use C++17 inline variables. The embed library links the archive.
target_compile_features(caliper_colormaps PUBLIC cxx_std_17)
set_target_properties(caliper_colormaps PROPERTIES POSITION_INDEPENDENT_CODE ON)
