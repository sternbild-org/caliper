# The standalone Python build enters here without the protocol parent.
include(../platform/services.cmake)
include(wire.cmake)

# The Python sender and the hub share the WebSocket transport. Only the
# server needs the HTTP front door and the relay.
add_library(caliper_sender STATIC sha1.cpp ws.cpp
    ws_handshake.cpp
    ws_frame.cpp
    ws_poll.cpp
    ws_output.cpp
    ws_exchange.cpp
    ws_reader.cpp
    ws_url.cpp
    ws_connection.cpp
    ws_client.cpp
    ws_server.cpp
    upgrade.cpp net_sender.cpp)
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

# The poll descriptor and socket handle have different native types.
# Keep the selected header private to the transport.
set(_socket_header platform/sockets_${_net_api}.h)
target_sources(caliper_sender PRIVATE ${_socket_header})
configure_file(${_socket_header} caliper_net_sockets.h COPYONLY)
target_include_directories(caliper_sender PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_sources(caliper_net PRIVATE platform/discovery_${_net_api}.cpp)
if(WIN32)
    # Keep the Winsock declarations separate from legacy sockets and min/max.
    target_compile_definitions(caliper_sender PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
else()
    # The vector scan uses the ARM ACLE headers of the native POSIX builds.
    target_compile_definitions(caliper_sender PRIVATE CALIPER_SENDER_NEON)
endif()
