# A C++ instrument that shows CUDA memory, for the tests of the instrument process on Linux. It lands in a folder of its
# own: the app never shows a card for it, and the command line suites count the instruments of test-instruments.
add_library(device_tensor_instrument SHARED device_tensor_instrument.cpp)
target_link_libraries(device_tensor_instrument PRIVATE caliper::sdk caliper::ui_stack CUDA::cudart CUDA::cuda_driver)
set_target_properties(device_tensor_instrument PROPERTIES
    OUTPUT_NAME device_tensor
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/device-test-instruments"
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
add_custom_command(TARGET device_tensor_instrument POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_CURRENT_SOURCE_DIR}/device_tensor.caliper.toml
        ${CMAKE_BINARY_DIR}/device-test-instruments/device_tensor.caliper.toml)
