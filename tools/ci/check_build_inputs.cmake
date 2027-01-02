# Run from the source root. Let CMake evaluate each source list with its own paths.
cmake_minimum_required(VERSION 3.18)
include(src/core/page_sources.cmake)
include(src/runtime/view_sources.cmake)

file(STRINGS src/agent/mcp/CMakeLists.txt version REGEX "^[^#]*CALIPER_MCP_VERSION")
if(version)
    message(SEND_ERROR "Use CALIPER_MCP_VERSION from src/agent/mcp/server.cpp in the MCP build")
endif()

set(CALIPER_DEPENDENCIES_DECLARATIONS_ONLY ON)
include(cmake/Dependencies.cmake)

# MNIST can run as a standalone project without the instrument SDK.
set(sdk sdk/instrument/cmake/CaliperAddInstrument.cmake)
include(${sdk})
file(READ examples/mnist/CMakeLists.txt mnist)
foreach(path "\${Torch_DIR}/${_caliper_torch_prefix}" "\${LIBTORCH_DIR}/${_caliper_torch_lib}"
             "\${_mnist_torch_root}/${_caliper_torch_lib}")
    string(FIND "${mnist}" "\"${path}\"" found)
    if(found LESS 0)
        message(SEND_ERROR "examples/mnist/CMakeLists.txt must match ${path} in ${sdk}")
    endif()
endforeach()
foreach(input CMakeLists.txt examples/embed_host/CMakeLists.txt)
    file(READ "${input}" text)
    if(NOT text MATCHES "_caliper_torch_lib" OR text MATCHES "LIBTORCH_DIR[}]/lib")
        message(SEND_ERROR "${input} must use _caliper_torch_lib in ${sdk}")
    endif()
endforeach()
file(READ cmake/Dependencies.cmake text)
if(NOT text MATCHES "_caliper_has_torch_config" OR NOT text MATCHES "_caliper_torch_prefix"
        OR text MATCHES "_CALIPER_TORCH_OVERRIDE[}]/[^\n]*TorchConfig|Torch_DIR[}]/[.][.]")
    message(SEND_ERROR "cmake/Dependencies.cmake must use the Torch layout from ${sdk}")
endif()

# The file API reports final paths. It cannot distinguish a second literal from
# a reference to the list, even when the paths agree on this platform.
function(check_inputs declaration consumer)
    file(READ "${consumer}" text)
    string(REGEX REPLACE "#[^\n]*" "" text "${text}")
    string(REGEX MATCHALL "[^ \t\r\n()\"/;]+" words "${text}")
    foreach(name IN LISTS ARGN)
        # foreach(IN LISTS ...) takes the variable name without expansion.
        if(NOT "${name}" IN_LIST words AND NOT "\${${name}}" IN_LIST words)
            message(SEND_ERROR "${consumer} must use ${name} from ${declaration}")
        endif()
        foreach(input IN LISTS ${name})
            get_filename_component(unit "${input}" NAME)
            if("${unit}" IN_LIST words)
                message(SEND_ERROR "${consumer} repeats ${unit} from ${name} in ${declaration}")
            endif()
        endforeach()
    endforeach()
endfunction()

set(page src/core/page_sources.cmake)
set(views src/runtime/view_sources.cmake)
set(deps cmake/Dependencies.cmake)
set(web web/wasm/CMakeLists.txt)
check_inputs(${page} src/core/blueprint/CMakeLists.txt CALIPER_PAGE_LAYOUT)
check_inputs(${page} src/core/text/CMakeLists.txt CALIPER_PAGE_TEXT)
check_inputs(${page} src/core/services.cmake CALIPER_MOUSE_FALLBACK)
check_inputs(${page} ${web} CALIPER_PAGE_LAYOUT CALIPER_PAGE_TEXT CALIPER_MOUSE_FALLBACK)
foreach(project CMakeLists.txt ${web})
    check_inputs(${views} ${project}
        CALIPER_EMBED_VIEWS CALIPER_LIVE_FALLBACK CALIPER_TENSOR_BRIDGE
        CALIPER_DRAW_HOST CALIPER_SCENE_PIECES CALIPER_LIBRARY_PIECES
        CALIPER_DRAW_FEATURES CALIPER_SCENE_FP)
endforeach()
check_inputs(${views} ${web} CALIPER_SCENE_MATH CALIPER_DRAW_FEATURE CALIPER_SCENE_FEATURE CALIPER_LIBRARY_FEATURE)
check_inputs(${deps} ${web} CALIPER_LUAU_TARGETS CALIPER_WASM_EXCEPTIONS)
check_inputs(${deps} src/runtime/interface_engine/CMakeLists.txt CALIPER_WASM_EXCEPTIONS)

set(packages cmake/CaliperPackageInputs.cmake)
include(${packages})
foreach(input cmake/CaliperPackage.cmake cmake/CaliperEmbed.cmake)
    check_inputs(${packages} ${input} CALIPER_SENDER_HEADER CALIPER_EMBED_HEADERS CALIPER_SERVICE_HEADERS)
endforeach()
foreach(input cmake/CaliperConfig.cmake.in cmake/caliper-embed-config.cmake
              sdk/instrument/cmake/caliper-sdk-info.cmake.in)
    file(READ "${input}" text)
    if(NOT text MATCHES "@CALIPER_PACKAGE_TARGET@" OR text MATCHES "set[(]CALIPER_MACOS_MIN")
        message(SEND_ERROR "${input} must use CALIPER_PACKAGE_TARGET from ${packages}")
    endif()
endforeach()
foreach(input CMakeLists.txt examples/embed_host/CMakeLists.txt src/runtime/embed/python.cmake)
    file(READ "${input}" text)
    if(NOT text MATCHES "CALIPER_VIEWER_FRAMEWORKS" OR text MATCHES "Cocoa\"[ \t\n]+\"-framework QuartzCore")
        message(SEND_ERROR "${input} must use CALIPER_VIEWER_FRAMEWORKS from ${packages}")
    endif()
endforeach()

# The browser can link the complete CPU library, unlike the platform-specific view libraries.
file(STRINGS "${web}" links REGEX "^[^#]*caliper_colormaps")
file(STRINGS "${web}" copies REGEX "^[^#]*colormaps/[^ ]+\\.cpp")
if(NOT links OR copies)
    message(SEND_ERROR "${web} must link caliper_colormaps from src/gpu/colormaps/targets.cmake")
endif()
