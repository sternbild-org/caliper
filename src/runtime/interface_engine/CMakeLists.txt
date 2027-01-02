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

include("${_CALIPER_UI_PIECE_ROOT}/src/compute/live/audio.cmake")
add_library(caliper_ui_vm STATIC ${CALIPER_VM_SOURCES})
target_include_directories(caliper_ui_vm PUBLIC
    ${_CALIPER_UI_PIECE_ROOT}/src
)
target_include_directories(caliper_ui_vm PRIVATE
    ${_CALIPER_UI_PIECE_ROOT}/sdk/instrument/include
)
target_link_libraries(caliper_ui_vm
    PUBLIC nlohmann_json::nlohmann_json
    PRIVATE caliper_audio_config caliper_system ${CALIPER_VM_LIBS}
)
if(EMSCRIPTEN)
    target_compile_options(caliper_ui_vm PUBLIC ${CALIPER_WASM_EXCEPTIONS})
endif()
set_target_properties(caliper_ui_vm PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    POSITION_INDEPENDENT_CODE ON
)

include(luau_text.cmake)
caliper_ui_luau_text_source(_caliper_ui_luau_text_cpp)
target_sources(caliper_ui_vm PRIVATE "${_caliper_ui_luau_text_cpp}")

# The browser supplies the graphics context through its view layer.
if(TARGET caliper::ui_stack)
    set(_ui_stack caliper::ui_stack)
elseif(TARGET caliper_view_layer)
    set(_ui_stack caliper_view_layer)
else()
    # A compiler-only build has no ImGui context.
    return()
endif()

add_library(caliper_ui_vector STATIC ${CALIPER_VECTOR_SOURCES})
target_include_directories(caliper_ui_vector PUBLIC ${_CALIPER_UI_PIECE_ROOT}/src)
target_link_libraries(caliper_ui_vector PUBLIC ${_ui_stack} caliper_thread_role)
if(EMSCRIPTEN)
    # The browser and its callers must use the same WebAssembly exception ABI.
    target_compile_options(caliper_ui_vector PUBLIC ${CALIPER_WASM_EXCEPTIONS})
endif()
add_library(caliper_ui_imgui STATIC ${CALIPER_PANEL_SOURCES})
target_link_libraries(caliper_ui_imgui PUBLIC caliper_ui_vm caliper_ui_vector sternbild::tokens)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
    # Check the thread role before each access to a guarded surface or panel field.
    target_compile_options(caliper_ui_vector PRIVATE -Wthread-safety -Werror=thread-safety)
    target_compile_options(caliper_ui_imgui PRIVATE -Wthread-safety -Werror=thread-safety)
endif()
if(TARGET caliper_sternbild_ui)
    target_link_libraries(caliper_ui_imgui PUBLIC caliper_sternbild_ui)
endif()
# The embed library needs relocatable code. The UI uses C++17 string views.
set_target_properties(caliper_ui_vector caliper_ui_imgui PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)

# Only native panels can subscribe to local services.
if(NOT EMSCRIPTEN)
    find_package(Threads REQUIRED)
    target_sources(caliper_ui_imgui PRIVATE ui_service.cpp)
    # The browser module compiles the label layout into caliper_view_layer.
    target_link_libraries(caliper_ui_imgui PRIVATE Threads::Threads caliper_label_layout)
endif()
