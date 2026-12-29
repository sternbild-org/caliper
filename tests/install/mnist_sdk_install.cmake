cmake_minimum_required(VERSION 3.20)

# A fresh prefix and copy prevent files from an earlier install from hiding omissions.
file(REMOVE_RECURSE "${WORK_DIR}")
set(prefix "${WORK_DIR}/prefix")
execute_process(COMMAND "${CMAKE_COMMAND}" --install "${CALIPER_BUILD_DIR}"
    --prefix "${prefix}" --component sdk COMMAND_ERROR_IS_FATAL ANY)
# EXAMPLE_DIR names another copy of the example, such as the one of the app bundle.
if(NOT DEFINED EXAMPLE_DIR)
    set(EXAMPLE_DIR "${prefix}/share/caliper-sdk/examples/mnist")
endif()
file(COPY "${EXAMPLE_DIR}/" DESTINATION "${WORK_DIR}/mnist")

execute_process(COMMAND "${CMAKE_COMMAND}" -S "${WORK_DIR}/mnist" -B "${WORK_DIR}/build"
    -G "${GENERATOR}" "-DCMAKE_MAKE_PROGRAM=${MAKE_PROGRAM}" "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}"
    "-DCMAKE_PREFIX_PATH=${prefix}" "-DCMAKE_BUILD_TYPE=${BUILD_TYPE}"
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${WORK_DIR}/build" --config "${BUILD_TYPE}"
    --target mnist COMMAND_ERROR_IS_FATAL ANY)
