#include "app/builder/tests/browser_fixture.h"
#include "app/platform/open_url.h"
#include <doctest/doctest.h>
#include <algorithm>
#include <libproc.h>
#include <string>
#include <sys/sysctl.h>
#include <unistd.h>
#include <vector>

using namespace blueprint_test;

// The command lines of every process whose arguments this user can read
// (KERN_PROCARGS2), read without starting a process.
static std::string all_command_lines() {
    std::vector<pid_t> pids(4096);
    const int bytes = proc_listallpids(pids.data(), (int)(pids.size() * sizeof(pid_t)));
    const int n = bytes > 0 ? std::min<int>(bytes, (int)pids.size()) : 0;
    int argmax = 0;
    size_t len = sizeof argmax;
    int max_mib[2] = {CTL_KERN, KERN_ARGMAX};
    if (sysctl(max_mib, 2, &argmax, &len, nullptr, 0) != 0 || argmax <= 0) argmax = 1 << 20;
    std::string all, buf((size_t)argmax, '\0');
    for (int i = 0; i < n; ++i) {
        int mib[3] = {CTL_KERN, KERN_PROCARGS2, pids[i]};
        size_t size = buf.size();
        if (pids[i] > 0 && sysctl(mib, 3, buf.data(), &size, nullptr, 0) == 0) all.append(buf.data(), size).push_back('\n');
    }
    return all;
}

// The link of Open in browser carries a launch code, which a command line
// would show to every local user (ps): it goes to the browser in this process,
// and no process holds it on its command line. The system's opener would open
// the person's browser, thus the test hands the link to its own.
TEST_CASE("builder app: Open in browser's link reaches the browser with no process holding it on a command line") {
    const ViewsEnv views(fresh_dir("builder-app-link-process-views"));
    caliper_host::AppApi api;
    start_api(api, "builder-app-link-process");
    std::string why;
    const auto link = api.browser_link("training-run", &why);
    REQUIRE_MESSAGE(link.has_value(), why);
    const std::string code = query_value(link->url(), "token");
    REQUIRE_FALSE(code.empty());
    REQUIRE(all_command_lines().find(code) == std::string::npos);
    g_opened.clear();
    caliper_host::set_url_opener(record_link);
    std::vector<pid_t> children(256);
    const int before = proc_listchildpids(getpid(), children.data(), (int)(children.size() * sizeof(pid_t)));
    const bool opened = caliper_host::open_in_default_browser(*link, &why);
    const int after = proc_listchildpids(getpid(), children.data(), (int)(children.size() * sizeof(pid_t)));
    const std::string lines = all_command_lines();
    caliper_host::set_url_opener(nullptr);
    CHECK(opened);
    CHECK(g_opened == std::vector<std::string>{link->url()});
    CHECK(after == before);
    CHECK(lines.find(code) == std::string::npos);
}
