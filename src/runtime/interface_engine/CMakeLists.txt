# UI Pieces runtime libraries (docs/development/piece-interfaces.md):
#   caliper_ui_vm     Headless Luau strict checker, compiler, and sandboxed VM
#                     (zero Dear ImGui, ImPlot, GLFW, or GPU dependencies).
#   caliper_ui_vector Immediate-mode 2-D vector surface over Dear ImGui
#                     ImDrawList (triangulation, strokes, hit-testing, text).
#   caliper_ui_imgui  Shared Dear ImGui + ImPlot + Sternbild panel host and
#                     error card renderer (linked by native blueprint runtime
#                     and Emscripten web/wasm).

get_filename_component(_CALIPER_UI_PIECE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)

if(NOT COMMAND caliper_fetch_luau)
    set(_caliper_ui_saved_decl_only "${CALIPER_DEPENDENCIES_DECLARATIONS_ONLY}")
    set(_caliper_ui_had_decl_only FALSE)
    if(DEFINED CALIPER_DEPENDENCIES_DECLARATIONS_ONLY)
        set(_caliper_ui_had_decl_only TRUE)
    endif()
    set(CALIPER_DEPENDENCIES_DECLARATIONS_ONLY ON)
    include("${_CALIPER_UI_PIECE_ROOT}/cmake/Dependencies.cmake")
    if(_caliper_ui_had_decl_only)
        set(CALIPER_DEPENDENCIES_DECLARATIONS_ONLY "${_caliper_ui_saved_decl_only}")
    else()
        unset(CALIPER_DEPENDENCIES_DECLARATIONS_ONLY)
    endif()
endif()

caliper_fetch_luau()
caliper_fetch_nlohmann_json()

add_library(caliper_ui_vm STATIC
    luau_checks.cpp
    ui_anim.cpp
    ui_audio_vm.cpp
    ui_gestures.cpp
    ui_host_modules.cpp
    ui_lint.cpp
    ui_vm.cpp
    ui_vm_widgets.cpp
    ui_vm_graphics.cpp
)
target_include_directories(caliper_ui_vm PUBLIC
    ${_CALIPER_UI_PIECE_ROOT}/src
)
target_include_directories(caliper_ui_vm PRIVATE
    ${_CALIPER_UI_PIECE_ROOT}/sdk/instrument/include
)
target_link_libraries(caliper_ui_vm
    PUBLIC nlohmann_json::nlohmann_json
    PRIVATE Luau.VM Luau.Compiler Luau.Analysis
)
if(EMSCRIPTEN)
    target_compile_options(caliper_ui_vm PUBLIC -fwasm-exceptions)
endif()
set_target_properties(caliper_ui_vm PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    POSITION_INDEPENDENT_CODE ON
)

include(luau_text.cmake)
caliper_ui_luau_text_source(_caliper_ui_luau_text_cpp)
target_sources(caliper_ui_vm PRIVATE "${_caliper_ui_luau_text_cpp}")

if(CALIPER_WITH_BUILDER)
    # Only session hosts register the checks. An archive can discard a
    # constructor with no other references, so link its object directly.
    add_library(caliper_session_checks OBJECT session_checks.cpp)
    target_link_libraries(caliper_session_checks PUBLIC caliper_ui_vm caliper_builder_blueprint)
endif()

if(TARGET caliper::ui_stack)
    add_library(caliper_ui_vector STATIC
        ui_affine.cpp
        ui_draw_cursor.cpp
        ui_plane_geometry.cpp
        ui_tessellation.cpp
        ui_triangulation.cpp
        ui_vector.cpp
        ui_vector_batch.cpp
        ui_vector_hit.cpp
    )
    target_include_directories(caliper_ui_vector PUBLIC
        ${_CALIPER_UI_PIECE_ROOT}/src
    )
    target_link_libraries(caliper_ui_vector PUBLIC
        caliper::ui_stack
        caliper_thread_role
    )
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
        # The vector surface states its thread (src/protocol/base/thread_role.h), and the compiler checks the statement.
        target_compile_options(caliper_ui_vector PRIVATE -Wthread-safety -Werror=thread-safety)
    endif()
    if(EMSCRIPTEN)
        target_compile_options(caliper_ui_vector PUBLIC -fwasm-exceptions)
    endif()
    set_target_properties(caliper_ui_vector PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        POSITION_INDEPENDENT_CODE ON
    )

    add_library(caliper_ui_imgui STATIC
        ui_imgui.cpp
        ui_imgui_widgets.cpp
        ui_imgui_graphics.cpp
        ui_fonts.cpp
        ui_input.cpp
        ui_replay.cpp
    )
    target_link_libraries(caliper_ui_imgui PUBLIC
        caliper_ui_vm
        caliper_ui_vector
        caliper::ui_stack
        sternbild::tokens
    )
    if(TARGET caliper_sternbild_ui)
        target_link_libraries(caliper_ui_imgui PUBLIC caliper_sternbild_ui)
    endif()
    set_target_properties(caliper_ui_imgui PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        POSITION_INDEPENDENT_CODE ON
    )
elseif(TARGET caliper_view_layer)
    add_library(caliper_ui_vector STATIC
        ui_affine.cpp
        ui_draw_cursor.cpp
        ui_plane_geometry.cpp
        ui_tessellation.cpp
        ui_triangulation.cpp
        ui_vector.cpp
        ui_vector_batch.cpp
        ui_vector_hit.cpp
    )
    target_include_directories(caliper_ui_vector PUBLIC
        ${_CALIPER_UI_PIECE_ROOT}/src
    )
    target_link_libraries(caliper_ui_vector PUBLIC
        caliper_view_layer
    )
    if(EMSCRIPTEN)
        target_compile_options(caliper_ui_vector PUBLIC -fwasm-exceptions)
    endif()
    set_target_properties(caliper_ui_vector PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        POSITION_INDEPENDENT_CODE ON
    )

    add_library(caliper_ui_imgui STATIC
        ui_imgui.cpp
        ui_imgui_widgets.cpp
        ui_imgui_graphics.cpp
        ui_fonts.cpp
        ui_input.cpp
        ui_replay.cpp
    )
    target_link_libraries(caliper_ui_imgui PUBLIC
        caliper_ui_vm
        caliper_ui_vector
        caliper_view_layer
        sternbild::tokens
    )
    set_target_properties(caliper_ui_imgui PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        POSITION_INDEPENDENT_CODE ON
    )
endif()

if(TARGET caliper_ui_imgui AND NOT EMSCRIPTEN)
    find_package(Threads REQUIRED)
    target_sources(caliper_ui_imgui PRIVATE ui_service.cpp ui_live.cpp)
    target_link_libraries(caliper_ui_imgui PRIVATE Threads::Threads)
endif()
