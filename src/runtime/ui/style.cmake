# Sternbild house style (SPEC-sternbild.md, workstation revision): colour
# tokens, drawing helpers and font loading, one library that the caliper
# executable and the blueprint runtime (src/runtime/blueprint_runtime) both link, so the
# two share one copy of the faces sternbild::fonts() points to.
add_library(caliper_sternbild_ui STATIC
    src/runtime/ui/sternbild_theme.cpp
    src/runtime/ui/sternbild_fonts.cpp)
target_include_directories(caliper_sternbild_ui PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(caliper_sternbild_ui PUBLIC caliper::ui_stack caliper_app_paths sternbild::tokens)
# A development build also finds the house fonts where the token package keeps them.
if(NOT CALIPER_PACKAGE_BUILD)
    get_target_property(_sternbild_fonts_dir sternbild::tokens STERNBILD_FONTS_DIR)
    target_compile_definitions(caliper_sternbild_ui PRIVATE CALIPER_TOKEN_FONTS_DIR="${_sternbild_fonts_dir}")
endif()
set_target_properties(caliper_sternbild_ui PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
