# Native clients link both groups. The Web view needs the composer,
# and its page runtime adds the program sandbox.
include("${CMAKE_CURRENT_LIST_DIR}/programs_text.cmake")
caliper_programs_text_source(_caliper_programs_text_cpp)
set(CALIPER_COMPOSER_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/pieces.cpp
    ${CMAKE_CURRENT_LIST_DIR}/piece_checks.cpp
    ${CMAKE_CURRENT_LIST_DIR}/compose_draw.cpp
    "${_caliper_programs_text_cpp}")
set(CALIPER_SANDBOX_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/compose_derive.cpp
    ${CMAKE_CURRENT_LIST_DIR}/piece_reflection.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sandbox.cpp)
