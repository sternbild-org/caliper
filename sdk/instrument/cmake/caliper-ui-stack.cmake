# caliper::ui_stack for an instrument built against the installed SDK.
#
# The package ships the pinned sources of ImGui, ImPlot, ImPlot3D and
# ImGuiFileDialog. The consumer compiles them into one static library
# with position-independent code and the same definitions as the host
# (CALIPER_UI_STACK_DEFINITIONS). Prebuilt
# static libraries would tie every instrument to the compiler, standard library,
# build type and CRT the SDK was built with: on Windows a Release /MD library
# fails to link into a Debug instrument, and ImGuiFileDialog uses the STL. Sources
# compiled with the instrument's own toolchain avoid that, and the UI-stack hash
# still names exactly what was compiled. The cost is a few seconds of compile
# time per instrument build folder.
#
# No GLFW or ImGui backend is part of it: an instrument draws into the
# host's ImGui context and never talks to a window or a graphics API.

# The host needs the source name for the hash and install rules. Only the
# installed package creates the target in the consumer's build.
set(_caliper_igfd_source ImGuiFileDialog.cpp)
# Both builds link the UI objects into shared instrument libraries.
set(_caliper_ui_stack_pic ON)

function(_caliper_add_sdk_ui_stack)
    get_filename_component(_caliper_ui_root
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../../${_caliper_ui_stack_dir}" ABSOLUTE)
    add_library(caliper_sdk_ui_stack STATIC EXCLUDE_FROM_ALL
        "${_caliper_ui_root}/imgui/imgui.cpp"
        "${_caliper_ui_root}/imgui/imgui_demo.cpp"
        "${_caliper_ui_root}/imgui/caliper_imgui_draw.cpp"
        "${_caliper_ui_root}/imgui/imgui_tables.cpp"
        "${_caliper_ui_root}/imgui/imgui_widgets.cpp"
        "${_caliper_ui_root}/implot/implot.cpp"
        "${_caliper_ui_root}/implot/implot_items.cpp"
        "${_caliper_ui_root}/implot/implot_demo.cpp"
        "${_caliper_ui_root}/implot3d/implot3d.cpp"
        "${_caliper_ui_root}/implot3d/implot3d_items.cpp"
        "${_caliper_ui_root}/implot3d/implot3d_meshes.cpp"
        "${_caliper_ui_root}/implot3d/implot3d_demo.cpp"
        "${_caliper_ui_root}/ImGuiFileDialog/${_caliper_igfd_source}")
    target_include_directories(caliper_sdk_ui_stack PUBLIC
        "${_caliper_ui_root}/imgui"
        "${_caliper_ui_root}/implot"
        "${_caliper_ui_root}/implot3d"
        "${_caliper_ui_root}/ImGuiFileDialog")
    if(CALIPER_UI_STACK_DEFINITIONS)
        target_compile_definitions(caliper_sdk_ui_stack PUBLIC ${CALIPER_UI_STACK_DEFINITIONS})
    endif()
    if(UNIX)
        # ImGuiFileDialog's own CMake adds the same flag.
        target_compile_options(caliper_sdk_ui_stack PRIVATE -Wno-unknown-pragmas)
    endif()
    set_target_properties(caliper_sdk_ui_stack PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        POSITION_INDEPENDENT_CODE ${_caliper_ui_stack_pic})
    add_library(caliper::ui_stack ALIAS caliper_sdk_ui_stack)
endfunction()
