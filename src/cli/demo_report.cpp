// The demo report formats catalog status as a table or JSON.
#include "cli/demo_report.h"

#include "cli/demo_requirements.h"
#include "protocol/net/json.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ostream>

namespace caliper_host {
namespace {

std::string pad_right(const std::string& s, size_t width) {
    return s + std::string(width > s.size() ? width - s.size() : 0, ' ');
}

caliper_net::Json demo_status_to_json(const DemoStatus& st) {
    using caliper_net::Json;
    Json item = Json::object();
    item.set("id", st.spec.id);
    item.set("example_id", st.spec.example_id);
    item.set("title", st.spec.title);
    item.set("kind", st.spec.kind);
    item.set("status", demo_status_word(st.status));
    item.set("summary", st.spec.summary);
    item.set("bundled_path", st.spec.bundled_path);
    item.set("repository", st.spec.repository);
    item.set("pinned_commit", st.spec.commit);
    item.set("installed_commit", st.installed_commit);
    item.set("caliper_min", st.spec.caliper_min);
    item.set("python_version", st.spec.python_version);
    item.set("license", st.spec.license);
    Json lics = Json::array();
    for (const std::string& lic : st.combined_licenses) lics.push(lic);
    item.set("licenses", std::move(lics));
    item.set("download_bytes", st.total_download_bytes);
    item.set("size_estimate", st.any_size_estimate);
    item.set("size", format_demo_size(st.total_download_bytes, st.any_size_estimate));
    Json feats = Json::array();
    for (const std::string& f : st.spec.python_features) feats.push(f);
    item.set("python_features", std::move(feats));
    item.set("features_installed", st.features_installed);
    item.set("demo_dir", st.demo_dir);
    item.set("models_downloaded", st.models_downloaded);
    Json dls = Json::array();
    for (const DemoDownloadSpec& dl : st.spec.downloads) {
        Json dj = Json::object();
        dj.set("id", dl.id);
        dj.set("title", dl.title);
        dj.set("kind", dl.kind);
        dj.set("source_repo", dl.source_repo);
        dj.set("approximate_bytes", dl.approximate_bytes);
        dj.set("estimate", dl.estimate);
        dj.set("size_source", dl.size_source);
        dj.set("license", dl.license);
        dj.set("gated", dl.gated);
        dls.push(std::move(dj));
    }
    item.set("downloads", std::move(dls));
    return item;
}

}  // namespace

std::string format_demo_size(std::uint64_t bytes, bool estimate) {
    if (bytes == 0) return "0 B";
    const std::string prefix = estimate ? "~" : "";
    if (bytes < 1000ULL) {
        return prefix + std::to_string(bytes) + " B";
    }
    static const char* const kUnits[] = {"KB", "MB", "GB", "TB"};
    double value = static_cast<double>(bytes) / 1000.0;
    size_t unit = 0;
    while (unit + 1 < 4 && value >= 999.95) {
        value /= 1000.0;
        ++unit;
    }
    char buf[64];
    if (value >= 99.95) {
        const long long rounded = static_cast<long long>(std::llround(value));
        std::snprintf(buf, sizeof(buf), "%lld %s", rounded, kUnits[unit]);
    } else {
        const long long tenths = static_cast<long long>(std::llround(value * 10.0));
        if (tenths % 10 == 0) {
            std::snprintf(buf, sizeof(buf), "%lld %s", tenths / 10, kUnits[unit]);
        } else {
            std::snprintf(buf, sizeof(buf), "%lld.%lld %s", tenths / 10, tenths % 10, kUnits[unit]);
        }
    }
    return prefix + std::string(buf);
}

int write_demo_report(const DemoCatalogState& state, bool json, std::ostream& out) {
    if (json) {
        using caliper_net::Json;
        Json j = Json::object();
        j.set("demos_dir", state.demos_dir);
        Json arr = Json::array();
        for (const DemoStatus& st : state.demos) {
            arr.push(demo_status_to_json(st));
        }
        j.set("demos", std::move(arr));
        out << j.dump() << "\n";
        return 0;
    }
    if (state.demos.empty()) {
        out << "no demos available\n";
        return 0;
    }

    struct Row {
        std::string id;
        std::string kind;
        std::string status;
        std::string size;
        std::string license;
        std::string title;
    };
    std::vector<Row> rows;
    rows.reserve(state.demos.size());
    size_t w_id = std::strlen("id");
    size_t w_kind = std::strlen("kind");
    size_t w_status = std::strlen("status");
    size_t w_size = std::strlen("size");
    size_t w_lic = std::strlen("license");
    for (const DemoStatus& st : state.demos) {
        Row r;
        r.id = st.spec.id;
        r.kind = st.spec.kind;
        r.status = demo_status_word(st.status);
        r.size = format_demo_size(st.total_download_bytes, st.any_size_estimate);
        r.license = st.combined_licenses.empty() ? "-" : join_demo_strings(st.combined_licenses, ", ");
        r.title = st.spec.title;
        w_id = std::max(w_id, r.id.size());
        w_kind = std::max(w_kind, r.kind.size());
        w_status = std::max(w_status, r.status.size());
        w_size = std::max(w_size, r.size.size());
        w_lic = std::max(w_lic, r.license.size());
        rows.push_back(std::move(r));
    }

    out << pad_right("id", w_id) << "  "
        << pad_right("kind", w_kind) << "  "
        << pad_right("status", w_status) << "  "
        << pad_right("size", w_size) << "  "
        << pad_right("license", w_lic) << "  "
        << "title\n";
    for (const Row& r : rows) {
        out << pad_right(r.id, w_id) << "  "
            << pad_right(r.kind, w_kind) << "  "
            << pad_right(r.status, w_status) << "  "
            << pad_right(r.size, w_size) << "  "
            << pad_right(r.license, w_lic) << "  "
            << r.title << "\n";
    }
    return 0;
}

}  // namespace caliper_host
