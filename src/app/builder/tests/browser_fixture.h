#pragma once
#include "app/api/app_api.h"
#include "blueprint_test_workspace.h"
#include "protocol/env_gen.h"
#include "support/scoped_env.h"

#include <doctest/doctest.h>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace blueprint_test {

// The value of `key` in a URL's query, "" when it has none.
inline std::string query_value(const std::string& url, const std::string& key) {
    const size_t q = url.find('?');
    if (q == std::string::npos) return {};
    std::string rest = url.substr(q + 1);
    while (!rest.empty()) {
        const size_t amp = rest.find('&');
        const std::string part = rest.substr(0, amp);
        if (part.rfind(key + "=", 0) == 0) return part.substr(key.size() + 1);
        if (amp == std::string::npos) break;
        rest = rest.substr(amp + 1);
    }
    return {};
}

// A folder of WebAssembly views with a stand-in for the loader. Open in browser needs the loader, and a test build can
// have none.
inline std::string views_dir(const std::string& root) {
    std::filesystem::create_directories(root + "/views");
    std::ofstream(root + "/views/" + std::string(caliper_api::kBlueprintAssets[0])).close();
    return root + "/views";
}
// The same folder for an API that runs in the test process.
struct ViewsEnv : caliper_test::ScopedEnv {
    explicit ViewsEnv(const std::string& root) : ScopedEnv(caliper_env::kWebDir, views_dir(root).c_str()) {}
};

// Caliper API as the app runs it, on a free port, with `folder` as its app-data folder. Gives the output of the start.
inline std::string start_api_in(caliper_host::AppApi& api, const std::string& folder) {
    caliper_host::CommandLine cl;
    cl.api_port = 0;
    std::ostringstream out;
    std::string err;
    REQUIRE_MESSAGE(api.start(cl, "this test draws no frame", folder, caliper_host::AppApi::StartedBy::app, out, &err), err);
    return out.str();
}
inline void start_api(caliper_host::AppApi& api, const std::string& name) { start_api_in(api, fresh_dir(name)); }

inline std::vector<std::string> g_opened;   // the links that the test's opener was handed
inline bool record_link(const caliper_host::BrowserLink& link, std::string*) {
    g_opened.push_back(link.url());
    return true;
}

}  // namespace blueprint_test
