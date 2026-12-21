find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_executable(caliper_device_tests conformance.cpp)
target_link_libraries(caliper_device_tests PRIVATE caliper_device doctest::doctest)

# Exercise the same folder and registration functions in an isolated registry.
# Its CPU entry must never replace the host in a production binary.
set(device_target caliper_device_tests)
caliper_device_folder(test_adapter CALIPER_DEV_CPU)
caliper_device_registry(find_test)

get_target_property(adapters caliper_device adapters)
get_target_property(fixtures caliper_device_tests adapters)
foreach(adapter IN LISTS adapters fixtures)
    add_test(NAME caliper_device_${adapter}
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/round_trip.py"
                $<TARGET_FILE:caliper_device_tests> "${adapter}")
    # The reader reply and process exit bound the test, independent of machine speed.
    set_tests_properties(caliper_device_${adapter} PROPERTIES LABELS device TIMEOUT 0)
endforeach()
