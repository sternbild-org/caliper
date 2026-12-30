find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_executable(caliper_device_tests conformance.cpp)
target_link_libraries(caliper_device_tests PRIVATE caliper_device caliper_test_support)
get_target_property(compiled caliper_device adapters)
foreach(folder IN LISTS compiled)
    set(stream_fixture "${CMAKE_CURRENT_SOURCE_DIR}/../${folder}/tests/stream.cpp")
    if(EXISTS "${stream_fixture}")
        target_sources(caliper_device_tests PRIVATE "${stream_fixture}")
    endif()
endforeach()

# Compile a second registry because the extra public kind must stay out of the
# installed headers. Only the fixture and its host storage need this enum.
set(device_target caliper_device_fixture)
set(overlay "${CMAKE_CURRENT_BINARY_DIR}/registry")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    devices.toml registry_fixture.py "${device_root}/registry/devices.toml"
    "${device_root}/tools/registry/registry_devices.py" "${device_root}/sdk/instrument/include/caliper/services/device_v1.h")
execute_process(COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/registry_fixture.py"
    "${device_root}" "${overlay}" COMMAND_ERROR_IS_FATAL ANY)
add_executable(${device_target} conformance.cpp)
target_include_directories(${device_target} PRIVATE "${overlay}" "${device_root}/src" "${device_root}/sdk/instrument/include")
target_link_libraries(${device_target} PRIVATE caliper_test_support)
include("${overlay}/devices.gen.cmake")
caliper_device_registry()
add_dependencies(caliper_device_tests ${device_target})

function(adapter_tests target registry)
    get_target_property(adapters ${registry} adapters)
    foreach(adapter IN LISTS adapters)
        if(NOT TEST caliper_device_${adapter})
            add_test(NAME caliper_device_${adapter}
                COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/round_trip.py"
                        $<TARGET_FILE:${target}> "${adapter}")
            # The reply and process exit bound the test, independent of machine speed.
            set_tests_properties(caliper_device_${adapter} PROPERTIES LABELS device TIMEOUT 0 SKIP_RETURN_CODE 77)
            # The fixture has no device. Each of its adapters uses host storage.
            if(NOT adapter STREQUAL "host" AND NOT target STREQUAL device_target)
                set_tests_properties(caliper_device_${adapter} PROPERTIES RESOURCE_LOCK gpu)
            endif()
        endif()
    endforeach()
endfunction()
adapter_tests(caliper_device_tests caliper_device)
adapter_tests(${device_target} ${device_target})
if(CALIPER_SANITIZER_PLATFORM_ONLY AND TEST caliper_device_metal)
    # The Mac sanitizer jobs require a Metal device. A missing device must fail the GPU step.
    set_property(TEST caliper_device_metal APPEND PROPERTY LABELS gpu)
    set_property(TEST caliper_device_metal APPEND PROPERTY ENVIRONMENT "CALIPER_REQUIRE_GPU=1")
endif()
# The host adapter keeps its storage in a platform file.
caliper_headless_test(caliper_device_tests KEEP_MAC TESTS caliper_device_host)
caliper_headless_test(${device_target} TESTS caliper_device_test_adapter)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # The case supplies its own driver symbols, thus it needs no device.
    add_executable(caliper_device_refusal_tests ../cuda/tests/platform/test_activation_refusal_linux.cpp)
    target_link_libraries(caliper_device_refusal_tests PRIVATE caliper_device caliper_test_support)
    add_test(NAME caliper_device_refusal_tests COMMAND caliper_device_refusal_tests)
    set_tests_properties(caliper_device_refusal_tests PROPERTIES LABELS device TIMEOUT 0)
    add_dependencies(caliper_device_tests caliper_device_refusal_tests)
    caliper_headless_test(caliper_device_refusal_tests)
endif()
