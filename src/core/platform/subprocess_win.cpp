// The Windows builder validates requests but exposes no subprocess channels.
#include "core/platform/spawn_options.h"
#include "protocol/caliper_codes.gen.h"

namespace caliper_builder::acp {

std::string find_executable(const std::string&, const std::string&) { return {}; }

struct Process::Impl {};
struct ProcessAccess {};

Process::Process() : impl_(std::make_unique<Impl>()) {}
Process::~Process() = default;

std::unique_ptr<Process> Process::spawn(const SpawnOptions& options, Error* error) {
    if (error) {
        *error = detail::check_options(options);
        if (!*error) *error = {caliper_codes::kProcessUnsupported, "Starting a child process is not implemented on Windows yet."};
    }
    return nullptr;
}

std::int64_t Process::pid() const { return -1; }
IoStatus Process::read_stdout(char*, std::size_t, std::size_t* got, int) { *got = 0; return IoStatus::error; }
IoStatus Process::read_stderr(char*, std::size_t, std::size_t* got, int) { *got = 0; return IoStatus::error; }
IoStatus Process::write_stdin(const char*, std::size_t, std::size_t* written, int) { *written = 0; return IoStatus::error; }
IoStatus Process::write_stdin_all(const char*, std::size_t, int) { return IoStatus::error; }
void Process::close_stdin() {}
bool Process::try_wait(ExitStatus*) { return true; }
bool Process::wait_for(int, ExitStatus*) { return true; }
ExitStatus Process::terminate(int) { return {}; }

RunResult run_process(const SpawnOptions& options, const RunLimits&) {
    RunResult r;
    Process::spawn(options, &r.error);
    return r;
}


}  // namespace caliper_builder::acp
