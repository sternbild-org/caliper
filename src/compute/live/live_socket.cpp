// live_socket.cpp: both ends of the local socket of a live session.
#include "compute/live/live_socket.h"

#include "caliper/live.h"
#include "compute/live/live_shm.h"

#include <cstddef>
#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace caliper_live {
namespace {

constexpr uint32_t kMagic = 0x56494c43u;  // "CLIV"

#ifdef __APPLE__
constexpr int kNoSignal = 0;       // SO_NOSIGPIPE on each socket instead
constexpr int kReceiveFlags = 0;   // the descriptor gets its flag after the call
#else
constexpr int kNoSignal = MSG_NOSIGNAL;
constexpr int kReceiveFlags = MSG_CMSG_CLOEXEC;
#endif

// Every socket and descriptor of a session closes on exec, and no call waits.
bool prepare(int fd, bool socket) {
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) return false;
    if (!socket) return true;
    const int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) return false;
#ifdef __APPLE__
    const int one = 1;
    return setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one) == 0;
#else
    return true;
#endif
}

template <typename Make> int prepared(Make&& make, bool is_socket) {
    const int fd = make();
    if (fd < 0 || prepare(fd, is_socket)) return fd;
    const int error = errno;
    ::close(fd);
    errno = error;
    return -1;
}

int new_socket() {
    return prepared([] { return socket(AF_UNIX, SOCK_STREAM, 0); }, true);
}

// The kernel names the process and the user of the other end. 0 for a process that
// this process cannot see.
bool same_user(int fd, int32_t* pid) {
#ifdef __APPLE__
    uid_t user = 0;
    gid_t group = 0;
    pid_t process = 0;
    socklen_t size = sizeof process;
    if (getpeereid(fd, &user, &group) != 0) return false;
    if (getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &process, &size) != 0) process = 0;
    *pid = (int32_t)process;
    return user == getuid();
#else
    struct ucred peer{};
    socklen_t size = sizeof peer;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) != 0) return false;
    *pid = (int32_t)peer.pid;
    return peer.uid == getuid();
#endif
}

// False when the other end does not take the message at once. At most one answer for
// each view is open, and a socket buffer holds them all. The other end thus left the protocol.
bool send_message(int socket, SocketMessage::Type type, int32_t pid, uint64_t view_id, int file = -1) {
    SocketMessage message{kMagic, CALIPER_LIVE_PROTOCOL_VERSION, type, pid, view_id};
    iovec io{&message, sizeof message};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))]{};
    msghdr out{};
    out.msg_iov = &io;
    out.msg_iovlen = 1;
    if (file >= 0) {
        out.msg_control = control;
        out.msg_controllen = sizeof control;
        auto* header = CMSG_FIRSTHDR(&out);
        header->cmsg_level = SOL_SOCKET;
        header->cmsg_type = SCM_RIGHTS;
        header->cmsg_len = CMSG_LEN(sizeof(int));
        std::memcpy(CMSG_DATA(header), &file, sizeof file);
    }
    ssize_t n;
    do { n = sendmsg(socket, &out, kNoSignal); } while (n < 0 && errno == EINTR);
    return n == (ssize_t)sizeof message;
}

// --- the path of the socket ---------------------------------------------------------
constexpr const char* kSocketFolder = "caliper-";   // the folder of a long path
constexpr const char* kSocketFile = "/session.sock";

bool fits(const std::string& path) { return path.size() < sizeof(sockaddr_un::sun_path); }

sockaddr_un address(const std::string& path) {
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    std::memcpy(a.sun_path, path.c_str(), path.size() + 1);
    return a;
}

// The target of the link that a long path has, or the path itself.
std::string resolved(const std::string& path) {
    char target[sizeof(sockaddr_un::sun_path)];
    const ssize_t n = readlink(path.c_str(), target, sizeof target);
    return n > 0 && (size_t)n < sizeof target ? std::string(target, (size_t)n) : path;
}

// A socket address holds about 100 characters. For a longer path the socket goes into
// a private folder of the temporary folder, and `path` becomes a link to it. Chromium
// does this for its profile folder (chrome/browser/process_singleton_posix.cc).
std::string place_socket(const std::string& path, std::string* error) {
    if (fits(path)) return path;
    const char* root = std::getenv("TMPDIR");
    std::string folder = std::string(root && root[0] ? root : "/tmp") + "/" + kSocketFolder + "XXXXXX";
    const std::string sample = folder + kSocketFile;
    if (!fits(sample)) {
        *error = "the socket path '" + sample + "' has " + std::to_string(sample.size()) +
                 " bytes and the system allows " + std::to_string(sizeof(sockaddr_un::sun_path) - 1) +
                 ". Set TMPDIR to a shorter folder";
        return {};
    }
    if (!mkdtemp(folder.data())) {
        *error = "cannot make the folder '" + folder + "' for the socket: " + call_error(errno);
        return {};
    }
    const std::string target = folder + kSocketFile;
    if (symlink(target.c_str(), path.c_str()) == 0) return target;
    *error = "cannot make the link '" + path + "' to the socket: " + std::strerror(errno);
    rmdir(folder.c_str());
    return {};
}

}  // namespace

std::string call_error(int code) {
    if (code != EMFILE && code != ENFILE) return std::strerror(code);
    struct rlimit limit{};
    const std::string count = getrlimit(RLIMIT_NOFILE, &limit) == 0 ? " of " + std::to_string(limit.rlim_cur) : "";
    return "the process has reached its limit" + count + " open files. Raise the limit with 'ulimit -n'";
}

// Remove a folder that place_socket() made, with a socket of this user in it.
static void remove_socket_folder(const std::string& target) {
    const std::string folder = target.substr(0, target.rfind('/'));
    const size_t name = folder.rfind('/') + 1;
    struct stat st{};
    if (folder.compare(name, std::strlen(kSocketFolder), kSocketFolder) != 0 || target != folder + kSocketFile) return;
    if (lstat(target.c_str(), &st) == 0 && S_ISSOCK(st.st_mode) && st.st_uid == getuid()) unlink(target.c_str());
    rmdir(folder.c_str());   // only an empty folder goes
}

void remove_session_files(const SessionPaths& paths) {
    unlink(paths.record.c_str());
    unlink((paths.record + kNewSuffix).c_str());
    const std::string target = resolved(paths.socket);
    if (target != paths.socket) remove_socket_folder(target);
    unlink(paths.socket.c_str());
}

// --- one message ----------------------------------------------------------------------
MessageReader::Result MessageReader::next(int socket, SocketMessage* message, ProcessFd& file) {
    while (have_ < sizeof bytes_) {
        iovec io{bytes_ + have_, sizeof bytes_ - have_};
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))]{};
        msghdr in{};
        in.msg_iov = &io;
        in.msg_iovlen = 1;
        in.msg_control = control;
        in.msg_controllen = sizeof control;
        ssize_t n = 0;
        bool passed = false;
        int error = 0;
        // The registry must know the descriptor before a fork in another thread copies it.
        ProcessFd arrived([&]() -> int {
            do { n = recvmsg(socket, &in, kReceiveFlags); } while (n < 0 && errno == EINTR);
            error = errno;
            if (n <= 0) return -1;
            const auto* header = CMSG_FIRSTHDR(&in);
            passed = header && header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS &&
                     header->cmsg_len == CMSG_LEN(sizeof(int));
            if (!passed) return -1;
            int fd;
            std::memcpy(&fd, CMSG_DATA(header), sizeof fd);
            prepare(fd, false);
            return fd;
        });
        if (n < 0 && (error == EAGAIN || error == EWOULDBLOCK)) return Result::None;
        // This process has no free descriptor. macOS then fails the call once and keeps
        // the bytes. Linux delivers them at once. Both leave the message without its file.
        if (n < 0 && error == EMSGSIZE) continue;
        if (n <= 0) return Result::End;
        if (passed) file.take(arrived);
        have_ += (size_t)n;
    }
    have_ = 0;
    std::memcpy(message, bytes_, sizeof bytes_);
    return message->magic == kMagic ? Result::Message : Result::End;
}

// --- the producer's end -----------------------------------------------------------------
std::unique_ptr<SessionServer> SessionServer::start(SessionHost& host, int control, const std::string& path,
                                                    std::string* error) {
    const std::string where = place_socket(path, error);
    if (where.empty()) return {};
    std::unique_ptr<SessionServer> server(new SessionServer(host, control));
    if (where != path) server->linked_ = where;
    auto fail = [&](const std::string& why) -> std::unique_ptr<SessionServer> {
        *error = why + ": " + call_error(errno);
        return {};
    };

    server->listener_.open(new_socket);
    if (!server->listener_) return fail("cannot make a socket");
    const sockaddr_un a = address(where);
    // SOMAXCONN: each waiting viewer gets an answer, and none meets a full queue.
    if (bind(server->listener_.get(), reinterpret_cast<const sockaddr*>(&a), sizeof a) != 0 ||
        listen(server->listener_.get(), SOMAXCONN) != 0)
        return fail("cannot make the socket '" + where + "', which needs a folder on a local disk");
    server->hold_spare();
    if (!server->spare_) return fail("cannot open /dev/null");
    int pair[2] = {-1, -1};
    server->stop_read_.open([&] {
        if (pipe(pair) != 0) return -1;
        if (!prepare(pair[0], false) || !prepare(pair[1], false)) {
            const int code = errno;
            ::close(pair[0]);
            ::close(pair[1]);
            errno = code;
            return -1;
        }
        return pair[0];
    });
    if (!server->stop_read_) return fail("cannot make a pipe");
    server->stop_write_.open([&] { return pair[1]; });   // open means that the thread runs

    // The thread takes no signal, because Python and other hosts handle theirs on the main thread.
    sigset_t every, before;
    sigfillset(&every);
    pthread_sigmask(SIG_SETMASK, &every, &before);
    const int rc = pthread_create(&server->thread_, nullptr,
                                  [](void* self) -> void* { static_cast<SessionServer*>(self)->run(); return nullptr; },
                                  server.get());
    pthread_sigmask(SIG_SETMASK, &before, nullptr);
    if (rc != 0) {
        server->stop_write_.close();   // the destructor has no thread to end
        errno = rc;
        return fail("cannot start the socket thread");
    }
    return server;
}

SessionServer::~SessionServer() {
    // Closed without a thread: after a failed start, and in a child (the fork handler or forget()).
    if (!stop_write_) return;
    const char stop = 0;
    ssize_t n;
    do { n = write(stop_write_.get(), &stop, 1); } while (n < 0 && errno == EINTR);
    pthread_join(thread_, nullptr);
    // A person can delete the data folder while the script runs, and the link goes with it.
    if (!linked_.empty()) remove_socket_folder(linked_);
}

void SessionServer::run() {
    for (;;) {
        // poll() ignores the connection while its descriptor is -1.
        pollfd p[3] = {{stop_read_.get(), POLLIN, 0}, {listener_.get(), POLLIN, 0}, {connection_.get(), POLLIN, 0}};
        if (poll(p, 3, -1) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (p[0].revents) break;
        if (p[2].revents) serve();
        if (p[1].revents) admit();
    }
    // The connection ends after the client stored its closed mark.
    drop();
    listener_.close();
}

void SessionServer::admit() {
    // At the limit of open files, macOS drops the viewer that accept() cannot take, and
    // on Linux poll() reports it again without end. The spare descriptor makes room for
    // the accept, and a viewer that leaves no room for the spare gets a refusal. The
    // libev manual has this method in "The special problem of accept()ing when you can't".
    spare_.close();
    ProcessFd next([this] {
        return prepared([this] { return accept(listener_.get(), nullptr, nullptr); }, true);
    });
    const bool at_limit = !next && (errno == EMFILE || errno == ENFILE);
    hold_spare();
    if (next && !spare_) {
        send_message(next.get(), SocketMessage::Full, 0, 0);
        next.close();
        hold_spare();
        return;
    }
#ifdef __linux__
    // Another thread took the descriptor. Without a listener, each viewer gets a refusal
    // from the kernel, and this thread does not spin.
    if (at_limit) listener_.close();
#else
    (void)at_limit;
#endif
    if (!next) return;   // the viewer went before the accept
    int32_t pid = 0;
    if (!same_user(next.get(), &pid)) return;
    // A viewer that closed and connected again closed first. Read that end before the decision.
    if (connection_) serve();
    if (connection_) {
        send_message(next.get(), SocketMessage::Busy, viewer_pid_, 0);
        return;
    }
    connection_.take(next);
    reader_ = {};
    viewer_pid_ = pid;
    host_.viewer_changed(true, pid);
    if (!send_message(connection_.get(), SocketMessage::Admitted, 0, 0, control_)) drop();
}

void SessionServer::hold_spare() {
    spare_.open([] { return ::open("/dev/null", O_RDONLY | O_CLOEXEC); });
}

void SessionServer::serve() {
    for (;;) {
        SocketMessage request{};
        ProcessFd none;
        const auto result = reader_.next(connection_.get(), &request, none);
        if (result == MessageReader::Result::None) return;
        if (result != MessageReader::Result::Message || request.type != SocketMessage::View) return drop();
        bool sent = false;
        const bool have = host_.lend_view(request.view_id, [&](int file) {
            sent = send_message(connection_.get(), SocketMessage::View, 0, request.view_id, file);
        });
        if (!have) sent = send_message(connection_.get(), SocketMessage::Gone, 0, request.view_id);
        if (!sent) return drop();
    }
}

void SessionServer::drop() {
    if (!connection_) return;
    connection_.close();
    viewer_pid_ = 0;
    host_.viewer_changed(false, 0);
}

// --- the viewer's end -------------------------------------------------------------------
std::unique_ptr<SessionConnection> SessionConnection::open(const std::string& root, const std::string& session,
                                                           std::string* error) {
    if (!valid_session(session.c_str())) {
        *error = "session must be 1..20 chars of [A-Za-z0-9._-]";
        return {};
    }
    const std::string dir = sessions_dir(root);
    const std::string path = session_paths(dir, session).socket;
    const std::string where = resolved(path);
    std::unique_ptr<SessionConnection> c(new SessionConnection);
    c->session_ = session;
    c->socket_.open(new_socket);
    int code = c->socket_ ? 0 : errno;
    if (!code && !fits(where)) code = ENAMETOOLONG;
    if (!code) {
        const sockaddr_un a = address(where);
        if (connect(c->socket_.get(), reinterpret_cast<const sockaddr*>(&a), sizeof a) != 0) code = errno;
    }
    int32_t pid = 0;
    if (!code) {
        if (same_user(c->socket_.get(), &pid)) return c;
        *error = "session '" + session + "' belongs to another user";
    } else if (code == ENOENT || code == ENAMETOOLONG) {
        *error = "no live session '" + session + "' in '" + dir + "'";
    } else if (code == ECONNREFUSED) {
        *error = "session '" + session + "': its script has ended or accepts no viewer";
    } else {
        *error = "session '" + session + "': cannot connect to '" + where + "': " + call_error(code);
    }
    return {};
}

SessionConnection::Answer SessionConnection::answer(std::string* why) {
    if (answer_ == Answer::Waiting) {
        SocketMessage m{};
        const auto result = reader_.next(socket_.get(), &m, control_);
        auto refuse = [&](const std::string& reason) {
            answer_ = Answer::Refused;
            refusal_ = "session '" + session_ + "': " + reason;
        };
        if (result == MessageReader::Result::None) return Answer::Waiting;
        if (result == MessageReader::Result::End) refuse("its script has ended");
        else if (m.version != CALIPER_LIVE_PROTOCOL_VERSION)
            refuse("protocol version mismatch (session v" + std::to_string(m.version) + ", viewer v" +
                   std::to_string(CALIPER_LIVE_PROTOCOL_VERSION) + ")");
        else if (m.type == SocketMessage::Busy)
            refuse("another viewer has it" + (m.pid > 0 ? " (pid " + std::to_string(m.pid) + ")" : std::string()) +
                   ". One viewer can attach to a session");
        else if (m.type == SocketMessage::Full) refuse("the script has no free file descriptor for a viewer");
        else if (m.type != SocketMessage::Admitted) refuse("the script sent an unknown answer");
        else if (!control_) refuse(call_error(EMFILE));
        else answer_ = Answer::Admitted;
        if (answer_ == Answer::Refused) socket_.close();
    }
    if (answer_ == Answer::Refused && why) *why = refusal_;
    return answer_;
}

void SessionConnection::request(uint64_t view_id) {
    // A failure means that the producer has gone, and the next receive() reads that end.
    ++open_requests_;
    if (!ended_) send_message(socket_.get(), SocketMessage::View, 0, view_id);
}

void SessionConnection::receive(const std::function<void(uint64_t, int, const std::string&)>& view) {
    while (socket_ && !ended_) {
        SocketMessage m{};
        ProcessFd file;
        const auto result = reader_.next(socket_.get(), &m, file);
        if (result == MessageReader::Result::None) return;
        if (result == MessageReader::Result::End) {
            ended_ = true;
            return;
        }
        --open_requests_;
        if (m.type == SocketMessage::View) view(m.view_id, file.get(), file ? std::string() : call_error(EMFILE));
        else view(m.view_id, -1, {});   // Gone
    }
}

}  // namespace caliper_live
