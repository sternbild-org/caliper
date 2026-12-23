// The host supplies the CUDA grid and one thread per invocation. Each view has
// its exact size and ends before memory that has no access. A mapping or I/O
// failure ends the process, and the caller checks its status and its report.
#include <barrier>
#include <bit>
#include <cstdlib>
#include <fstream>
#include <sys/mman.h>
#include <thread>
#include <type_traits>
#include <unistd.h>
#include <vector>

#include "prelude.h"

thread_local u32 index_in_group;
thread_local V<u32, 3> group;
V<u32, 3> grid;
std::barrier<>* barrier;
void sync_group() { barrier->arrive_and_wait(); }
u32 local_index() { return index_in_group; }
V<u32, 3> block_id() { return group; }
V<u32, 3> grid_size() { return grid; }

// A kernel cannot store to an input, make an output of it or read its address.
template <class B> concept Stores = requires(B b, Place p) { b.store(p, 0u); };
template <class B> concept Atomic = requires(B b, Place p) { b.atomic(p, Op::Add, 0u); };
template <class B> concept Opens = requires(B b) { b.address; };
static_assert(Stores<Output> && Atomic<Output> && !Opens<Output>);
static_assert(!Stores<Input> && !Atomic<Input> && !Opens<Input>);
static_assert(!std::is_constructible_v<Output, Input>);

struct Binding {
    char* data;
    u64 bytes;
};

template <class... Args, size_t... I>
void invoke(void (*fn)(Args...), const std::vector<Binding>& views, std::index_sequence<I...>) {
    if (views.size() != sizeof...(Args)) std::abort();
    fn(std::bit_cast<Args>(views[I])...);
}

template <class... Args>
void launch(void (*fn)(Args...), const std::vector<Binding>& views) {
    invoke(fn, views, std::index_sequence_for<Args...>{});
}

#include "entries.h"
} // namespace caliper_kernel

int main(int argc, char** argv) {
    using namespace caliper_kernel;
    if (argc < 6) return 1;
    // Each u32 index times a stride of at most 64 bytes ends in this range.
    // Thus a wrong access cannot reach another view without a report.
    const size_t closed = size_t(1) << 38;
    const size_t page = sysconf(_SC_PAGESIZE);
    const auto entry = std::stoi(argv[1]);
    const auto threads = std::stoul(argv[2]);
    for (int i = 0; i < 3; ++i) grid.c[i] = std::stoul(argv[i + 3]);
    std::vector<Binding> views;
    for (int i = 6; i < argc; ++i) {
        std::ifstream file(argv[i], std::ios::binary | std::ios::ate);
        if (!file || file.tellg() <= 0) return 1;
        const auto bytes = static_cast<u64>(file.tellg());
        const auto len = (bytes + page - 1) / page * page;
        void* base = mmap(nullptr, len + closed, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (base == MAP_FAILED || mprotect(base, len, PROT_READ | PROT_WRITE)) return 1;
        views.push_back({static_cast<char*>(base) + len - bytes, bytes});
        if (!file.seekg(0).read(views.back().data, bytes)) return 1;
    }
    std::barrier done(threads);
    barrier = &done;
    std::vector<std::thread> workers;
    for (u32 i = 0; i < threads; ++i) {
        workers.emplace_back([&, i] {
            index_in_group = i;
            for (group.c[2] = 0; group.c[2] < grid.c[2]; ++group.c[2])
                for (group.c[1] = 0; group.c[1] < grid.c[1]; ++group.c[1])
                    for (group.c[0] = 0; group.c[0] < grid.c[0]; ++group.c[0]) {
                        run(entry, views);
                        sync_group(); // Reuse shared variables only after the last reader.
                    }
        });
    }
    for (auto& worker : workers) worker.join();
    for (int i = 6; i < argc; ++i) {
        const auto view = views[i - 6];
        std::ofstream file(argv[i], std::ios::binary);
        file.write(view.data, view.bytes);
        file.close();
        if (!file) return 1;
    }
}
