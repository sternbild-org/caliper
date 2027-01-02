# pyproject.toml sets the interpreter floor. Resolve nanobind from this
# interpreter to use the same ABI in sender and host modules.
find_package(Python 3.12 COMPONENTS Interpreter Development.Module REQUIRED)
execute_process(
    COMMAND "${Python_EXECUTABLE}" -m nanobind --cmake_dir
    OUTPUT_STRIP_TRAILING_WHITESPACE
    OUTPUT_VARIABLE nanobind_ROOT)
find_package(nanobind CONFIG REQUIRED)
include(cmake/CaliperNanobind.cmake)

# Use the wheel package for both extension installs and the local source links.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/pyproject.toml")
execute_process(
    COMMAND "${Python_EXECUTABLE}" -c
        "import tomllib, sys
with open(sys.argv[1], 'rb') as f: path, = tomllib.load(f)['tool']['scikit-build']['wheel']['packages']
print(path)"
        "${CMAKE_SOURCE_DIR}/pyproject.toml"
    COMMAND_ERROR_IS_FATAL ANY
    OUTPUT_STRIP_TRAILING_WHITESPACE
    OUTPUT_VARIABLE python_package_source)
get_filename_component(CALIPER_PYTHON_PACKAGE "${python_package_source}" NAME)
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/python-package.txt" CONTENT "${python_package_source}\n")

# CI reads the host and sender modules from this build subdirectory.
set(CALIPER_PYTHON_SUBDIR sdk/python)
add_subdirectory(${CALIPER_PYTHON_SUBDIR})
if(TARGET libcaliper)
    include(src/runtime/embed/python.cmake)
endif()

# The command tables ship with the agent client in a full package.
if(CALIPER_BUILD_core)
    install(FILES
        ${CMAKE_SOURCE_DIR}/src/core/commands/command_table.json
        DESTINATION "${CALIPER_PYTHON_PACKAGE}/agent" COMPONENT python)
    # The wheel and the Python component use the published scope file name.
    install(FILES
        ${CMAKE_SOURCE_DIR}/src/core/commands/inline_chat_scopes.json
        DESTINATION "${CALIPER_PYTHON_PACKAGE}/agent" COMPONENT python RENAME widget_scopes.json)
endif()
