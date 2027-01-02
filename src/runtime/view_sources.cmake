# The browser and native views use the same scene arithmetic, draw code
# and UI. The browser supplies its own window and panel data.
set(_runtime_dir "${CMAKE_CURRENT_LIST_DIR}")
# The browser builds a view without the native loader or a local live session.
set(CALIPER_EMBED_VIEWS ${_runtime_dir}/embed/embed_views.cpp)
set(CALIPER_LIVE_FALLBACK ${_runtime_dir}/live/live_unsupported.cpp)
set(CALIPER_TENSOR_BRIDGE ${_runtime_dir}/tensor_bridge/tensor_bridge.cpp)
# The page owns the draw host. Individual views also need the piece converters.
set(CALIPER_DRAW_HOST ${_runtime_dir}/draw/draw_host.cpp)
set(CALIPER_SCENE_PIECES ${_runtime_dir}/draw/scene_pieces.cpp)
set(CALIPER_LIBRARY_PIECES ${_runtime_dir}/draw/library_pieces.cpp)
set(CALIPER_DRAW_FEATURE CALIPER_HAVE_DRAW=1)
set(CALIPER_SCENE_FEATURE CALIPER_HAVE_SCENE_PIECES=1)
set(CALIPER_LIBRARY_FEATURE CALIPER_HAVE_LIBRARY_PIECES=1)
set(CALIPER_DRAW_FEATURES ${CALIPER_DRAW_FEATURE} ${CALIPER_SCENE_FEATURE} ${CALIPER_LIBRARY_FEATURE})
# Scalar WebAssembly has no fused multiply-add. Keep the same camera arithmetic on the host.
set(CALIPER_SCENE_FP -ffp-contract=off)
# The interface engine of the app cuts its texts with this part and links no graphics layer.
set(CALIPER_LABEL_SOURCES ${_runtime_dir}/scene/label_layout.cpp)
set(CALIPER_SCENE_MATH
    ${_runtime_dir}/scene/scene_tree.cpp
    ${_runtime_dir}/scene/camera.cpp
    ${_runtime_dir}/scene/labels.cpp
    ${_runtime_dir}/scene/pick.cpp)
set(CALIPER_SCENE_SOURCES
    ${_runtime_dir}/scene/path.cpp
    ${CALIPER_SCENE_MATH}
    ${_runtime_dir}/scene/scale_bar.cpp)
# The graphics tests also compile this part with a fixture canvas.
set(CALIPER_SCENE_VIEW_SOURCES
    ${_runtime_dir}/live/live_scene.cpp
    ${_runtime_dir}/live/scene_legacy.cpp
    ${_runtime_dir}/live/scene_piece_form.cpp)
set(CALIPER_UI_SCENE_SOURCES
    ${_runtime_dir}/live/source_texture_cache.cpp
    ${_runtime_dir}/live/scene_source_snapshot.cpp
    ${_runtime_dir}/live/viewport_picks.cpp
    ${_runtime_dir}/live/staged_marks.cpp
    ${_runtime_dir}/live/viewport_key_masks.cpp
    ${_runtime_dir}/live/viewport_projection.cpp
    ${_runtime_dir}/live/viewport_overlays.cpp
    ${_runtime_dir}/live/scene_digest.cpp
    ${_runtime_dir}/live/scene_source_columns.cpp
    ${_runtime_dir}/live/ui_scene_host.cpp)
set(CALIPER_VIEW_SOURCES
    ${_runtime_dir}/live/live_panel_gesture.cpp
    ${_runtime_dir}/live/live_panel_events.cpp
    ${_runtime_dir}/live/live_point_selection.cpp
    ${_runtime_dir}/live/live_points_box.cpp
    ${_runtime_dir}/live/live_point_pick.cpp
    ${CALIPER_SCENE_VIEW_SOURCES}
    ${_runtime_dir}/live/live_auto_range.cpp
    ${_runtime_dir}/live/live_panel_link.cpp
    ${_runtime_dir}/live/live_audio_payload.cpp
    ${_runtime_dir}/live/live_value_payload.cpp
    ${_runtime_dir}/live/live_texture_payload.cpp
    ${_runtime_dir}/live/live_points.cpp
    ${_runtime_dir}/live/live_points_payload.cpp
    ${_runtime_dir}/live/live_points_panel.cpp
    ${_runtime_dir}/live/live_snapshot_check.cpp
    ${_runtime_dir}/live/live_panel_store.cpp
    ${_runtime_dir}/live/live_panel_grid.cpp
    ${_runtime_dir}/live/live_panel_chrome.cpp
    ${_runtime_dir}/live/live_plots.cpp
    ${_runtime_dir}/live/live_images.cpp
    ${_runtime_dir}/live/live_scene_panel.cpp
    ${_runtime_dir}/live/live_views_draw.cpp
    ${_runtime_dir}/live/live_views_scene.cpp
    ${_runtime_dir}/live/scene_overlays.cpp)
set(CALIPER_DRAW_SOURCES
    ${_runtime_dir}/draw/draw_runtime.cpp
    ${_runtime_dir}/draw/draw_pick.cpp
    ${_runtime_dir}/draw/draw_text.cpp
    ${_runtime_dir}/draw/key_mask.cpp)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND CALIPER_DRAW_SOURCES ${_runtime_dir}/draw/platform/region_program_linux.cpp)
else()
    list(APPEND CALIPER_DRAW_SOURCES ${_runtime_dir}/draw/platform/region_program_inline.cpp)
endif()
if(EMSCRIPTEN)
    # The browser compiles the bridge directly. Native targets link caliper_tensor_extent.
    list(APPEND CALIPER_VIEW_SOURCES ${_runtime_dir}/renderer/tensor_extent.cpp)
    list(APPEND CALIPER_DRAW_SOURCES ${_runtime_dir}/draw/platform/poll_web.cpp)
else()
    list(APPEND CALIPER_DRAW_SOURCES ${_runtime_dir}/draw/platform/poll_native.cpp)
endif()
set(CALIPER_STYLE_SOURCES
    ${_runtime_dir}/ui/sternbild_theme.cpp
    ${_runtime_dir}/ui/sternbild_fonts.cpp
    ${_runtime_dir}/ui/run_heartbeat.cpp
    ${_runtime_dir}/ui/window_bars.cpp
    ${_runtime_dir}/ui/save_question.cpp)
if(APPLE)
    list(APPEND CALIPER_STYLE_SOURCES ${_runtime_dir}/ui/platform/symbol_face_mac.cpp)
else()
    list(APPEND CALIPER_STYLE_SOURCES ${_runtime_dir}/ui/platform/symbol_face_none.cpp)
endif()

set(_engine "${_runtime_dir}/interface_engine")
set(CALIPER_VM_SOURCES
    ${_engine}/luau_checks.cpp
    ${_engine}/ui_anim.cpp
    ${_engine}/ui_audio_vm.cpp
    ${_engine}/ui_gestures.cpp
    ${_engine}/ui_host_modules.cpp
    ${_engine}/ui_lint.cpp
    ${_engine}/ui_piece_check.cpp
    ${_engine}/ui_colormap.cpp
    ${_engine}/ui_backend.cpp
    ${_engine}/ui_raw_source.cpp
    ${_engine}/ui_source_table.cpp
    ${_engine}/ui_vm_args.cpp
    ${_engine}/ui_theme_library.cpp
    ${_engine}/ui_canvas_path.cpp
    ${_engine}/ui_draw_scope.cpp
    ${_engine}/ui_plot_library.cpp
    ${_engine}/ui_scene_library.cpp
    ${_engine}/ui_layout_scope.cpp
    ${_engine}/ui_pick_value.cpp
    ${_engine}/ui_number_format.cpp
    ${_engine}/ui_image_raster.cpp
    ${_engine}/ui_params_library.cpp
    ${_engine}/ui_cursor_library.cpp
    ${_engine}/ui_frame_guard.cpp
    ${_engine}/ui_luau_value.cpp
    ${_engine}/ui_state_library.cpp
    ${_engine}/ui_sources_library.cpp
    ${_engine}/ui_picks_library.cpp
    ${_engine}/ui_cmd_library.cpp
    ${_engine}/ui_pick_writes.cpp
    ${_engine}/ui_vm.cpp
    ${_engine}/ui_widgets_library.cpp
    ${_engine}/ui_canvas_library.cpp)
if(EMSCRIPTEN)
    list(APPEND CALIPER_VM_SOURCES ${_engine}/platform/schedule_web.cpp)
else()
    list(APPEND CALIPER_VM_SOURCES ${_engine}/platform/schedule_native.cpp)
endif()
set(CALIPER_VM_LIBS Luau.VM Luau.Compiler Luau.Analysis)
set(CALIPER_VECTOR_SOURCES
    ${_engine}/ui_affine.cpp
    ${_engine}/ui_plane_geometry.cpp
    ${_engine}/ui_tessellation.cpp
    ${_engine}/ui_triangulation.cpp
    ${_engine}/ui_vector.cpp
    ${_engine}/ui_vector_batch.cpp
    ${_engine}/ui_vector_hit.cpp)
set(CALIPER_PANEL_SOURCES
    ${_engine}/ui_imgui.cpp
    ${_engine}/ui_imgui_look.cpp
    ${_engine}/ui_imgui_pointer.cpp
    ${_engine}/ui_piece_context_scope.cpp
    ${_engine}/ui_panel_loading.cpp
    ${_engine}/ui_piece_frame.cpp
    ${_engine}/ui_panel_publication.cpp
    ${_engine}/ui_panel_host.cpp
    ${_engine}/ui_imgui_key_marks.cpp
    ${_engine}/ui_text_layout.cpp
    ${_engine}/ui_piece_body.cpp
    ${_engine}/ui_image_texture_pool.cpp
    ${_engine}/ui_browser_panel_control.cpp
    ${_engine}/ui_panel_status.cpp
    ${_engine}/ui_foreign_review_card.cpp
    ${_engine}/ui_source_image_rgba.cpp
    ${_engine}/ui_imgui_controls.cpp
    ${_engine}/ui_imgui_images.cpp
    ${_engine}/ui_imgui_table.cpp
    ${_engine}/ui_imgui_area.cpp
    ${_engine}/ui_imgui_sliders.cpp
    ${_engine}/ui_slider_drag.cpp
    ${_engine}/ui_imgui_field_row.cpp
    ${_engine}/ui_imgui_flow.cpp
    ${_engine}/ui_text_regions.cpp
    ${_engine}/ui_imgui_canvas.cpp
    ${_engine}/ui_draw_surface.cpp
    ${_engine}/ui_imgui_plot.cpp
    ${_engine}/ui_imgui_scene.cpp
    ${_engine}/ui_imgui_plot3d.cpp
    ${_engine}/ui_theme_values.cpp
    ${_engine}/ui_point_source.cpp
    ${_engine}/ui_fonts.cpp
    ${_engine}/ui_input.cpp
    ${_engine}/ui_replay.cpp)
set(_page "${_runtime_dir}/blueprint_runtime")
if(EMSCRIPTEN)
    list(APPEND CALIPER_PANEL_SOURCES ${_engine}/platform/worker_web.cpp)
else()
    list(APPEND CALIPER_PANEL_SOURCES ${_engine}/platform/worker_native.cpp)
endif()
set(CALIPER_PAGE_SOURCES
    ${_page}/approval_strip.cpp
    ${_page}/blueprint_annotations.cpp
    ${_page}/blueprint_controls.cpp
    ${_page}/blueprint_entities.cpp
    ${_page}/blueprint_layout.cpp
    ${_page}/blueprint_mirror.cpp
    ${_page}/page_pen.cpp
    ${_page}/blueprint_prepare.cpp
    ${_page}/blueprint_runtime.cpp
    ${_page}/blueprint_shortcuts.cpp
    ${_page}/blueprint_transport.cpp
    ${_page}/component_kit.cpp
    ${_page}/diff_card.cpp
    ${_page}/instrument_draw.cpp
    ${_page}/page_approval_cards.cpp
    ${_runtime_dir}/loading/workspace_loading_surfaces.cpp)
unset(_engine)
unset(_runtime_dir)
if(EMSCRIPTEN)
    list(APPEND CALIPER_PAGE_SOURCES ${_page}/platform/frame_binding_web.cpp)
else()
    list(APPEND CALIPER_PAGE_SOURCES ${_page}/platform/frame_binding_native.cpp)
endif()
unset(_page)
