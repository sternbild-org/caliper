// Writes to a pipe that is full while poll() reports space.
#include <core/platform/fd_io.h>
#include <core/platform/subprocess.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <filesystem>
#include <functional>
#include <limits>
#include <string>
#include <utility>

#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace caliper_builder::acp;

namespace {

// The state of macOS while the pipes of the system hold 16 MB: a new pipe takes 512 bytes and does not grow, and poll()
// calculates with 16 KiB. A test cannot make this state without an effect on other programs. The write() below gives
// the pipes of this program the same limit. poll(), kevent() and the pipes stay those of the kernel.
constexpr off_t kPipeBytes = 512;

struct SmallPipes {
    std::function<void()> reader;   // runs once, when the writer calls poll() after a refused write
    bool refused = false;
    bool asked = false;
    bool returned_at_once = false;  // that poll() did not wait, and no reader had acted

    SmallPipes();
    ~SmallPipes();
};
SmallPipes* g_pipes = nullptr;
SmallPipes::SmallPipes() { g_pipes = this; }
SmallPipes::~SmallPipes() { g_pipes = nullptr; }

struct Pipe {
    int ends[2];
    Pipe() {
        REQUIRE(detail::make_pipe(ends));
        REQUIRE(detail::set_nonblocking(ends[1]));
        detail::set_nosigpipe(ends[1]);
    }
    ~Pipe() {
        for (int fd : ends)
            if (fd >= 0) close(fd);
    }
    void fill() {
        const std::string first(kPipeBytes, 'a');
        REQUIRE(detail::write_fd_all(ends[1], first.data(), first.size(), 0) == IoStatus::ok);
    }
};

constexpr int kLongestLimit = std::numeric_limits<int>::max();

}  // namespace

extern "C" ssize_t write(int fd, const void* data, size_t size) {
    static const auto kernel = reinterpret_cast<ssize_t (*)(int, const void*, size_t)>(dlsym(RTLD_NEXT, "write"));
    struct stat pipe {};
    if (!g_pipes || fstat(fd, &pipe) != 0 || !S_ISFIFO(pipe.st_mode) || !(fcntl(fd, F_GETFL) & O_NONBLOCK))
        return kernel(fd, data, size);
    const std::size_t room = static_cast<std::size_t>(std::max<off_t>(kPipeBytes - pipe.st_size, 0));
    if (room > 0 && (size <= room || size > PIPE_BUF)) return kernel(fd, data, std::min(size, room));
    // A refused write of the kernel also posts the write event of the pipe. A write of no bytes does the same.
    if (kernel(fd, data, 0) < 0) return -1;
    g_pipes->refused = true;
    errno = EAGAIN;
    return -1;
}

extern "C" int poll(pollfd* fds, nfds_t count, int timeout_ms) {
    static const auto kernel = reinterpret_cast<int (*)(pollfd*, nfds_t, int)>(dlsym(RTLD_NEXT, "poll"));
    if (g_pipes && g_pipes->refused && !g_pipes->asked) {
        g_pipes->asked = true;
        g_pipes->returned_at_once = kernel(fds, count, 0) > 0;
        if (g_pipes->reader) g_pipes->reader();
    }
    return kernel(fds, count, timeout_ms);
}

TEST_CASE("a write with a time limit waits for the reader of a full pipe") {
    SmallPipes pipes;
    Pipe pipe;
    pipe.fill();
    char taken[kPipeBytes];
    pipes.reader = [&] { CHECK(read(pipe.ends[0], taken, sizeof taken) == kPipeBytes); };
    const std::string second(600, 'b');
    std::size_t n = 0;
    CHECK(detail::write_fd(pipe.ends[1], second.data(), second.size(), &n, kLongestLimit) == IoStatus::ok);
    CHECK(n == kPipeBytes);
    CHECK(pipes.asked);
    CHECK_FALSE(pipes.returned_at_once);
}

TEST_CASE("a write to a full pipe ends when the reader closes the pipe") {
    SmallPipes pipes;
    Pipe pipe;
    pipe.fill();
    pipes.reader = [&] { close(std::exchange(pipe.ends[0], -1)); };
    std::size_t n = 0;
    CHECK(detail::write_fd(pipe.ends[1], "b", 1, &n, kLongestLimit) == IoStatus::eof);
    CHECK(pipes.asked);
    CHECK_FALSE(pipes.returned_at_once);
}

TEST_CASE("a write to a full pipe waits until its time limit ends") {
    SmallPipes pipes;
    Pipe pipe;
    pipe.fill();
    std::size_t n = 0;
    CHECK(detail::write_fd(pipe.ends[1], "b", 1, &n, 1) == IoStatus::timeout);
    CHECK(pipes.asked);
    CHECK_FALSE(pipes.returned_at_once);
}

TEST_CASE("run_process waits for a child that reads its input late") {
    const auto folder = std::filesystem::path(CALIPER_BUILDER_TEST_TMP) / "late-reader";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    const std::string go = (folder / "go").string();
    REQUIRE(mkfifo(go.c_str(), 0600) == 0);

    SpawnOptions child;
    child.argv = {"/bin/sh", "-c", "read go < \"$1\" && exec cat", "sh", go};
    RunLimits limits;
    limits.timeout_ms = -1;
    for (int i = 0; i < 4000; ++i) limits.stdin_data += static_cast<char>('a' + i % 23);

    SmallPipes pipes;
    pipes.reader = [&] {
        const int fd = open(go.c_str(), O_WRONLY | O_CLOEXEC);   // waits until the child opens the file
        CHECK(write(fd, "go\n", 3) == 3);
        close(fd);
    };
    const RunResult result = run_process(child, limits);
    REQUIRE(result.error.ok());
    CHECK(result.status.success());
    CHECK(result.out == limits.stdin_data);
    CHECK(pipes.asked);
    CHECK_FALSE(pipes.returned_at_once);
}
