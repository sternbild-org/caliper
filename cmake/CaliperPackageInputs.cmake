# The C++ sender needs the network header without an embed library. The
# standalone embed package also installs it, but exports only the embed API.
set(CALIPER_SENDER_HEADER sdk/c/include/caliper/live_net.h)
set(CALIPER_EMBED_HEADER sdk/c/include/caliper/embed.h)
set(CALIPER_EMBED_API
    ${CALIPER_EMBED_HEADER}
    sdk/c/include/caliper/live.h
    sdk/c/include/caliper/live_views.h)
set(CALIPER_EMBED_HEADERS ${CALIPER_EMBED_API}
    sdk/instrument/include/caliper/tensor.h
    sdk/instrument/include/caliper/arrow_c.h)
set(CALIPER_SERVICE_HEADERS sdk/instrument/include/caliper/services/)

# A native viewer uses AppKit windows, Core Animation layers and Metal.
set(CALIPER_VIEWER_FRAMEWORKS "-framework Cocoa" "-framework QuartzCore" "-framework Metal")

# project() resolves the deployment target from the cache or environment.
# A release package must record the target of the binary it distributes.
if(APPLE AND (CALIPER_PACKAGE_BUILD OR CMAKE_BUILD_TYPE STREQUAL "Release")
        AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    message(FATAL_ERROR "The macOS package needs CMAKE_OSX_DEPLOYMENT_TARGET")
endif()
string(CONFIGURE [=[set(CALIPER_MACOS_MIN "@CMAKE_OSX_DEPLOYMENT_TARGET@")
if(APPLE AND NOT CMAKE_OSX_DEPLOYMENT_TARGET AND "$ENV{MACOSX_DEPLOYMENT_TARGET}" STREQUAL "")
    set(CMAKE_OSX_DEPLOYMENT_TARGET "${CALIPER_MACOS_MIN}")
endif()]=] CALIPER_PACKAGE_TARGET @ONLY)
