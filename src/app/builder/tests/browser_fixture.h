#pragma once
#include "app/api/app_api.h"
#include "blueprint_test_workspace.h"

#include <doctest/doctest.h>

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
