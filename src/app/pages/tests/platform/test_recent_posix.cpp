// Checks that updates to recent projects report a busy lock and succeed after its release.
#include "app/pages/tests/recent_support.h"
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
TEST_CASE("recent projects: a nonblocking update reports an occupied lock") {
    TempDir t("busy");
    const int fd = ::open(t.path.c_str(), O_RDONLY);
    REQUIRE(fd >= 0);
    REQUIRE(::flock(fd, LOCK_EX) == 0);
    RecentProjects list(t.str("recent-projects.json"));
    bool busy = false;
    CHECK_FALSE(list.add(t.str("alpha"), 1, nullptr, &busy));
    CHECK(busy);
    ::flock(fd, LOCK_UN);
    ::close(fd);
    REQUIRE(list.add(t.str("alpha"), 1, nullptr, &busy));
    CHECK_FALSE(busy);
}
