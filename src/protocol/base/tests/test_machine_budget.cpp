// Machine budgets. Each test restores its environment.
#include <doctest/doctest.h>

#include "protocol/base/machine_budget.h"
#include "support/scoped_env.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>

using namespace caliper_host;
using caliper_test::ScopedEnv;

namespace {

constexpr uint64_t kKiB = 1ull << 10;
constexpr uint64_t kMiB = 1ull << 20;
constexpr uint64_t kGiB = 1ull << 30;
constexpr uint64_t kTiB = 1ull << 40;

}  // namespace

TEST_CASE("machine_budget: parse_byte_size parses valid sizes and rejects invalid ones") {
    uint64_t out = 0;

    CHECK(parse_byte_size("1", &out));
    CHECK(out == 1);
    CHECK(parse_byte_size("4096", &out));
    CHECK(out == 4096);
    CHECK(parse_byte_size("  1048576  ", &out));
    CHECK(out == 1048576);
    CHECK(parse_byte_size("512B", &out));
    CHECK(out == 512);
    CHECK(parse_byte_size("512 b", &out));
    CHECK(out == 512);

    // Decimal units (powers of 10^3).
    CHECK(parse_byte_size("2KB", &out));
    CHECK(out == 2000ull);
    CHECK(parse_byte_size("3 mb", &out));
    CHECK(out == 3000000ull);
    CHECK(parse_byte_size("4GB", &out));
    CHECK(out == 4000000000ull);
    CHECK(parse_byte_size("1 TB", &out));
    CHECK(out == 1000000000000ull);

    // Binary units (powers of 2^10), case-insensitive.
    CHECK(parse_byte_size("8KiB", &out));
    CHECK(out == 8 * kKiB);
    CHECK(parse_byte_size("256 mib", &out));
    CHECK(out == 256 * kMiB);
    CHECK(parse_byte_size("2GiB", &out));
    CHECK(out == 2 * kGiB);
    CHECK(parse_byte_size("1 tib", &out));
    CHECK(out == kTiB);

    // Reject null, empty, zero, negative, decimals, unknown units, trailing junk, overflow.
    const char* bad[] = {
        nullptr,
        "",
        "   ",
        "0",
        "0B",
        "0GiB",
        "-1",
        "-64MiB",
        "+64MiB",
        "1.5GiB",
        "64M",
        "64G",
        "1PB",
        "GiB",
        "10GiB extra",
        "10 GiB!",
        "999999999999999999999999999",
        "18446744073709551615KiB",
        "20000000TiB",
    };
    for (const char* s : bad) {
        CAPTURE(s ? s : "<null>");
        out = 12345;
        CHECK_FALSE(parse_byte_size(s, &out));
        CHECK(out == 12345);
    }
}

TEST_CASE("machine_budget: derive_ram_share and resolve_ram_budget scale monotonically with no ceiling") {
    struct RuleRow {
        const char* name;
        BudgetShareRule rule;
        const char* override_str;
        uint64_t override_bytes;
    };
    const RuleRow rows[] = {
        {"history", kHistoryBudgetRule, "2GiB", 2 * kGiB},
        {"ws_queue", kWsQueueBudgetRule, "1GiB", 1 * kGiB},
        {"hub_queue", kHubQueueBudgetRule, "512MiB", 512 * kMiB},
        {"hub_retained", kHubRetainedBudgetRule, "4GiB", 4 * kGiB},
        {"acp_queue", kAcpQueueBudgetRule, "128MiB", 128 * kMiB},
        {"control_queue", kControlQueueBudgetRule, "32MiB", 32 * kMiB},
    };

    for (const RuleRow& r : rows) {
        CAPTURE(r.name);
        ScopedEnv clear_env(r.rule.env_var, nullptr);

        // BudgetShareRule supplies the minimum when RAM is unknown or its share falls below the floor.
        CHECK(derive_ram_share(r.rule, 0) == r.rule.floor_bytes);
        CHECK(resolve_ram_budget(r.rule, 0) == r.rule.floor_bytes);
        CHECK(derive_ram_share(r.rule, 1) == r.rule.floor_bytes);

        // Large machines (64 GiB, 256 GiB, 1 TiB) -> scales strictly monotonically, no artificial ceiling.
        const uint64_t b64 = derive_ram_share(r.rule, 64 * kGiB);
        const uint64_t b256 = derive_ram_share(r.rule, 256 * kGiB);
        const uint64_t b1024 = derive_ram_share(r.rule, 1 * kTiB);
        CHECK(b64 == std::max(r.rule.floor_bytes, static_cast<uint64_t>(static_cast<double>(64 * kGiB) * r.rule.share)));
        CHECK(b256 == static_cast<uint64_t>(static_cast<double>(256 * kGiB) * r.rule.share));
        CHECK(b1024 == static_cast<uint64_t>(static_cast<double>(1 * kTiB) * r.rule.share));
        CHECK(b256 > b64);
        CHECK(b1024 > b256);

        // Environment override wins.
        {
            ScopedEnv set_env(r.rule.env_var, r.override_str);
            CHECK(resolve_ram_budget(r.rule, 64 * kGiB) == r.override_bytes);
        }
        // Invalid environment value falls back to computed default.
        {
            ScopedEnv bad_env(r.rule.env_var, "not-a-byte-size");
            CHECK(resolve_ram_budget(r.rule, 256 * kGiB) == b256);
        }
    }
}

TEST_CASE("machine_budget: CALIPER_MACHINE_RAM_BYTES and CALIPER_GPU_MEMORY_BYTES overrides") {
    {
        ScopedEnv ram("CALIPER_MACHINE_RAM_BYTES", "128GiB");
        ScopedEnv gpu("CALIPER_GPU_MEMORY_BYTES", "24GiB");
        CHECK(physical_ram_bytes() == 128 * kGiB);
        const MachineMemory m = machine_memory();
        REQUIRE(m.ram_bytes == 128 * kGiB);
        CHECK(m.device_bytes == 24 * kGiB);  // supplied by the GPU override above
        const MachineBudget b = MachineBudget::for_memory(m);
        CHECK(b.history_bytes == resolve_ram_budget(kHistoryBudgetRule, *m.ram_bytes));
        CHECK(b.hub_retained_bytes == resolve_ram_budget(kHubRetainedBudgetRule, *m.ram_bytes));
    }
    {
        ScopedEnv bad_ram("CALIPER_MACHINE_RAM_BYTES", "zero");
        // An invalid override must give the same result as the native probe.
        CHECK(physical_ram_bytes() == machine_budget_detail::system_ram().value_or(0));
    }
}

TEST_CASE("machine_budget: Linux memory values keep zero apart from no limit") {
    CHECK_FALSE(parse_linux_memory_value("max\n").has_value());
    CHECK_FALSE(parse_linux_memory_value("  max \r\n").has_value());
    CHECK(parse_linux_memory_value("8589934592\n") == 8589934592ull);
    CHECK(parse_linux_memory_value("  1073741824 \r\n") == 1073741824ull);
    CHECK(parse_linux_memory_value("0\n") == 0ull);
    CHECK(parse_linux_memory_value("18446744073709551615") == UINT64_MAX);
    CHECK_FALSE(parse_linux_memory_value("18446744073709551616").has_value());
    CHECK(machine_budget_detail::parse_cgroup_v2_path("0:cpu:/wrong\n0::/job\n") == "/job");
    CHECK_FALSE(parse_linux_memory_value("").has_value());
    CHECK_FALSE(parse_linux_memory_value("-4096\n").has_value());
    CHECK_FALSE(parse_linux_memory_value("invalid\n").has_value());
    CHECK_FALSE(parse_linux_memory_value("99999999999999999999999999999\n").has_value());
}

TEST_CASE("machine_budget: a shared CUDA pool has one limit from the RAM capacity") {
    using machine_budget_detail::linux_available_memory_bytes;
    using machine_budget_detail::linux_ram_capacity;
    ScopedEnv no_override("CALIPER_INTERP_MEMORY_BUDGET", nullptr);
    std::map<std::string, std::string> files{
        {"/proc/self/cgroup", "0::/job/leaf\n"},
        {"/proc/meminfo", "MemTotal: 67108864 kB\nMemAvailable: 33554432 kB\n"},
        {"/sys/fs/cgroup/job/leaf/memory.max", "max\n"},
        {"/sys/fs/cgroup/job/memory.max", "8589934592\n"},
        {"/sys/fs/cgroup/job/memory.current", "2147483648\n"},
        {"/sys/fs/cgroup/memory.max", "max\n"},
    };
    const auto read = [&](const std::string& path) {
        const auto it = files.find(path);
        return it == files.end() ? std::string() : it->second;
    };

    // Host RAM above an 8 GiB cgroup cap, with 24 GiB of CUDA capacity.
    MachineMemory mem;
    mem.ram_bytes = linux_ram_capacity(64 * kGiB, read);
    mem.device_bytes = 24 * kGiB;
    REQUIRE(mem.ram_bytes == 8 * kGiB);

    // Separate device memory: the RAM rules alone, and no combined limit.
    const MachineBudget separate = MachineBudget::for_memory(mem);
    CHECK_FALSE(separate.shared_limit_bytes.has_value());
    CHECK_FALSE(separate.shared_headroom_bytes(1 * kGiB, 1 * kGiB, read).has_value());

    mem.shared_physical_memory = true;
    const MachineBudget shared = MachineBudget::for_memory(mem);
    REQUIRE(shared.shared_limit_bytes.has_value());
    const uint64_t limit = *shared.shared_limit_bytes;
    CHECK(limit == derive_ram_share({kSharedPoolBudgetRule.share, 0, nullptr}, 8 * kGiB));
    CHECK(limit < 8 * kGiB);
    CHECK(shared.history_bytes == separate.history_bytes);

    // RSS and CUDA reservations both count against the one limit.
    CHECK(shared.shared_headroom_bytes(1 * kGiB, 2 * kGiB, read) == limit - 3 * kGiB);
    CHECK(shared.shared_headroom_bytes(limit, 0, read) == 0ull);
    CHECK(shared.shared_headroom_bytes(1 * kGiB, limit, read) == 0ull);
    // The room that the cgroup has left is smaller than the limit allows.
    files["/sys/fs/cgroup/job/memory.current"] = std::to_string(8 * kGiB - 512 * kMiB) + "\n";
    CHECK(linux_available_memory_bytes(read) == 512 * kMiB);
    CHECK(shared.shared_headroom_bytes(1 * kGiB, 0, read) == 512 * kMiB);
    // MemAvailable can be the smaller reading.
    files["/sys/fs/cgroup/job/memory.current"] = "0\n";
    files["/proc/meminfo"] = "MemAvailable: 20 kB\n";
    CHECK(shared.shared_headroom_bytes(0, 0, read) == 20ull * 1024);

    // A cgroup limit of zero is a capacity of zero, not an absent limit.
    files["/sys/fs/cgroup/job/leaf/memory.max"] = "0\n";
    files["/sys/fs/cgroup/job/leaf/memory.current"] = "0\n";
    CHECK(linux_available_memory_bytes(read) == 0ull);
    mem.ram_bytes = linux_ram_capacity(64 * kGiB, read);
    REQUIRE(mem.ram_bytes == 0ull);
    const MachineBudget none = MachineBudget::for_memory(mem);
    CHECK(none.shared_limit_bytes == 0ull);
    CHECK(none.shared_headroom_bytes(0, 0, read) == 0ull);

    // An unknown capacity gets the fallback of the rule.
    mem.ram_bytes.reset();
    CHECK(MachineBudget::for_memory(mem).shared_limit_bytes == kSharedPoolBudgetRule.floor_bytes);

    ScopedEnv override_env("CALIPER_INTERP_MEMORY_BUDGET", "3GiB");
    mem.ram_bytes = 8 * kGiB;
    CHECK(MachineBudget::for_memory(mem).shared_limit_bytes == 3 * kGiB);
}
