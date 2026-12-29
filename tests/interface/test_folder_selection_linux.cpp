// Input from the desktop dialog. Replace only its executable, so the adapter
// uses the real argument list, output pipe and child exit status.
#include "app/platform/folder_picker.h"
#include <doctest/doctest.h>

#include <optional>
#include <spawn.h>
#include <sys/wait.h>

extern "C" int __real_posix_spawn(pid_t*, const char*, const posix_spawn_file_actions_t*,
                                  const posix_spawnattr_t*, char* const[], char* const[]);

extern "C" int __wrap_posix_spawn(pid_t* pid, const char* program, const posix_spawn_file_actions_t* files,
                                  const posix_spawnattr_t* attr, char* const args[], char* const env[]) {
    CHECK(std::string(program) == "/usr/bin/zenity");
    return __real_posix_spawn(pid, CALIPER_TEST_SOURCE_ROOT "/tests/support/platform/zenity_linux.sh",
                              files, attr, args, env);
}

TEST_CASE("Linux folder selection distinguishes a path, cancellation and a dialog error") {
    const auto chooser = caliper_host::native_folder_chooser(nullptr, false);
    REQUIRE(chooser);
    auto request = [&](const std::string& prompt, const std::string& start) {
        std::optional<std::string> result;
        bool answered = false;
        chooser({prompt, start, true}, [&](std::optional<std::string> folder) {
            CHECK_FALSE(answered);
            answered = true;
            result = std::move(folder);
        });
        // The chooser owns the only child. Leave its status for the frame poll.
        siginfo_t status{};
        REQUIRE(waitid(P_ALL, 0, &status, WEXITED | WNOWAIT) == 0);
        chooser.poll();
        REQUIRE(answered);
        return result;
    };
    CHECK(request("Open", "/Project Files") == "/Open/Project Files");
    CHECK(request("Choose", "/Project Files/") == "/Choose/Project Files");
    CHECK(request("Open", "/cancel") == "");
    CHECK_FALSE(request("Choose", "/error").has_value());
}
