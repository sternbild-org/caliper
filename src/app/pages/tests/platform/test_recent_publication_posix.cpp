// A failed flush must leave only the previous list on disk.
#include "app/pages/tests/recent_support.h"
#include "support/platform/test_proc_posix.h"

TEST_CASE("recent projects: a late write failure leaves the old list alone") {
    TempDir dir("write-failure");
    const auto file = dir.str("history.json");
    RecentProjects projects(file);
    REQUIRE(projects.add(dir.str("old"), 1));
    const auto old = read_file(file);
    std::string why;
    bool saved;
    {
        // The next list has one more project. The old size lets a prefix reach disk.
        const caliper_test::FileSizeLimit limit(old.size());
        saved = projects.add(dir.str("new"), 2, &why);
    }
    CHECK_FALSE(saved);
    CHECK(why == "cannot write history.json");
    CHECK(read_file(file) == old);
    for (const auto& entry : fs::directory_iterator(dir.path)) CHECK(entry.path() == file);
}
