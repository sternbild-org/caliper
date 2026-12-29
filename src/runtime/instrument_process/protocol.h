#pragma once

#include <caliper/abi.h>
#include "runtime/instrument_host/host_services.h"
#include <cstdint>
#include <string>

namespace caliper_surface {

inline bool serves(const char* id) {
    return caliper_host::services_get(id) != nullptr;
}

// Fixed records over the inherited local stream. Both programs ship together.
enum class Kind : uint32_t { accept_service, pointer, button, wheel, key, text, focus, reset_input, frame };
struct Request {
    Kind kind{};
    uint32_t code{};
    float x{}, y{};
    float scale_x{}, scale_y{};
    CaliperFrameInfo frame{};
};

enum class ReplyKind : uint32_t { service, started, ready, fault };
struct Reply {
    ReplyKind kind{};
    uint32_t slot{};
    uint32_t surface_id{};  // nonzero when a new Mach right precedes this reply
    uint32_t captures_escape{};
    char text[256]{};  // estimate for a diagnostic or service name; long names are refused
};

inline constexpr char kSurfaceCreationFailed[] = "Could not create the instrument surface.";
inline constexpr char kManifestReadFailed[] = "Could not read the selected instrument manifest.";
inline constexpr char kSurfaceTransferFailed[] = "Could not transfer the instrument surface.";
inline constexpr char kAppWatchFailed[] = "Could not watch the app process.";
inline constexpr char kInvalidFrameGeometry[] = "Invalid geometry for the instrument frame.";
inline constexpr char kServiceDisconnected[] = "The app service channel disconnected or timed out.";
inline constexpr char kManifestMissing[] = "The instrument manifest is missing.";
inline constexpr char kLibraryMissing[] = "The selected instrument has no library.";
inline constexpr char kFaultLogFormat[] = "[instrument] %s\n";

inline constexpr char kSurfaceImportFailed[] = "Could not import the instrument surface.";
inline constexpr char kTextureImportFailed[] = "Could not import the instrument texture.";
inline constexpr char kServiceOpenFailed[] = "Could not open the instrument service channel.";
inline constexpr char kInvalidFrameReply[] = "Invalid frame reply from the instrument process.";
inline constexpr char kProcessDisconnected[] = "The instrument process disconnected.";
inline constexpr char kUnknownReply[] = "Unknown instrument process reply.";

inline std::string process_exit_message(int64_t status) {
    return "Instrument process exited (" + std::to_string(status) + ").";
}

inline std::string cleanup_exit_message(int64_t status) {
    return "Instrument process exited during cleanup (" + std::to_string(status) + ").";
}

} // namespace caliper_surface
