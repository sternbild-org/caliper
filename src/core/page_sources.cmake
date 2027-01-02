# Caliper Web reads the blueprint and the page state. Files that need
# a local workspace or command server stay in the native targets.
set(_core_dir "${CMAKE_CURRENT_LIST_DIR}")
# The page computes layout and formats bound text without the native validator.
set(CALIPER_PAGE_LAYOUT ${_core_dir}/blueprint/layout.cpp)
set(CALIPER_PAGE_TEXT ${_core_dir}/text/bound_text.cpp)
# Platforms without event timestamps use the same empty sample.
set(CALIPER_MOUSE_FALLBACK ${_core_dir}/platform/mouse_latency_unsupported.cpp)
set(CALIPER_BLUEPRINT_READER_SOURCES
    ${_core_dir}/blueprint/annotation.cpp
    ${_core_dir}/blueprint/colormaps.cpp
    ${_core_dir}/blueprint/common.cpp
    ${_core_dir}/blueprint/control.cpp
    ${_core_dir}/blueprint/entity.cpp
    ${_core_dir}/blueprint/json_form.cpp
    ${_core_dir}/blueprint/reference.cpp
    ${_core_dir}/blueprint/blueprint.cpp
    ${_core_dir}/blueprint/state.cpp
    ${_core_dir}/blueprint/toml_form.cpp)
set(CALIPER_PAGE_CATALOG ${_core_dir}/catalog/catalog_entry.cpp ${_core_dir}/catalog/text_util.cpp)
set(CALIPER_PAGE_COMMANDS ${_core_dir}/commands/command.cpp ${_core_dir}/commands/sha256.cpp)
set(CALIPER_PAGE_TENSORS ${_core_dir}/loaders/tensor.cpp ${_core_dir}/loaders/tensor_ops.cpp)
# Both the loader and browser page runtime own tensor ranges. Emscripten
# supplies the POSIX mapping API for its virtual file system.
if(WIN32)
    list(APPEND CALIPER_PAGE_TENSORS ${_core_dir}/loaders/platform/tensor_win.cpp)
else()
    list(APPEND CALIPER_PAGE_TENSORS ${_core_dir}/loaders/platform/tensor_posix.cpp)
endif()
set(CALIPER_PAGE_STATE
    ${_core_dir}/session/evaluation_scope.cpp
    ${_core_dir}/session/event.cpp
    ${_core_dir}/session/history.cpp
    ${_core_dir}/session/cursor.cpp
    ${_core_dir}/session/kept_steps.cpp
    ${_core_dir}/session/page_snapshot.cpp
    ${_core_dir}/session/panel_snapshot.cpp
    ${_core_dir}/session/piece_library.cpp
    ${_core_dir}/session/resolve_served.cpp
    ${_core_dir}/session/run_control.cpp
    ${_core_dir}/session/shown_panel.cpp
    ${_core_dir}/session/values.cpp)
unset(_core_dir)
