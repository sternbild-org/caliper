# The standalone Python build enters here without the protocol parent.
include(../platform/services.cmake)
include(wire.cmake)

# The Python sender and the hub share the WebSocket transport. Only the
# server needs the HTTP front door and the relay.
add_library(caliper_sender STATIC sha1.cpp ws.cpp upgrade.cpp net_sender.cpp)
target_link_libraries(caliper_sender PUBLIC caliper_wire caliper_system)
# Both Python and Caliper C++ load the sender as a shared library.
set_target_properties(caliper_sender PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(WIN32)
    # Winsock provides the socket calls on Windows.
    target_link_libraries(caliper_sender PRIVATE ws2_32)
endif()

add_library(caliper_net STATIC http_door.cpp hub.cpp hub_producer.cpp
    hub_viewer.cpp hub_flow.cpp hub_scene.cpp)
target_link_libraries(caliper_net PUBLIC caliper_sender)
# The embed library includes the hub.
set_target_properties(caliper_net PROPERTIES POSITION_INDEPENDENT_CODE ON)
