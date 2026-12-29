// live_socket.h: the local socket of a run. The producer sends the
// descriptors of its segments, which have no name, and the open connection is the
// claim of the viewer. See docs/development/platform-and-memory.md, "Session Socket".
#pragma once

#include "compute/live/process_fd.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include <pthread.h>

namespace caliper_live {

// One message in either direction, always with its full size. The first two fields
// keep their place in each later version, so a viewer can name a version that it
// does not know.
struct SocketMessage {
    enum Type : uint32_t {
        Admitted = 1,  // to the viewer, with the control segment: the connection is its claim
        Busy = 2,      // to the viewer: another viewer holds the session, `pid` or 0
        Full = 3,      // to the viewer: the producer has no free descriptor for it
        Stream = 4,    // to the producer: a request. To the viewer: the answer, with the segment
        Gone = 5       // to the viewer: the session no longer has this stream
    };
    uint32_t magic;
    uint32_t version;
    uint32_t type;
    int32_t  pid;
    uint64_t stream_id;
};
static_assert(sizeof(SocketMessage) == 24, "a message has no padding");

// Collects one message and its descriptor from a stream socket. It never waits.
class MessageReader {
public:
    enum class Result {
        None,     // no complete message has arrived
        Message,
        End       // the other side ended the connection or left the protocol
    };
    // `file` gets the descriptor of the message. It stays closed when the message has
    // none, and when this process has no free descriptor for it.
    Result next(int socket, SocketMessage* message, ProcessFd& file);

private:
    unsigned char bytes_[sizeof(SocketMessage)];
    size_t have_ = 0;
};

// What the socket thread of the producer needs from the client. It makes each call.
class SessionHost {
public:
    virtual ~SessionHost() = default;
    // A viewer got the session, or its connection ended. After an end, no claim of
    // that viewer stays.
    virtual void viewer_changed(bool attached, int32_t pid) = 0;
    // Give the descriptor of a stream to `send`, and keep it open until `send` returns.
    // False without such a stream.
    virtual bool lend_stream(uint64_t stream_id, const std::function<void(int)>& send) = 0;
};

// The producer's end. One thread answers the socket, so the training thread never
// waits for a viewer.
class SessionServer {
public:
    // Listen at `path` and start the thread. Null with *error on failure.
    static std::unique_ptr<SessionServer> start(SessionHost& host, int control, const std::string& path,
                                                std::string* error);
    // End the connection and the thread. No step waits for a viewer.
    ~SessionServer();
    // For a child of the producer, which has no such thread: only close its descriptors.
    void forget() { stop_write_.close(); }

private:
    explicit SessionServer(SessionHost& host, int control) : host_(host), control_(control) {}
    void run();
    void admit();
    void hold_spare();
    void serve();
    void drop();

    SessionHost& host_;
    const int    control_;        // the client owns it
    ProcessFd    listener_, stop_read_, stop_write_, spare_;
    ProcessFd    connection_;     // the viewer. Only the thread uses it
    MessageReader reader_;
    int32_t      viewer_pid_ = 0;
    pthread_t    thread_{};
    std::string  linked_;         // the socket that a long path links to, "" for a short path
};

// The viewer's end. While it is open, the session admits no other viewer. No call waits.
class SessionConnection {
public:
    enum class Answer {
        Waiting,   // the script has not answered: it can be in a debugger
        Admitted,
        Refused
    };
    // Connect to the session under the data folder `root`. Null with *error when no
    // producer listens there.
    static std::unique_ptr<SessionConnection> open(const std::string& root, const std::string& session,
                                                   std::string* error);
    // The producer's answer. `why` has the reason of a refusal.
    Answer answer(std::string* why);
    const std::string& session() const { return session_; }
    // The descriptor of the control segment after Admitted.
    int control() const { return control_.get(); }
    void close_control() { control_.close(); }

    // Ask for the segment of a stream. Keep at most CALIPER_LIVE_MAX_VIEWS requests open, so
    // the producer never meets a full socket.
    void request(uint64_t stream_id);
    int open_requests() const { return open_requests_; }
    // Handle each answer that has arrived. `take` gets a descriptor that closes after
    // the call. It gets -1 without a reason for a stream that the session no longer has,
    // and -1 with the reason when this process cannot take the descriptor.
    void receive(const std::function<void(uint64_t stream_id, int file, const std::string& reason)>& take);

    // The producer ended the connection. The mark in the control tells a close from a loss.
    bool ended() const { return ended_; }
    // False in a fork child, which does not have the connection of its parent.
    bool held() const { return static_cast<bool>(socket_); }
    // For a caller that waits for the next answer.
    int descriptor() const { return socket_.get(); }

private:
    SessionConnection() = default;

    std::string   session_;
    ProcessFd     socket_, control_;
    MessageReader reader_;
    Answer        answer_ = Answer::Waiting;
    std::string   refusal_;
    int           open_requests_ = 0;
    bool          ended_ = false;
};

}  // namespace caliper_live
