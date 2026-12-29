// Tests CUDA snapshot publication and lifetime with an independent local reader.
#include <caliper/torch.hpp>
#include "caliper/live.h"
#include "compute/device/cuda/cuda_driver.h"
#include <atomic>
#include <c10/cuda/CUDACachingAllocator.h>
#include <c10/cuda/CUDAStream.h>
#include <cuda_runtime_api.h>
#include <fstream>
#include <future>
#include <spawn.h>
#include <sstream>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include "stream_linux.h"

using Run = caliper::Session;

namespace {

using Floats = std::vector<float>;

struct Frame {
    uint64_t id, seq;
    unsigned slot;
    std::array<Floats, 3> expected;
};

uint64_t digest(const Floats& values) {
    uint64_t result = 14695981039346656037ULL;
    const auto* bytes = reinterpret_cast<const unsigned char*>(values.data());
    for (size_t i = 0; i < values.size() * sizeof(float); ++i)
        result = (result ^ bytes[i]) * 1099511628211ULL;
    return result;
}

// Relate the actual producer tensor address and the reader kernel input to
// the same inode and file offset. The processes need not share virtual addresses.
std::pair<uint64_t, uint64_t> backing(pid_t pid, uintptr_t address) {
    std::ifstream maps("/proc/" + std::to_string(pid) + "/maps");
    std::string line;
    while (std::getline(maps, line)) {
        unsigned long start, end, offset, inode;
        if (std::sscanf(line.c_str(), "%lx-%lx %*s %lx %*s %lu", &start, &end, &offset, &inode) == 4 &&
            start <= address && address < end) {
            REQUIRE(inode != 0);
            return {inode, offset + address - start};
        }
    }
    FAIL("missing slot mapping");
    return {};
}

struct Reader {
    int fd = -1;
    pid_t pid = -1;

    void start(const Run& session, int device) {
        int pair[2];
        REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
        fd = pair[0];
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addclose(&actions, fd);
        for (int target : {STDIN_FILENO, STDOUT_FILENO})
            posix_spawn_file_actions_adddup2(&actions, pair[1], target);
        posix_spawn_file_actions_addclose(&actions, pair[1]);
        const auto root = session.local_data_dir();
        auto token = session.local_session(), ordinal = std::to_string(device);
        const char* args[] = {CALIPER_CPP_CUDA_READER, "--read-cuda", root.c_str(), token.c_str(),
                              ordinal.c_str(), nullptr};
        int rc = posix_spawn(&pid, args[0], &actions, nullptr, const_cast<char* const*>(args), environ);
        posix_spawn_file_actions_destroy(&actions);
        close(pair[1]);
        REQUIRE(rc == 0);
        REQUIRE(line() == "ready " + std::to_string(pid) + " " + ordinal);
        REQUIRE(session.local_attached());
    }

    ~Reader() {
        if (fd >= 0) close(fd);
        if (pid > 0) {
            int status = 0;
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            CHECK(status == 0);
        }
    }

    std::string line(const std::string& command = {}) {
        if (!command.empty()) {
            const auto request = command + "\n";
            REQUIRE(send(fd, request.data(), request.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(request.size()));
        }
        std::string result;
        char c;
        while (recv(fd, &c, 1, 0) == 1) {
            if (c == '\n') return result;
            result += c;
        }
        FAIL("POSIX reader disconnected");
        return {};
    }

    Frame hold(const std::string& view, uint64_t sequence, const Observation& trace,
               Floats data, Floats stats, Floats aux = {}) {
        REQUIRE(trace.host_reads.load() == 0);
        REQUIRE(trace.addresses[0] != 0);
        std::string response;
        do { response = line(view); } while (response == "pending");
        REQUIRE(response != "pending");
        std::istringstream in(response);
        Frame frame{};
        frame.expected = {std::move(data), std::move(aux), std::move(stats)};
        std::string state;
        uintptr_t context, base;
        uint64_t length;
        REQUIRE(bool(in >> state >> frame.id >> frame.seq >> frame.slot >> context >> base >> length));
        REQUIRE(state == "held");
        REQUIRE(frame.seq == sequence);
        REQUIRE(frame.slot < CALIPER_LIVE_SLOTS);
        CHECK(context != 0);
        for (size_t i = 0; i < frame.expected.size(); ++i) {
            uintptr_t address;
            uint64_t bytes;
            REQUIRE(bool(in >> address >> bytes));
            REQUIRE(bytes == frame.expected[i].size() * sizeof(float));
            if (!bytes) continue;
            REQUIRE(address >= base);
            REQUIRE(address - base <= length);
            REQUIRE(bytes <= length - (address - base));
            CHECK(backing(getpid(), trace.addresses[i]) == backing(pid, address));
        }
        return frame;
    }

    // The reply to a view request that must return no frame. A frame that
    // arrived is released, so that the reader can end.
    void expect(const std::string& view, const std::string& reply) {
        const auto state = line(view);
        CHECK(state == reply);
        if (state.rfind("held", 0) == 0) line("finish");
    }

    void finish(const Frame& frame) {
        std::istringstream in(line("finish"));
        uint64_t id, seq;
        REQUIRE(bool(in >> id >> seq));
        CHECK(id == frame.id);
        CHECK(seq == frame.seq);
        for (const auto& region : frame.expected) {
            uint64_t cpu, gpu;
            REQUIRE(bool(in >> cpu >> gpu));
            CHECK(cpu == digest(region));
            CHECK(gpu == digest(region));
        }
    }
};

struct WriterGate {
    std::promise<void> release;
    std::shared_future<void> released = release.get_future().share();
    explicit WriterGate(cudaStream_t stream) {
        auto wait = [](void* p) {
            std::unique_ptr<std::shared_future<void>> signal(static_cast<std::shared_future<void>*>(p));
            signal->wait();
        };
        auto signal = std::make_unique<std::shared_future<void>>(released);
        REQUIRE(cudaLaunchHostFunc(stream, wait, signal.get()) == cudaSuccess);
        signal.release();
    }
    ~WriterGate() { release.set_value(); }
};

// Declare the thread before the gate or the input that blocks it. The gate
// then opens first when a check fails, and the thread can end.
struct Joined {
    std::thread thread;
    ~Joined() {
        if (thread.joinable()) thread.join();
    }
};

// A generic device view whose host callback waits. The call that reads it
// stays between two blocks of the session until finish().
struct BlockedInput {
    std::promise<void> entered, release;
    std::future<void> reached = entered.get_future();
    std::shared_future<void> released = release.get_future().share();
    std::shared_ptr<Floats> values = std::make_shared<Floats>(4, 5.f);
    std::thread call;
    bool open = false;

    caliper::TensorView view(int ordinal) {
        caliper::TensorView tv;
        tv.device = caliper::Device::cuda(ordinal);
        tv.shape = {2, 2};
        tv.to_cpu = [this] {
            entered.set_value();
            released.wait();
            return caliper::TensorView::from_cpu(values->data(), caliper::DType::F32, {2, 2}, {}, values);
        };
        return tv;
    }

    void finish() {
        if (!open) release.set_value();
        open = true;
        if (call.joinable()) call.join();
    }

    ~BlockedInput() { finish(); }
};

// Launch a kernel on the writer stream and throw before an event records it.
// Only the stream can then prove that the kernel ended.
struct FailedLaunch final : caliper::detail::StreamWrite {
    FailedLaunch(c10::Stream writer, torch::Tensor target) : stream(writer), scratch(std::move(target)) {}
    c10::Stream stream;
    torch::Tensor scratch;

    void enqueue(const caliper::detail::StreamSlot&, caliper::TensorView&, caliper::TensorView*) override {
        c10::StreamGuard guard(stream);
        scratch.fill_(1);
        throw std::runtime_error("injected failure after the first kernel");
    }

    caliper::detail::Completion query() noexcept override {
        try {
            return stream.query() ? caliper::detail::Completion::Failed : caliper::detail::Completion::Pending;
        } catch (...) {
            return caliper::detail::Completion::Unknown;
        }
    }
};

// Let enqueue() succeed. Report failure only when the real write completes.
struct FailedCompletion final : caliper::detail::StreamWrite {
    FailedCompletion(std::unique_ptr<caliper::detail::StreamWrite> writer,
                     std::shared_ptr<std::promise<void>> retired)
        : writer(std::move(writer)), retired(std::move(retired)) {}

    ~FailedCompletion() override {
        writer.reset();
        retired->set_value();
    }

    void enqueue(const caliper::detail::StreamSlot& slot, caliper::TensorView& source,
                 caliper::TensorView* aux) override {
        writer->enqueue(slot, source, aux);
    }

    caliper::detail::Completion query() noexcept override {
        const auto state = writer->query();
        return state == caliper::detail::Completion::Ready ? caliper::detail::Completion::Failed : state;
    }

    std::unique_ptr<caliper::detail::StreamWrite> writer;
    std::shared_ptr<std::promise<void>> retired;
};

// Reports the first question for the end of a write after watch became true.
// An unknown answer reports at once, because the thread then asks no more.
struct Question {
    std::atomic<bool> watch{false}, told{false};
    std::promise<void> asked;
    void after(caliper::detail::Completion state) {
        const bool last = state == caliper::detail::Completion::Unknown;
        if ((watch || last) && !told.exchange(true)) asked.set_value();
    }
};

// The completion worker asks the write itself. The network pump asks its observation.
struct AskedWrite final : caliper::detail::StreamWrite {
    AskedWrite(std::unique_ptr<caliper::detail::StreamWrite> writer, std::shared_ptr<Question> worker,
               std::shared_ptr<Question> pump)
        : writer(std::move(writer)), worker(std::move(worker)), pump(std::move(pump)) {}

    void enqueue(const caliper::detail::StreamSlot& slot, caliper::TensorView& source,
                 caliper::TensorView* aux) override {
        writer->enqueue(slot, source, aux);
        auto* observation = source.to_cpu.target<caliper::detail::StreamObservation>();
        REQUIRE(observation);
        observation->query = [ask = observation->query, pump = pump] {
            const auto state = ask();
            pump->after(state);
            return state;
        };
    }

    caliper::detail::Completion query() noexcept override {
        const auto state = writer->query();
        worker->after(state);
        return state;
    }

    std::unique_ptr<caliper::detail::StreamWrite> writer;
    std::shared_ptr<Question> worker, pump;
};

void subscribe(caliper_test::TestViewer& viewer, uint32_t id, const char* view) {
    wire::Subscribe sub;
    sub.request_id = sub.sub = id;
    sub.view = view;
    REQUIRE(viewer.send(sub));
    wire::ViewReply reply;
    REQUIRE(viewer.wait_for<wire::ViewReply>(&reply, [&](const auto& r) { return r.sub == id; }));
    REQUIRE(reply.error.is_null());
}

bool received(caliper_test::TestViewer& viewer, uint32_t id, float value) {
    wire::Snapshot snap;
    std::shared_ptr<const caliper_net::Bytes> raw;
    if (!viewer.wait_for<wire::Snapshot>(&snap, [&](const auto& s) { return s.sub == id; }, &raw)) return false;
    const Floats expected(4, value);
    return snap.data.shape == std::vector<int64_t>{2, 2} &&
           std::memcmp(snap.data.data, expected.data(), expected.size() * sizeof(float)) == 0;
}

// Index 0 of the allocator statistics is the aggregate of all pools.
int64_t allocated_bytes(int ordinal) {
    return c10::cuda::CUDACachingAllocator::getDeviceStats(ordinal).allocated_bytes[0].current;
}

// The device of a test that holds a stream, or -1 when the test cannot run.
// Without the caching allocator, each LibTorch allocation or release can wait
// for the whole device, and thus for the held stream.
int held_stream_device() {
    if (!torch::cuda::is_available() || caliper_test::force_no_gpu() ||
        !caliper::detail::CaptureCheck<c10::Stream>::available) {
        CALIPER_NOTE_NO_GPU("CUDA LibTorch with stream capture queries is unavailable");
        return -1;
    }
    int ordinal = -1;
    REQUIRE(cudaGetDevice(&ordinal) == cudaSuccess);
    if (!caliper_host::cudadrv::query_device(ordinal).ats_access) {
        CALIPER_NOTE_NO_GPU("the selected device lacks pageable access through host page tables");
        return -1;
    }
    if (std::getenv("PYTORCH_NO_CUDA_MEMORY_CACHING")) {
        MESSAGE("PYTORCH_NO_CUDA_MEMORY_CACHING is set, so this held-stream test does not run");
        return -1;
    }
    return ordinal;
}

}  // namespace

TEST_CASE("CUDA local producer writes mapped slots in order for the independent POSIX reader") {
    if (!torch::cuda::is_available() || caliper_test::force_no_gpu() ||
        !caliper::detail::CaptureCheck<c10::Stream>::available)
        CALIPER_SKIP_NO_GPU("CUDA LibTorch with stream capture queries is unavailable");
    int ordinal = -1;
    REQUIRE(cudaGetDevice(&ordinal) == cudaSuccess);
    if (!caliper_host::cudadrv::query_device(ordinal).ats_access)
        CALIPER_SKIP_NO_GPU("the selected device lacks pageable access through host page tables");

    Run session;
    caliper::LocalOptions local;
    local.data_dir = CALIPER_CPP_TEST_SCRATCH_DIR;
    session.open_local(local);
    Reader reader;
    reader.start(session, ordinal);
    const auto device = torch::TensorOptions().device(torch::kCUDA, ordinal).dtype(torch::kFloat);
    const auto writer = c10::cuda::getStreamFromPool(false, ordinal);
    REQUIRE(writer != c10::cuda::getDefaultCUDAStream(ordinal));
    caliper::ShowOptions plain;
    plain.rate_hz = 0;
    auto emit = [&](float value, bool fail = false) {
        auto trace = std::make_shared<Observation>();
        trace->fail = fail;
        auto view = observe(torch::full({2, 2}, value, device), trace);
        if (fail) {
            CHECK_THROWS_AS(session.show(view, "heat", plain), std::runtime_error);
        } else {
            REQUIRE(session.show(view, "heat", plain));
        }
        return trace;
    };
    // Warm the default stream allocator before a host function holds the
    // other stream. A cold cudaMalloc can synchronize the device.
    auto warm = std::make_shared<Observation>();
    REQUIRE(session.show(observe(torch::zeros({2, 2}, device), warm), "warm", plain));
    reader.finish(reader.hold("warm", 1, *warm, Floats(4, 0), {0, 0}));
    session.remove("warm");
    // A held stream also holds every wait for the whole device. Without the
    // caching allocator, each LibTorch allocation or release in a view call can
    // wait for the whole device, and the hold ends only after that call.
    const bool held_streams = std::getenv("PYTORCH_NO_CUDA_MEMORY_CACHING") == nullptr;
    if (!held_streams) MESSAGE("PYTORCH_NO_CUDA_MEMORY_CACHING is set, so the held-stream checks do not run");
    if (held_streams) {
        c10::StreamGuard current(writer.unwrap());
        auto first = reader.hold("heat", 1, *emit(1), Floats(4, 1), {1, 1});
        std::shared_ptr<Observation> second;
        {
            WriterGate block(writer.stream());
            second = emit(2);
            CHECK(reader.line("heat") == "pending");
        }
        // No sender call and no network pump drives this publication.
        auto next = reader.hold("heat", 2, *second, Floats(4, 2), {2, 2});
        CHECK(first.id == next.id);
        CHECK(first.slot != next.slot);
        auto third = emit(3);
        // Two claims and the third acquisition or publication fill the ring.
        // The call starts no writer. Without a network transport it also
        // reads nothing from the device.
        auto busy = emit(4);
        CHECK(busy->writes.load() == 0);
        CHECK(busy->addresses[0] == 0);
        CHECK(busy->host_reads.load() == 0);
        reader.finish(first);
        reader.finish(next);
        reader.finish(reader.hold("heat", 3, *third, Floats(4, 3), {3, 3}));
        emit(5, true);
        auto good = emit(6);
        reader.finish(reader.hold("heat", 4, *good, Floats(4, 6), {6, 6}));

        // A faster second stream cannot publish over an older pending write
        // and then have the stale write appear as the newest observation.
        // Both writes retire together when the held stream completes. The
        // newest is published and the older one gives its slot back.
        std::shared_ptr<Observation> latest;
        {
            WriterGate block(writer.stream());
            emit(7);
            c10::StreamGuard other(c10::cuda::getDefaultCUDAStream(ordinal).unwrap());
            latest = emit(8);
            c10::cuda::getDefaultCUDAStream(ordinal).synchronize();
            CHECK(reader.line("heat") == "pending");
        }
        reader.finish(reader.hold("heat", 5, *latest, Floats(4, 8), {8, 8}));
        {
            WriterGate block(writer.stream());
            emit(9);
            session.remove("heat");
            CHECK(reader.line("heat") == "missing");
        }
    }
    {
        // Conversion and publication accept graph capture. Only the call that
        // writes a CUDA slot rejects it, before it changes the session.
        c10::StreamGuard current(writer.unwrap());
        auto x = torch::ones({2, 2}, device);
        REQUIRE(cudaStreamBeginCapture(writer.stream(), cudaStreamCaptureModeThreadLocal) == cudaSuccess);
        caliper::TensorView captured;
        CHECK_NOTHROW(captured = caliper::from_torch(x));
        CHECK_NOTHROW(session.publish("captured", captured));
        CHECK_THROWS_AS(session.show(captured, "captured", plain), std::invalid_argument);
        cudaGraph_t graph = nullptr;
        REQUIRE(cudaStreamEndCapture(writer.stream(), &graph) == cudaSuccess);
        REQUIRE(cudaGraphDestroy(graph) == cudaSuccess);
        session.unpublish("captured");
        CHECK(reader.line("captured") == "missing");
    }

    session.serve();  // Idle network. All three model layouts must stay on CUDA.
    auto tiled = std::make_shared<Observation>();
    caliper::ShowOptions show;
    show.dims = {"filter", "height", "width"};
    show.data_view_json = R"({"tile":"filter"})";
    REQUIRE(session.show(observe(torch::arange(1, 13, device).view({3, 2, 2}), tiled), "conv1.filters", show));
    const float nan = std::numeric_limits<float>::quiet_NaN();
    auto filters = reader.hold("conv1.filters", 1, *tiled,
        {1, 2, 5, 6, 3, 4, 7, 8, 9, 10, nan, nan, 11, 12, nan, nan}, {1, 12});
    show.dims[0] = "channel";
    show.data_view_json = R"({"tile":"channel"})";
    auto act = std::make_shared<Observation>();
    REQUIRE(session.show(observe(torch::arange(1, 9, device).view({2, 2, 2}), act), "conv1.act", show));
    reader.finish(filters);
    reader.finish(reader.hold("conv1.act", 1, *act, {1, 2, 5, 6, 3, 4, 7, 8}, {1, 8}));

    auto points = std::make_shared<Observation>();
    caliper::PointsOptions opts;
    opts.classes = 2;
    opts.rate_hz = 0;
    REQUIRE(session.points(observe(torch::arange(1, 5, device).view({2, 2}), points),
                           caliper::from_torch(torch::arange(2, device.dtype(torch::kLong))), "embedding", opts));
    auto old = reader.hold("embedding", 1, *points, {1, 2, 0, 3, 4, 0}, {0, 1, 1, 3, 2, 4, 0, 0}, {0, 1});
    auto replacement = std::make_shared<Observation>();
    REQUIRE(session.points(observe(torch::ones({1, 3}, device), replacement),
                           caliper::from_torch(torch::zeros({1}, torch::kLong)), "embedding", opts));
    reader.finish(old);
    auto fresh = reader.hold("embedding", 1, *replacement, {1, 1, 1}, {0, 0, 1, 1, 1, 1, 1, 1}, {0});
    CHECK(old.id != fresh.id);
    reader.finish(fresh);

    auto bins = std::make_shared<Observation>();
    caliper::HistogramOptions hist;
    hist.bins = 4;
    auto vals = torch::tensor({0.f, 1.f, 2.f, 4.f, nan, INFINITY}, device);
    REQUIRE(session.histogram(observe(vals, bins), "fc1.weight.hist", hist));
    reader.finish(reader.hold("fc1.weight.hist", 1, *bins, {1, 1, 1, 1}, {0, 4}));
    hist.rate_hz = 0;
    auto constant = std::make_shared<Observation>();
    REQUIRE(session.histogram(observe(torch::full({2}, 3, device), constant), "fc1.weight.hist", hist));
    auto last = reader.hold("fc1.weight.hist", 2, *constant, {0, 0, 2, 0}, {2, 4});
    if (held_streams) {
        c10::StreamGuard current(writer.unwrap());
        WriterGate block(writer.stream());
        emit(10);
        session.close_local();
    } else {
        session.close_local();
    }
    reader.finish(last);
}
TEST_CASE("CUDA slot route keeps no work for a full ring and a held stream does not delay another view") {
    const int ordinal = held_stream_device();
    if (ordinal < 0) return;
    Run session;
    caliper::LocalOptions local;
    local.data_dir = CALIPER_CPP_TEST_SCRATCH_DIR;
    session.open_local(local);
    session.serve();  // A dropped call then takes the host route for its network data.
    Reader reader;
    reader.start(session, ordinal);
    const auto device = torch::TensorOptions().device(torch::kCUDA, ordinal).dtype(torch::kFloat);
    const auto first = c10::cuda::getStreamFromPool(false, ordinal);
    const auto second = c10::cuda::getStreamFromPool(false, ordinal);
    REQUIRE(first != second);
    caliper::ShowOptions plain;
    plain.rate_hz = 0;
    const auto ones = torch::full({2, 2}, 1.f, device), twos = torch::full({2, 2}, 2.f, device);
    // The other streams read the tensors only after the fills complete.
    c10::cuda::getCurrentCUDAStream(ordinal).synchronize();
    auto emit = [&](const torch::Tensor& x, const char* view) {
        auto trace = std::make_shared<Observation>();
        REQUIRE(session.show(observe(x, trace), view, plain));
        return trace;
    };
    // Warm the allocator of each stream before a host function holds one.
    {
        c10::StreamGuard current(first.unwrap());
        reader.finish(reader.hold("heat", 1, *emit(ones, "heat"), Floats(4, 1), {1, 1}));
    }
    c10::StreamGuard current(second.unwrap());
    reader.finish(reader.hold("heat", 2, *emit(ones, "heat"), Floats(4, 1), {1, 1}));
    reader.finish(reader.hold("other", 1, *emit(twos, "other"), Floats(4, 2), {2, 2}));

    std::shared_ptr<Observation> accepted;
    {
        WriterGate block(first.stream());
        {
            c10::StreamGuard held(first.unwrap());
            CHECK(emit(ones, "heat")->writes.load() == 1);
        }
        // The published slot, the held write and this write fill the ring.
        accepted = emit(ones, "heat");
        CHECK(accepted->writes.load() == 1);
        const auto before = allocated_bytes(ordinal);
        for (int i = 0; i <= CALIPER_LIVE_SLOTS; ++i) {
            auto dropped = emit(ones, "heat");
            CHECK(dropped->writes.load() == 0);
            CHECK(dropped->addresses[0] == 0);
            CHECK(dropped->host_reads.load() == 1);
        }
        // The worker can release a completed write in this interval, so the
        // check is only that the dropped calls keep no device memory.
        CHECK(allocated_bytes(ordinal) <= before);
        // The other view completes on this stream while the first stream stays held.
        reader.finish(reader.hold("other", 2, *emit(twos, "other"), Floats(4, 2), {2, 2}));
        CHECK(reader.line("heat") == "pending");
    }
    reader.finish(reader.hold("heat", 3, *accepted, Floats(4, 1), {1, 1}));
}

TEST_CASE("CUDA slot write reads the original allocation after resize_() replaces the storage") {
    const int ordinal = held_stream_device();
    if (ordinal < 0) return;
    Run session;
    caliper::LocalOptions local;
    local.data_dir = CALIPER_CPP_TEST_SCRATCH_DIR;
    session.open_local(local);
    Reader reader;
    reader.start(session, ordinal);
    const auto device = torch::TensorOptions().device(torch::kCUDA, ordinal).dtype(torch::kFloat);
    const auto source = c10::cuda::getStreamFromPool(false, ordinal);
    const auto writer = c10::cuda::getStreamFromPool(false, ordinal);
    REQUIRE(source != writer);
    caliper::ShowOptions plain;
    plain.rate_hz = 0;
    auto emit = [&](const torch::Tensor& x, const char* view) {
        auto trace = std::make_shared<Observation>();
        REQUIRE(session.show(observe(x, trace), view, plain));
        return trace;
    };
    // Warm the allocator of the writer stream: the blocks of a view call and
    // the block that resize_() takes.
    {
        c10::StreamGuard current(writer.unwrap());
        reader.finish(reader.hold("warm", 1, *emit(torch::zeros({2, 4}, device), "warm"), Floats(8, 0), {0, 0}));
        session.remove("warm");
    }
    // The source stream allocates the tensor. The writer stream reads it only
    // after the fill completes.
    torch::Tensor x;
    {
        c10::StreamGuard current(source.unwrap());
        x = torch::full({2, 2}, 7.f, device);
        source.synchronize();
    }
    const void* original = x.data_ptr();
    std::shared_ptr<Observation> trace;
    torch::Tensor reuse;
    {
        c10::StreamGuard current(writer.unwrap());
        WriterGate block(writer.stream());
        trace = emit(x, "heat");
        // The grow-only resize takes a new allocation and frees the original
        // one, which the queued slot write still reads.
        x.resize_({2, 4});
        REQUIRE(x.data_ptr() != original);
        // The allocator must not give the original block to its own stream
        // before the writer stream passes the slot write.
        c10::StreamGuard other(source.unwrap());
        reuse = torch::full({2, 2}, -1.f, device);
        source.synchronize();
        CHECK(reuse.data_ptr() != original);
    }
    reader.finish(reader.hold("heat", 1, *trace, Floats(4, 7), {7, 7}));
}

TEST_CASE("a call that waited outside the session lock does not publish after remove or reopen") {
    const int ordinal = held_stream_device();
    if (ordinal < 0) return;
    Run session;
    caliper::LocalOptions local;
    local.data_dir = CALIPER_CPP_TEST_SCRATCH_DIR;
    session.open_local(local);
    caliper::OfferSource grid;
    grid.name = "a";
    grid.sizes = {2, 2};
    {
        Reader reader;
        reader.start(session, ordinal);
        // update_source() waits in its host callback. The view is removed and
        // offered again under the same name.
        session.offer("grid", {grid});
        BlockedInput input;
        input.call = std::thread([&] { session.update_source("grid", "a", input.view(ordinal)); });
        input.reached.wait();
        session.remove("grid");
        session.offer("grid", {grid});
        input.finish();
        reader.expect("grid", "missing");

        // show() waits for its host copy of an image on a held stream. The
        // view is removed. The late call does not create it again.
        const auto writer = c10::cuda::getStreamFromPool(false, ordinal);
        caliper::ShowOptions plain;
        plain.rate_hz = 0;
        auto rgb = torch::zeros({4, 4, 3}, torch::TensorOptions().device(torch::kCUDA, ordinal).dtype(torch::kUInt8));
        REQUIRE(session.show(caliper::from_torch(rgb), "image", plain));
        auto trace = std::make_shared<Observation>();
        std::atomic<int> shown{-1};
        Joined late;
        {
            WriterGate block(writer.stream());
            late.thread = std::thread([&] {
                c10::StreamGuard current(writer.unwrap());
                shown = session.show(observe(rgb, trace), "image", plain) ? 1 : 0;
            });
            while (trace->host_reads.load() == 0) std::this_thread::yield();
            REQUIRE(trace->host_reads.load() == 1);
            session.remove("image");
        }
        late.thread.join();
        CHECK(shown.load() == 0);
        reader.expect("image", "missing");
    }

    // update_source() waits again. The local session closes and opens. Neither
    // the view nor the old data reaches the new session.
    BlockedInput input;
    input.call = std::thread([&] { session.update_source("grid", "a", input.view(ordinal)); });
    input.reached.wait();
    session.close_local();
    session.open_local(local);
    Reader reader;
    reader.start(session, ordinal);
    input.finish();
    reader.expect("grid", "missing");
    // A new call writes the slot of the offered source in the new session.
    auto fresh = std::make_shared<Observation>();
    const auto device = torch::TensorOptions().device(torch::kCUDA, ordinal).dtype(torch::kFloat);
    session.update_source("grid", "a", observe(torch::full({2, 2}, 9.f, device), fresh));
    reader.finish(reader.hold("grid", 1, *fresh, Floats(4, 9), {9, 9}));
}

TEST_CASE("a CUDA slot write that fails before its event never blocks close_local()") {
    const int ordinal = held_stream_device();
    if (ordinal < 0) return;
    Run session;
    caliper::LocalOptions local;
    local.data_dir = CALIPER_CPP_TEST_SCRATCH_DIR;
    session.open_local(local);
    Reader reader;
    reader.start(session, ordinal);
    const auto device = torch::TensorOptions().device(torch::kCUDA, ordinal).dtype(torch::kFloat);
    const auto writer = c10::cuda::getStreamFromPool(false, ordinal);
    caliper::ShowOptions plain;
    plain.rate_hz = 0;
    auto x = torch::full({2, 2}, 1.f, device);
    // The writer stream reads the tensor only after the fill completes.
    c10::cuda::getCurrentCUDAStream(ordinal).synchronize();
    auto warm = std::make_shared<Observation>();
    {
        c10::StreamGuard current(writer.unwrap());
        REQUIRE(session.show(observe(x, warm), "heat", plain));
    }
    reader.finish(reader.hold("heat", 1, *warm, Floats(4, 1), {1, 1}));

    auto failing = caliper::from_torch(x);
    auto* stage = failing.to_cpu.target<caliper::detail::StreamStage>();
    REQUIRE(stage);
    auto scratch = torch::zeros({2, 2}, device);
    stage->begin = [&](const caliper::TensorView&, const caliper::TensorView*) {
        return std::make_unique<FailedLaunch>(writer, scratch);
    };
    std::promise<bool> thrown;
    std::promise<void> closed;
    auto threw = thrown.get_future();
    auto returned = closed.get_future();
    Joined shower, closer;
    {
        WriterGate block(writer.stream());
        shower.thread = std::thread([&] {
            c10::StreamGuard current(writer.unwrap());
            try {
                session.show(failing, "heat", plain);
                thrown.set_value(false);
            } catch (const std::runtime_error&) {
                thrown.set_value(true);
            }
        });
        // The failed call returns to its caller while the stream is held.
        threw.wait();
        CHECK(reader.line("heat") == "pending");
        closer.thread = std::thread([&] {
            session.close_local();
            closed.set_value();
        });
        returned.wait();
    }
    CHECK(threw.get());
}

TEST_CASE("A failed CUDA completion leaves the slot unpublished and reusable") {
    if (!torch::cuda::is_available() || caliper_test::force_no_gpu() ||
        !caliper::detail::CaptureCheck<c10::Stream>::available)
        CALIPER_SKIP_NO_GPU("CUDA LibTorch with stream capture queries is unavailable");
    int ordinal = -1;
    REQUIRE(cudaGetDevice(&ordinal) == cudaSuccess);
    if (!caliper_host::cudadrv::query_device(ordinal).ats_access)
        CALIPER_SKIP_NO_GPU("the selected device lacks pageable access through host page tables");

    Run session;
    caliper::LocalOptions local;
    local.data_dir = CALIPER_CPP_TEST_SCRATCH_DIR;
    session.open_local(local);
    Reader reader;
    reader.start(session, ordinal);
    const auto device = torch::TensorOptions().device(torch::kCUDA, ordinal).dtype(torch::kFloat);
    caliper::ShowOptions plain;
    plain.rate_hz = 0;

    const auto failed = std::make_shared<Observation>();
    auto input = observe(torch::full({2, 2}, 1.f, device), failed);
    auto* stage = input.to_cpu.target<caliper::detail::StreamStage>();
    REQUIRE(stage);
    auto retired = std::make_shared<std::promise<void>>();
    auto done = retired->get_future();
    stage->begin = [begin = stage->begin, retired](const auto& source, const auto* aux) {
        return std::make_unique<FailedCompletion>(begin(source, aux), retired);
    };
    REQUIRE(session.show(input, "heat", plain));
    // The worker releases the writer after it processes the query result.
    done.wait();
    reader.expect("heat", "pending");

    const auto next = std::make_shared<Observation>();
    REQUIRE(session.show(observe(torch::full({2, 2}, 2.f, device), next), "heat", plain));
    const auto frame = reader.hold("heat", 1, *next, Floats(4, 2), {2, 2});
    CHECK(failed->addresses[0] == next->addresses[0]);
    reader.finish(frame);
}

TEST_CASE("the network pump defers an incomplete CUDA observation and close() does not wait for the stream") {
    const int ordinal = held_stream_device();
    if (ordinal < 0) return;
    Run session;
    caliper::LocalOptions local;
    local.data_dir = CALIPER_CPP_TEST_SCRATCH_DIR;
    session.open_local(local);
    session.serve();
    const auto device = torch::TensorOptions().device(torch::kCUDA, ordinal).dtype(torch::kFloat);
    const auto writer = c10::cuda::getStreamFromPool(false, ordinal);
    caliper::ShowOptions plain;
    plain.rate_hz = 0;
    c10::StreamGuard current(writer.unwrap());
    // CUDA loads a kernel at its first launch, and a load can wait for a held
    // stream. The call before the hold thus launches the kernels of the held
    // calls. It also warms the allocator of the writer stream.
    auto show_full = [&](float value, const char* view) {
        return session.show(caliper::from_torch(torch::full({2, 2}, value, device)), view, plain);
    };
    REQUIRE(show_full(1, "warm"));
    writer.synchronize();
    session.remove("warm");
    REQUIRE(session.show(caliper::from_torch(torch::full({2, 2}, 5.f)), "host", plain));

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(session.stream_url()));
    std::promise<void> closed;
    auto returned = closed.get_future();
    Joined closer;
    {
        // The stream is held before the first call of the view.
        WriterGate block(writer.stream());
        REQUIRE(show_full(3, "heat"));
        subscribe(viewer, 1, "heat");
        // The late subscriber waits for the device. The pump still handles the next control.
        subscribe(viewer, 2, "host");
        CHECK(received(viewer, 2, 5));
    }
    CHECK(received(viewer, 1, 3));
    {
        WriterGate block(writer.stream());
        REQUIRE(show_full(4, "late"));
        subscribe(viewer, 3, "late");
        closer.thread = std::thread([&] {
            session.close();
            closed.set_value();
        });
        returned.wait();
    }
    viewer.close();
}

TEST_CASE("a graph capture of the script stays whole while the worker and the pump ask for a held write") {
    const int ordinal = held_stream_device();
    if (ordinal < 0) return;
    Run session;
    caliper::LocalOptions local;
    local.data_dir = CALIPER_CPP_TEST_SCRATCH_DIR;
    session.open_local(local);
    session.serve();
    const auto device = torch::TensorOptions().device(torch::kCUDA, ordinal).dtype(torch::kFloat);
    const auto writer = c10::cuda::getStreamFromPool(false, ordinal);
    caliper::ShowOptions plain;
    plain.rate_hz = 0;
    c10::StreamGuard current(writer.unwrap());
    // The kernels load before the hold, as in the case above.
    REQUIRE(session.show(caliper::from_torch(torch::full({2, 2}, 1.f, device)), "warm", plain));
    auto input = caliper::from_torch(torch::full({2, 2}, 3.f, device));
    const auto captured = torch::zeros({4}, device);
    writer.synchronize();
    session.remove("warm");

    const auto worker = std::make_shared<Question>(), pump = std::make_shared<Question>();
    auto* stage = input.to_cpu.target<caliper::detail::StreamStage>();
    REQUIRE(stage);
    stage->begin = [begin = stage->begin, worker, pump](const auto& source, const auto* aux) {
        return std::make_unique<AskedWrite>(begin(source, aux), worker, pump);
    };
    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(session.stream_url()));
    cudaStream_t model = nullptr;
    REQUIRE(cudaStreamCreateWithFlags(&model, cudaStreamNonBlocking) == cudaSuccess);
    cudaGraph_t graph = nullptr;
    cudaError_t result = cudaErrorUnknown;
    {
        WriterGate block(writer.stream());
        REQUIRE(session.show(input, "heat", plain));
        subscribe(viewer, 1, "heat");
        // The mode global refuses unsafe calls of each other thread.
        REQUIRE(cudaStreamBeginCapture(model, cudaStreamCaptureModeGlobal) == cudaSuccess);
        CHECK(cudaMemsetAsync(captured.data_ptr(), 0, captured.nbytes(), model) == cudaSuccess);
        for (const auto& question : {worker, pump}) question->watch = true;
        for (const auto& question : {worker, pump}) question->asked.get_future().wait();
        result = cudaStreamEndCapture(model, &graph);
    }
    if (graph) cudaGraphDestroy(graph);
    cudaStreamDestroy(model);
    // After an unknown answer, the pump sends no snapshot. The case thus ends here.
    REQUIRE(result == cudaSuccess);
    CHECK(graph != nullptr);
    CHECK(received(viewer, 1, 3));
    viewer.close();
}
