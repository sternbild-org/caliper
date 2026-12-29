# The instrument host and the standalone builder share the command validator.
include_guard(GLOBAL)
caliper_fetch_nlohmann_json()
add_library(caliper_checked_input STATIC
    "${CMAKE_CURRENT_LIST_DIR}/checked_input.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/schema.cpp")
target_include_directories(caliper_checked_input PUBLIC "${CMAKE_CURRENT_LIST_DIR}/../..")
target_link_libraries(caliper_checked_input PUBLIC nlohmann_json::nlohmann_json)
target_compile_features(caliper_checked_input PUBLIC cxx_std_17)
set_target_properties(caliper_checked_input PROPERTIES POSITION_INDEPENDENT_CODE ON)
