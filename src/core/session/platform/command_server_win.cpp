// The Windows host has no local command listener. Report the same error for discovery and start.
#include "protocol/caliper_codes.gen.h"

#include <core/session/command_server.h>

namespace caliper_builder {

struct CommandServer::Impl {
    CommandServerOptions options;
};

CommandServer::CommandServer(CommandQueue&, CommandServerOptions options) : impl_(std::make_unique<Impl>()) {
    impl_->options = std::move(options);
}
CommandServer::~CommandServer() = default;
Error CommandServer::start() {
    return Error(caliper_codes::kServerUnsupported, "The stand-in command server runs on macOS and Linux only for now.");
}
std::uint16_t CommandServer::port() const { return 0; }
void CommandServer::stop() {}
std::uint64_t CommandServer::served() const { return 0; }
Error write_api_file(const std::string&, std::uint16_t, const std::string&, std::string*, bool) {
    return Error(caliper_codes::kServerUnsupported, "The stand-in command server runs on macOS and Linux only for now.");
}
void remove_api_file(const std::string&) {}

}  // namespace caliper_builder
