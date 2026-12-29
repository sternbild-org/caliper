#include "compute/live/live_stream_discovery.h"

#include "compute/live/live_shm.h"
#include "compute/live/platform/live_stream_discovery.h"
#include "protocol/net/json.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <string>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace caliper_live {

namespace {

// Read an owner-only regular file. The open descriptor stays tied to the
// record across replacement and until any cleanup finishes.
bool read_stream_file(int directory, const std::string& name, const std::string& path,
                      const StreamHost& host, bool temporary, SessionEntry* e) {
    auto private_record = [](const struct stat& st) {
        constexpr off_t kMaxBytes = 64 * 1024;
        return S_ISREG(st.st_mode) && st.st_uid == getuid() && (st.st_mode & 077) == 0 &&
               st.st_size > 0 && st.st_size <= kMaxBytes;
    };
    struct stat ls{};
    if (fstatat(directory, name.c_str(), &ls, AT_SYMLINK_NOFOLLOW) != 0 || !private_record(ls))
        return false;
    const int flags = O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC;
    const StreamRecord record(directory, name, flags);
    const int fd = record.get();
    if (fd < 0) return false;
    struct stat st{};
    const bool valid = fstat(fd, &st) == 0 && same_file(ls, st) && private_record(st);
    std::string text(valid ? (size_t)st.st_size : 0, '\0');
    size_t offset = 0;
    while (offset < text.size()) {
        const ssize_t n = read(fd, text.data() + offset, text.size() - offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        offset += (size_t)n;
    }
    if (!valid || offset != text.size()) return false;
    caliper_net::Json j;
    std::string err;
    if (!caliper_net::Json::parse(text.data(), text.size(), &j, &err) || !j.is_object()) return false;
    auto str = [&](const char* k) -> std::string {
        const caliper_net::Json* v = j.find(k);
        return v && v->is_string() ? v->as_string() : std::string();
    };
    auto u64 = [&](const char* k) -> uint64_t {
        const caliper_net::Json* v = j.find(k);
        uint64_t x = 0;
        return v && v->get_u64(&x) ? x : 0;
    };
    if (!host.accepts(u64("version"), str("boot_id"), u64("net_ns"))) return false;
    const uint64_t pid = u64("pid"), port = u64("port");
    const std::string url = str("stream_url");
    const std::string session = str("session");
    if (pid == 0 || pid > INT32_MAX || port == 0 || port > 65535 || session.empty() || session.size() > 128) return false;
    // Written on this machine: a data folder shared with another machine
    // holds its files too, whose pids and ports mean nothing here.
    if (str("host") != host.name) return false;
    // A stream on loopback at its own port, nothing else: the token is only
    // ever sent to 127.0.0.1.
    const std::string want = "ws://127.0.0.1:" + std::to_string(port) + "/v3/stream?token=";
    if (url.compare(0, want.size(), want) != 0 || url.size() == want.size() ||
        url.find_first_of("&#/ ", want.size()) != std::string::npos)
        return false;
    const uint64_t start_ms = u64("start_unix_ms");
    if (!record.live(directory, name, st, temporary, static_cast<int32_t>(pid), start_ms)) return false;
    e->path = path;
    e->session = session;
    e->script = str("script");
    e->pid = (int32_t)pid;
    e->protocol = (int32_t)CALIPER_LIVE_PROTOCOL_VERSION;
    e->start_unix_ms = start_ms;
    e->stream_url = url;
    const caliper_net::Json* c = j.find("control");
    e->control = c && c->is_bool() && c->as_bool();
    if (const caliper_net::Json* v = j.find("views"); v && v->is_array())
        for (const caliper_net::Json& x : v->items())
            if (x.is_string() && e->views.size() < 256) e->views.push_back(x.as_string());
    e->view_count = (int32_t)e->views.size();
    return true;
}

}  // namespace

bool list_streams(const std::string& root, std::vector<SessionEntry>* out, std::string* err) {
    out->clear();
    const std::string dir = streams_dir(root);
    DIR* d = opendir(dir.c_str());
    if (!d) {
        if (errno == ENOENT) return true;   // no script has served here
        if (err) *err = "opendir('" + dir + "'): " + std::strerror(errno);
        return false;
    }
    std::vector<std::string> names;
    while (dirent* de = readdir(d)) names.emplace_back(de->d_name);
    const int directory = dirfd(d);
    char host_buf[256] = {0};
    gethostname(host_buf, sizeof host_buf - 1);
    StreamHost host{host_buf};
    for (const auto& n : names) {
        bool temporary = false;
        if (!host.candidate(directory, n, temporary)) continue;
        if (!temporary && (n.size() < 6 || n.compare(n.size() - 5, 5, ".json") != 0)) continue;
        SessionEntry e;
        if (read_stream_file(directory, n, dir + "/" + n, host, temporary, &e)) out->push_back(std::move(e));
    }
    closedir(d);
    std::sort(out->begin(), out->end(), [](const SessionEntry& a, const SessionEntry& b) {
        return a.start_unix_ms != b.start_unix_ms ? a.start_unix_ms > b.start_unix_ms : a.pid > b.pid;
    });
    return true;
}

}  // namespace caliper_live
