// live_shm.h: host-internal helpers shared by the live client (live_client.cpp),
// the viewer-side shm source + session lister (live_run.cpp) and the core
// glue (../../runtime/live/live_core.cpp): segment layout, the atomic accessors for the
// shared sync words, header validation, process identity, the files of a session in
// <data_root>/live and the small JSON reader/writer they need.
// Plain C++ (no ObjC), header-only; nothing here crosses the C seam.
#pragma once

#include "caliper/live.h"
#include "compute/live/live_clock.h"
#include "compute/live/process_fd.h"

#include <caliper/tensor.h>

#include "protocol/base/app_paths.h"   // caliper::app_data_dir (honours the embed data_dir override)
#include "protocol/env_gen.h"

#include <array>
#include <cerrno>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string_view>
#include <string>
#include <vector>

#include <fcntl.h>
#ifdef __APPLE__
#include <libproc.h>
#endif
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace caliper_live {

// caliper_live_last_error()'s thread-local string (one instance for every TU).
inline std::string& live_err() {
    static thread_local std::string e;
    return e;
}

// --- atomics on the shared mapping ------------------------------------------
// Both processes see the same physical pages; ARM64 atomics on coherent memory
// work across processes. The __atomic builtins accept plain fields, which keeps
// the protocol structs C (live.h) instead of std::atomic members.
static_assert(__atomic_always_lock_free(sizeof(uint32_t), nullptr));
static_assert(__atomic_always_lock_free(sizeof(uint64_t), nullptr));

template <typename T> inline T load_acquire(const T* p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
template <typename T> inline T load_seqcst(const T* p)  { return __atomic_load_n(p, __ATOMIC_SEQ_CST); }
template <typename T> inline void store_release(T* p, T v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
template <typename T> inline void store_seqcst(T* p, T v)  { __atomic_store_n(p, v, __ATOMIC_SEQ_CST); }
template <typename T> inline T fetch_add(T* p, T v) { return __atomic_fetch_add(p, v, __ATOMIC_ACQ_REL); }

inline uint64_t unix_ms() {
    struct timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
}

inline uint64_t page_size() {
    static const uint64_t p = (uint64_t)getpagesize();   // 16 KB on Apple silicon
    return p;
}
inline bool round_up(uint64_t value, uint64_t alignment, uint64_t* out) {
    return !__builtin_add_overflow(value, (alignment - value % alignment) % alignment, out);
}

inline bool mapping_length_ok(uint64_t len) {
    return len > 0 && len <= SIZE_MAX && len <= (uint64_t)std::numeric_limits<off_t>::max();
}

inline bool same_file(const struct stat& a, const struct stat& b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

// --- process identity ---------------------------------------------------------
inline bool pid_alive(int32_t pid) {
    if (pid <= 0) return false;
    return kill((pid_t)pid, 0) == 0 || errno != ESRCH;
}

#if defined(__linux__)
// Field 2 can contain spaces, closing parentheses and newlines. Fields 3
// through 22 begin after the last closing parenthesis.
inline uint64_t proc_stat_start_ticks(std::string_view stat) {
    const size_t end = stat.rfind(')');
    if (end == std::string_view::npos || stat.substr(end + 1, 1) != " ") return 0;
    stat.remove_prefix(end + 2);
    for (int field = 3; field < 22; ++field) {
        const size_t sep = stat.find(' ');
        if (sep == std::string_view::npos) return 0;
        stat.remove_prefix(sep + 1);
    }
    const auto start = stat.substr(0, stat.find(' '));
    uint64_t ticks = 0;
    const auto parsed = std::from_chars(start.data(), start.data() + start.size(), ticks);
    return parsed.ec == std::errc{} && parsed.ptr == start.data() + start.size() ? ticks : 0;
}

inline std::string read_proc_file(const std::string& path) {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return {};
    std::string value;
    char buffer[4096];
    while (const size_t n = std::fread(buffer, 1, sizeof buffer, fp)) value.append(buffer, n);
    const bool ok = !std::ferror(fp);
    std::fclose(fp);
    return ok ? value : std::string{};
}

// Linux stores a boot-relative start time in the local session identity.
inline uint64_t proc_start_us(int32_t pid) {
    if (pid <= 0) return 0;
    static const long hz = sysconf(_SC_CLK_TCK);
    if (hz <= 0) return 0;
    // A proc mount can use a parent PID namespace. The self link still
    // identifies the caller when its local PID differs from the procfs PID.
    const std::string path = pid == getpid() ? "/proc/self/stat" : "/proc/" + std::to_string(pid) + "/stat";
    const uint64_t ticks = proc_stat_start_ticks(read_proc_file(path));
    return ticks / hz * 1000000ull + ticks % hz * 1000000ull / hz;
}

inline const std::string& boot_id() {
    static const std::string id = [] {
        std::string value = read_proc_file("/proc/sys/kernel/random/boot_id");
        if (!value.empty() && value.back() == '\n') value.pop_back();
        return value;
    }();
    return id;
}

#else
// Darwin discovery records use the original epoch-based process start time.
inline uint64_t proc_start_us(int32_t pid) {
    struct proc_bsdinfo bi{};
    if (pid <= 0 || proc_pidinfo((pid_t)pid, PROC_PIDTBSDINFO, 0, &bi, (int)sizeof bi) != (int)sizeof bi)
        return 0;
    return (uint64_t)bi.pbi_start_tvsec * 1000000ull + (uint64_t)bi.pbi_start_tvusec;
}
#endif

// --- session token ------------------------------------------------------------
inline bool valid_session(const char* s) {
    if (!s) return false;
    const size_t n = std::strlen(s);
    if (n < 1 || n > CALIPER_LIVE_SESSION_MAX) return false;
    for (size_t i = 0; i < n; ++i) {
        const char c = s[i];
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

// --- layout -----------------------------------------------------------------
// [header pages][slot 0: payload (page-aligned) | aux (256-aligned) | stats
// (256-aligned)][slot 1 ...][slot 2 ...]. Each slot is rounded up to whole pages
// so the next payload is page-aligned too. Offsets are relative to the start of
// the mapping, i.e. they are the byte_offset into either process's MTLBuffer.
struct Layout {
    uint32_t slot_count = CALIPER_LIVE_SLOTS;
    uint64_t header_bytes = 0;
    uint64_t payload_bytes = 0;
    uint64_t aux_bytes = 0;
    uint64_t stats_bytes = CALIPER_LIVE_STATS_BYTES;
    uint64_t slot_stride = 0;
    uint64_t segment_bytes = 0;
    uint64_t slot_offset[CALIPER_LIVE_SLOTS] = {};
    uint64_t aux_offset[CALIPER_LIVE_SLOTS] = {};
    uint64_t stats_offset[CALIPER_LIVE_SLOTS] = {};
};

inline size_t dtype_bytes(int32_t dt) {
    switch (dt) {
        case CALIPER_DT_F32: return 4;
        case CALIPER_DT_U8:  return 1;
        default:             return 0;   // other dtypes are not live payloads
    }
}

inline Layout make_layout(uint64_t payload_bytes, uint64_t aux_bytes = 0,
                          uint32_t slot_count = CALIPER_LIVE_SLOTS) {
    Layout L;
    const uint64_t pg = page_size();
    L.slot_count = slot_count;
    L.payload_bytes = payload_bytes;
    L.aux_bytes = aux_bytes;
    uint64_t pay, aux, slot_bytes, slots_bytes;
    if (slot_count == 0 || slot_count > CALIPER_LIVE_SLOTS ||
        !round_up(sizeof(CaliperLiveSegmentHeader), pg, &L.header_bytes) ||
        !round_up(payload_bytes, 256, &pay) || !round_up(aux_bytes, 256, &aux) ||
        __builtin_add_overflow(pay, aux, &slot_bytes) ||
        __builtin_add_overflow(slot_bytes, L.stats_bytes, &slot_bytes) ||
        !round_up(slot_bytes, pg, &L.slot_stride) ||
        __builtin_mul_overflow(slot_count, L.slot_stride, &slots_bytes) ||
        __builtin_add_overflow(L.header_bytes, slots_bytes, &L.segment_bytes) ||
        !mapping_length_ok(L.segment_bytes))
        return {};
    for (uint32_t i = 0; i < slot_count; ++i) {
        L.slot_offset[i] = L.header_bytes + (uint64_t)i * L.slot_stride;
        L.aux_offset[i] = aux_bytes ? L.slot_offset[i] + pay : 0;
        L.stats_offset[i] = L.slot_offset[i] + pay + aux;
    }
    return L;
}

inline uint64_t ctl_bytes() {
    const uint64_t pg = page_size();
    return ((sizeof(CaliperLiveControl) + pg - 1) / pg) * pg;
}

inline uint32_t kind_slots(uint32_t kind) {
    return kind == CALIPER_LIVE_KIND_SERIES ? 1u : (uint32_t)CALIPER_LIVE_SLOTS;
}

// --- validation ---------------------------------------------------------------
// The viewer maps what another process wrote: every field it uses to address
// memory is checked against the mapping length before use.
inline bool header_ok(const CaliperLiveSegmentHeader* h, uint64_t map_len, std::string* why) {
    auto bad = [&](const char* w) { if (why) *why = w; return false; };
    if (map_len < sizeof(*h)) return bad("mapping smaller than its header");
    if (h->magic != CALIPER_LIVE_SEG_MAGIC) return bad("bad segment magic");
    if (h->version != CALIPER_LIVE_PROTOCOL_VERSION) return bad("segment protocol version mismatch");
    if (h->struct_size < sizeof(CaliperLiveSegmentHeader)) return bad("short segment header");
    if (h->slot_count != kind_slots(h->kind)) return bad("unexpected slot_count for the kind");
    if (h->segment_bytes > map_len) return bad("segment larger than its mapping");
    if (h->stats_bytes < 2 * sizeof(float) || h->stats_bytes > CALIPER_LIVE_STATS_BYTES ||
        h->stats_bytes % sizeof(float))
        return bad("bad stats region size");
    uint64_t header_bytes;
    if (!round_up(h->struct_size, page_size(), &header_bytes) || header_bytes > h->segment_bytes)
        return bad("segment smaller than its header");
    struct Span { uint64_t start, end; };
    std::array<Span, CALIPER_LIVE_SLOTS * 3> spans;
    size_t used = 0;
    auto add_span = [&](uint64_t offset, uint64_t size, uint64_t alignment) {
        if (!size || offset % alignment || offset < header_bytes || offset > h->segment_bytes ||
            size > h->segment_bytes - offset)
            return false;
        const uint64_t end = offset + size;
        for (size_t i = 0; i < used; ++i)
            if (offset < spans[i].end && spans[i].start < end) return false;
        spans[used++] = {offset, end};
        return true;
    };
    for (uint32_t i = 0; i < h->slot_count; ++i) {
        if (!add_span(h->slot_offset[i], h->payload_bytes, page_size()))
            return bad("invalid slot payload range");
        // The writer pads both float arrays to 256 bytes. V2 requires only float alignment.
        if (h->aux_bytes && !add_span(h->aux_offset[i], h->aux_bytes, alignof(float)))
            return bad("invalid slot aux range");
        if (!add_span(h->stats_offset[i], h->stats_bytes, alignof(float)))
            return bad("invalid slot stats range");
    }
    return true;
}

// --- data root / session files -------------------------------------------------
// <root>/live/session-*. root: explicit, else $CALIPER_DATA_DIR, else the app
// data dir (caliper::app_data_dir, which an embed core's data_dir overrides).
inline std::string data_root(const char* explicit_root) {
    if (explicit_root && explicit_root[0]) return explicit_root;
    const char* env = std::getenv(caliper_env::kDataDir);
    if (env && env[0]) return env;
    return caliper::app_data_dir();
}
inline std::string sessions_dir(const std::string& root) { return root + "/live"; }

// The files of one session, which its token names. A volume can ignore the case of a
// file name, so each capital letter gets a mark.
struct SessionPaths {
    std::string token;    // its lock is the ownership of the token and the proof of life
    std::string socket;
    std::string record;
};
constexpr const char* kSessionPrefix = "session-";
constexpr const char* kTokenSuffix = ".lock";
constexpr const char* kRecordSuffix = ".json";
constexpr const char* kNewSuffix = ".new";   // a file before it takes its final name
inline SessionPaths session_paths(const std::string& dir, const std::string& session) {
    std::string stem = dir + "/" + kSessionPrefix;
    for (const char c : session) {
        const bool capital = c >= 'A' && c <= 'Z';
        if (capital) stem += '+';
        stem += capital ? (char)(c - 'A' + 'a') : c;
    }
    return {stem + kTokenSuffix, stem + ".sock", stem + kRecordSuffix};
}

// What the session list shows, from the record of the producer.
struct SessionFile {
    int32_t                  protocol = 0;
    int32_t                  pid = 0;
    uint64_t                 proc_start_us = 0;
    uint64_t                 start_unix_ms = 0;
    std::string              session;
    std::string              script;
    std::vector<std::string> views;
    bool                     viewed = false;   // a viewer holds the session
    int32_t                  viewer_pid = 0;   // 0 for a viewer that the producer cannot see
};

inline void json_str(std::string& o, const std::string& s) {
    o += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"':  o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
                else o += (char)c;
        }
    }
    o += '"';
}

inline std::string session_json(const SessionFile& f) {
    std::string o = "{\n";
    o += "  \"protocol\": " + std::to_string(f.protocol) + ",\n";
    o += "  \"pid\": " + std::to_string(f.pid) + ",\n";
    o += "  \"proc_start_us\": " + std::to_string(f.proc_start_us) + ",\n";
    o += "  \"session\": "; json_str(o, f.session); o += ",\n";
    o += "  \"script\": "; json_str(o, f.script); o += ",\n";
    o += "  \"start_unix_ms\": " + std::to_string(f.start_unix_ms) + ",\n";
    o += "  \"views\": [";
    for (size_t i = 0; i < f.views.size(); ++i) { if (i) o += ", "; json_str(o, f.views[i]); }
    o += "],\n";
    o += "  \"viewed\": " + std::to_string((int)f.viewed) + ",\n";
    o += "  \"viewer_pid\": " + std::to_string(f.viewer_pid) + "\n}\n";
    return o;
}

// A small reader for the flat object that session_json writes, in each version.
class JsonReader {
public:
    explicit JsonReader(const std::string& s) : s_(s) {}
    bool parse(SessionFile* f) {
        ws();
        if (!eat('{')) return false;
        ws();
        if (eat('}')) return true;
        for (;;) {
            std::string key;
            ws();
            if (!str(&key)) return false;
            ws();
            if (!eat(':')) return false;
            ws();
            if (peek() == '"') {
                std::string v;
                if (!str(&v)) return false;
                if (key == "session") f->session = v;
                else if (key == "script") f->script = v;
            } else if (peek() == '[') {
                std::vector<std::string> v;
                if (!strs(&v)) return false;
                if (key == "views") f->views = std::move(v);
            } else if (s_.compare(i_, 4, "true") == 0) {   // an ownership mark of version 2
                i_ += 4;
            } else {
                uint64_t n = 0;
                if (!num(&n)) return false;
                if (key == "protocol") f->protocol = (int32_t)n;
                else if (key == "pid" && n <= INT32_MAX) f->pid = (int32_t)n;
                else if (key == "proc_start_us") f->proc_start_us = n;
                else if (key == "start_unix_ms") f->start_unix_ms = n;
                else if (key == "viewed") f->viewed = n != 0;
                else if (key == "viewer_pid" && n <= INT32_MAX) f->viewer_pid = (int32_t)n;
            }
            ws();
            if (eat(',')) continue;
            if (eat('}')) return true;
            return false;
        }
    }

private:
    char peek() const { return i_ < s_.size() ? s_[i_] : '\0'; }
    bool eat(char c) { if (peek() == c) { ++i_; return true; } return false; }
    void ws() { while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\n' || s_[i_] == '\r' || s_[i_] == '\t')) ++i_; }
    bool num(uint64_t* out) {
        size_t start = i_;
        while (i_ < s_.size() && s_[i_] >= '0' && s_[i_] <= '9') ++i_;
        const auto parsed = std::from_chars(s_.data() + start, s_.data() + i_, *out);
        return parsed.ec == std::errc{};
    }
    bool str(std::string* out) {
        if (!eat('"')) return false;
        out->clear();
        while (i_ < s_.size()) {
            char c = s_[i_++];
            if (c == '"') return true;
            if (c != '\\') { *out += c; continue; }
            if (i_ >= s_.size()) return false;
            char e = s_[i_++];
            switch (e) {
                case '"': *out += '"'; break;
                case '\\': *out += '\\'; break;
                case '/': *out += '/'; break;
                case 'n': *out += '\n'; break;
                case 'r': *out += '\r'; break;
                case 't': *out += '\t'; break;
                case 'u': {
                    if (i_ + 4 > s_.size()) return false;
                    unsigned v = (unsigned)std::strtoul(s_.substr(i_, 4).c_str(), nullptr, 16);
                    i_ += 4;
                    *out += v < 0x80 ? (char)v : '?';
                    break;
                }
                default: return false;
            }
        }
        return false;
    }
    bool strs(std::vector<std::string>* out) {
        if (!eat('[')) return false;
        ws();
        if (eat(']')) return true;
        for (;;) {
            ws();
            std::string v;
            if (!str(&v)) return false;
            out->push_back(std::move(v));
            ws();
            if (eat(',')) continue;
            return eat(']');
        }
    }
    const std::string& s_;
    size_t i_ = 0;
};

inline bool read_session_file(const std::string& path, SessionFile* f) {
    const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st{};
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != getuid()) {
        close(fd);
        return false;
    }
    FILE* fp = fdopen(fd, "rb");
    if (!fp) { close(fd); return false; }
    std::string s;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, fp)) > 0 && s.size() < (1u << 20)) s.append(buf, n);
    const bool ok = !std::ferror(fp) && n == 0;
    std::fclose(fp);
    *f = SessionFile{};
    return ok && JsonReader(s).parse(f) && f->pid > 0 && valid_session(f->session.c_str());
}

// --- ownership of a token --------------------------------------------------------
// A producer holds flock(LOCK_EX) on its token file while it lives. The kernel releases
// the lock when the producer dies, so a free lock states its death in every PID namespace.
enum class LockState { Missing, Unknown, Free, Held };

// The probe takes a shared lock for an instant when the producer has gone. It cannot
// refuse a new producer, which locks its token file before the file gets its name.
inline LockState lock_state(const std::string& path) {
    const ProcessFd file([&] {
        const int flags = O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC;
        const int fd = open(path.c_str(), O_RDONLY | flags);
        // A lock needs no access mode, and a umask can remove read permission.
        return fd < 0 && errno == EACCES ? open(path.c_str(), O_WRONLY | flags) : fd;
    });
    if (!file) return errno == ENOENT ? LockState::Missing : LockState::Unknown;
    struct stat st{};
    if (fstat(file.get(), &st) != 0 || !S_ISREG(st.st_mode)) return LockState::Unknown;
    int rc;
    do { rc = flock(file.get(), LOCK_SH | LOCK_NB); } while (rc != 0 && errno == EINTR);
    if (rc == 0) return LockState::Free;
    return errno == EWOULDBLOCK ? LockState::Held : LockState::Unknown;
}

// Orders the claim of a token and the cleanup of a dead session. The lock is on
// <dir>/.lock, which needs only the write and search permission that the other files
// need. A producer waits for the lock. The list does not wait, because it runs on the
// viewer's frame thread and can try again. A live producer needs no lock for its own
// files, because only the owner of a free token removes them.
class SessionDirectoryLock {
public:
    explicit SessionDirectoryLock(const std::string& path, bool wait = true) {
        const size_t slash = path.rfind('/');
        const std::string dir = slash == std::string::npos ? "." : path.substr(0, slash ? slash : 1);
        // A lock needs no access mode. Write access lets NFS emulate the lock,
        // and read access is the alternative when a umask removed write access.
        const std::string file = dir + "/.lock";
        // O_NONBLOCK: a FIFO under this name must not stop the open.
        lock_.open([&] {
            const int flags = O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK;
            const int fd = open(file.c_str(), O_WRONLY | O_CREAT | flags, 0600);
            return fd < 0 && errno == EACCES ? open(file.c_str(), O_RDONLY | flags) : fd;
        });
        if (lock_.get() < 0) return;
        struct stat st{};
        if (fstat(lock_.get(), &st) != 0 || !S_ISREG(st.st_mode)) {
            lock_.close();
            errno = EINVAL;
            return;
        }
        int rc;
        do { rc = flock(lock_.get(), wait ? LOCK_EX : LOCK_EX | LOCK_NB); } while (rc < 0 && errno == EINTR);
        if (rc < 0) { const int error = errno; lock_.close(); errno = error; }
    }
    SessionDirectoryLock(const SessionDirectoryLock&) = delete;
    SessionDirectoryLock& operator=(const SessionDirectoryLock&) = delete;
    explicit operator bool() const { return lock_.get() >= 0; }

private:
    ProcessFd lock_;
};

// The text for a failed call. The limit of open files has its own text (live_socket.h).
std::string call_error(int code);

// Remove what a dead producer left. The caller owns the token, or it holds the lock of
// the folder and the token has no owner.
void remove_session_files(const SessionPaths& paths);

// Take the token for the life of this producer. The file is locked before it gets its
// name, so no other process meets it without its lock.
inline bool claim_token(const SessionPaths& paths, const std::string& session, ProcessFd& token,
                        std::string* why) {
    const SessionDirectoryLock lock(paths.token);
    if (!lock) { *why = "lock(session directory): " + call_error(errno); return false; }
    const LockState owner = lock_state(paths.token);
    if (owner == LockState::Unknown) {
        *why = "cannot read the lock of '" + paths.token + "': " + call_error(errno);
        return false;
    }
    if (owner == LockState::Held) {
        SessionFile record;
        *why = "session '" + session + "' is in use";
        if (read_session_file(paths.record, &record)) *why += " by pid " + std::to_string(record.pid);
        return false;
    }
    // Only a holder of the folder lock makes this file, so an old one has no writer.
    const std::string next = paths.token + kNewSuffix;
    unlink(next.c_str());
    ProcessFd file([&] {
        return open(next.c_str(), O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    });
    if (!file) { *why = "open('" + next + "'): " + call_error(errno); return false; }
    if (flock(file.get(), LOCK_EX | LOCK_NB) != 0 || rename(next.c_str(), paths.token.c_str()) != 0) {
        *why = "lock('" + paths.token + "'): " + call_error(errno);
        unlink(next.c_str());
        return false;
    }
    token.take(file);
    remove_session_files(paths);
    return true;
}

// Write a complete record before it takes its final name. Only the producer that owns the
// token writes it. No fsync is needed, because the record serves only while the producer runs.
inline bool write_session_file(const std::string& path, const SessionFile& f, std::string* why) {
    const std::string next = path + kNewSuffix;
    unlink(next.c_str());
    const ProcessFd file([&] {
        return open(next.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    });
    if (!file) { *why = "open('" + next + "'): " + call_error(errno); return false; }
    const std::string body = session_json(f);
    const char* p = body.data();
    size_t left = body.size();
    while (left) {
        const ssize_t w = write(file.get(), p, left);
        if (w < 0) {
            if (errno == EINTR) continue;
            break;
        }
        p += w;
        left -= (size_t)w;
    }
    if (!left && rename(next.c_str(), path.c_str()) == 0) return true;
    *why = "write('" + path + "'): " + call_error(errno);
    unlink(next.c_str());
    return false;
}

inline bool ensure_dir(const std::string& d) {
    struct stat st{};
    if (stat(d.c_str(), &st) == 0) return S_ISDIR(st.st_mode);
    // parents first (the data root may not exist yet)
    const size_t slash = d.find_last_of('/');
    if (slash != std::string::npos && slash > 0) ensure_dir(d.substr(0, slash));
    return mkdir(d.c_str(), 0700) == 0 || errno == EEXIST;
}

}  // namespace caliper_live
