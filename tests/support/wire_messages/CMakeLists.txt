# Build the native encoder without a renderer or a transport.
cmake_minimum_required(VERSION 3.20...4.2)
project(caliper_wire_messages LANGUAGES CXX)
include(../../../src/protocol/net/wire.cmake)
add_executable(encode_messages encode.cpp)
target_link_libraries(encode_messages PRIVATE caliper_wire)
