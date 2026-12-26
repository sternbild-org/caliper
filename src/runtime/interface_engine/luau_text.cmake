# caliper_ui_luau_text_source(<out_var>): sets <out_var> to a C++ source that defines
# the text of each Luau file of the interface engine. The native build and the browser
# module (web/wasm/CMakeLists.txt) both call it, thus both embed the same files. A
# changed file writes the source again, because the command depends on each file.
function(caliper_ui_luau_text_source out_var)
    set(_dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    get_filename_component(_embed "${_dir}/../../../cmake/embed_text.cmake" ABSOLUTE)
    set(_out "${CMAKE_CURRENT_BINARY_DIR}/generated/caliper_ui_luau_text.cpp")
    set(_texts
        "kStateTypedSource=${_dir}/host_modules/state_typed.luau"
        "kAxisSource=${_dir}/host_modules/axis.luau"
        "kColorbarSource=${_dir}/host_modules/colorbar.luau"
        "kLegendSource=${_dir}/host_modules/legend.luau"
        "kClassBarsSource=${_dir}/host_modules/class_bars.luau"
        "kTensorViewSource=${_dir}/host_modules/tensor_view.luau"
        "kUiPieceDefinitions=${_dir}/ui_defs.d.luau"
        "kUiAudioDefinitions=${_dir}/ui_audio_defs.d.luau")
    set(_headers
        runtime/interface_engine/ui_host_modules_internal.h
        runtime/interface_engine/ui_defs.h
        runtime/interface_engine/ui_audio_defs.h)
    list(TRANSFORM _texts REPLACE "^[^=]+=" "" OUTPUT_VARIABLE _files)
    add_custom_command(OUTPUT "${_out}"
        COMMAND ${CMAKE_COMMAND} "-DOUT=${_out}" "-DHEADERS=${_headers}" -DNAMESPACE=caliper_ui
                "-DTEXTS=${_texts}" -P "${_embed}"
        DEPENDS "${_embed}" ${_files}
        COMMENT "Embedding the Luau text of the interface engine"
        VERBATIM)
    set(${out_var} "${_out}" PARENT_SCOPE)
endfunction()
