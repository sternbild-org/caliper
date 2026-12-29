// Compatibility decisions for a manifest and for copies in the search folders.
#include "runtime/instrument_host/negotiation.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "protocol/caliper_codes.gen.h"
#include "support/test_temp.h"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
using namespace caliper_host;

static InstrumentManifest base() {
    InstrumentManifest m;
    m.id = "a.b"; m.name = "A"; m.version = "1.0.0";
    m.abi_epoch = 4; m.min_host = "0.6.0";
    m.required_services = {"caliper.ui.v1"};
    return m;
}
static HostCaps host() {
    return HostCaps{4, "0.6.0", {"caliper.ui.v1", "caliper.log.v1"}};
}

TEST_CASE("negotiate: compatible instrument passes") {
    auto n = negotiate(base(), host());
    CHECK(n.ok);
    CHECK(n.reason.empty());
}

TEST_CASE("negotiate: epoch mismatch → friendly reason") {
    auto m = base(); m.abi_epoch = 3;   // an instrument built before epoch 4
    auto n = negotiate(m, host());
    CHECK_FALSE(n.ok);
    CHECK(n.reason ==
        "Built for ABI epoch 3; this host speaks 4 — check for an instrument update.");
}

TEST_CASE("negotiate: min_host newer than host → refuse") {
    auto m = base(); m.min_host = "9.9.9";
    auto n = negotiate(m, host());
    CHECK_FALSE(n.ok);
    CHECK(n.reason == "Requires host compatibility version 9.9.9 or newer; this Caliper App has 0.6.0.");
}

TEST_CASE("negotiate: missing required service → refuse, first missing named") {
    auto m = base();
    m.required_services = {"caliper.ui.v1", "caliper.jobs.v1", "caliper.metrics.v1"};
    auto n = negotiate(m, host());
    CHECK_FALSE(n.ok);
    CHECK(n.reason ==
        "Requires a capability this host doesn't have: caliper.jobs.v1.");
}

TEST_CASE("negotiate: empty min_host means no floor") {
    auto m = base(); m.min_host.clear();
    CHECK(negotiate(m, host()).ok);
}

TEST_CASE("semver_cmp is numeric, not lexical") {
    CHECK(semver_cmp("0.6.0",  "0.6.0")  == 0);
    CHECK(semver_cmp("0.6.0",  "0.10.0") <  0);   // lexical would say >
    CHECK(semver_cmp("1.0.0",  "0.9.9")  >  0);
    CHECK(semver_cmp("0.6.1",  "0.6.0")  >  0);
}

// The versioning checks (docs/development/compatibility-and-epochs.md) and their order:
// epoch, min_host, UI stack, libtorch, services, data schema.
static HostCaps torch_host() {
    HostCaps c = host();
    c.torch_version = "2.5.1";
    c.ui_stack_hash = "aaaaaaaaaaaaaaaaaaaaaaaa";
    return c;
}

TEST_CASE("negotiate: libtorch must match exactly") {
    auto m = base(); m.torch = "2.5.1";
    CHECK(negotiate(m, torch_host()).ok);
    m.torch = "2.4.0";
    auto n = negotiate(m, torch_host());
    CHECK_FALSE(n.ok);
    CHECK(n.reason == "Built against libtorch 2.4.0; this host provides 2.5.1.");
}

TEST_CASE("negotiate: a host without libtorch refuses a torch instrument") {
    auto m = base(); m.torch = "2.5.1";
    auto n = negotiate(m, host());
    CHECK_FALSE(n.ok);
    CHECK(n.reason == "Built against libtorch 2.5.1; this host provides no libtorch.");
    m.torch.clear();
    CHECK(negotiate(m, host()).ok);   // no key, no check
}

TEST_CASE("negotiate: UI-stack hash must match when both sides have one") {
    auto m = base();
    m.ui_stack = "aaaaaaaaaaaaaaaaaaaaaaaa";
    CHECK(negotiate(m, torch_host()).ok);
    m.ui_stack = "bbbbbbbbbbbbbbbbbbbbbbbb";
    auto n = negotiate(m, torch_host());
    CHECK_FALSE(n.ok);
    CHECK(n.reason == "Built against UI stack bbbbbbbbbbbb; this host uses "
                      "aaaaaaaaaaaa — rebuild the instrument against this host's SDK.");
    // An empty host hash disables the check; so does a manifest without one.
    CHECK(negotiate(m, host()).ok);
    m.ui_stack.clear();
    CHECK(negotiate(m, torch_host()).ok);
}

TEST_CASE("negotiate: data schema lower than the stored one is refused") {
    auto m = base(); m.data_schema = 2;
    CHECK(negotiate(m, host(), 0).ok);   // nothing recorded
    CHECK(negotiate(m, host(), 1).ok);   // the instrument migrates upward
    CHECK(negotiate(m, host(), 2).ok);
    auto n = negotiate(m, host(), 3);
    CHECK_FALSE(n.ok);
    CHECK(n.reason == "Stored data is schema 3; this instrument reads schema 2.");
    m.data_schema = 0;                   // no key, no check
    CHECK(negotiate(m, host(), 3).ok);
}

TEST_CASE("negotiate: check order is epoch, min_host, UI stack, torch, services, data") {
    auto m = base();
    m.abi_epoch = 1; m.min_host = "9.9.9"; m.ui_stack = "cccccccccccccccc";
    m.torch = "1.0.0"; m.required_services = {"caliper.nope.v1"}; m.data_schema = 1;
    const HostCaps c = torch_host();
    CHECK(negotiate(m, c, 5).reason.find("ABI epoch") != std::string::npos);
    m.abi_epoch = 4;
    CHECK(negotiate(m, c, 5).reason.find("Requires host") != std::string::npos);
    m.min_host.clear();
    CHECK(negotiate(m, c, 5).reason.find("UI stack") != std::string::npos);
    m.ui_stack.clear();
    CHECK(negotiate(m, c, 5).reason.find("libtorch") != std::string::npos);
    m.torch.clear();
    CHECK(negotiate(m, c, 5).reason.find("capability") != std::string::npos);
    m.required_services.clear();
    CHECK(negotiate(m, c, 5).reason.find("Stored data") != std::string::npos);
    m.data_schema = 5;
    CHECK(negotiate(m, c, 5).ok);
}

TEST_CASE("host_caps: advertises the epoch, the version and every served id") {
    const HostCaps c = host_caps();
    CHECK(c.abi_epoch == 4);
    CHECK(c.version == "0.6.0");
    CHECK(c.services.count("caliper.ui.v1") == 1);
    CHECK(c.services == host_service_ids());
    CHECK(c.torch_version == host_torch_version());
    CHECK(c.ui_stack_hash == host_ui_stack_hash());
}

TEST_CASE("negotiation accepts the current epoch and compares the largest host component") {
    const auto caps = host_caps();
    auto parsed = parse_manifest_text(
        "[instrument]\nid='a.b'\nname='A'\nversion='0.0.0'\n[compat]\nabi_epoch=" +
        std::to_string(caps.abi_epoch) + "\nmin_host='0.0.0'\n");
    REQUIRE(parsed.ok);
    CHECK(negotiate(parsed.manifest, caps).ok);
    // Without a check before conversion, this epoch aliases the current one.
    const auto alias = parse_manifest_text(
        "[instrument]\nid='a.b'\nname='A'\nversion='0.0.0'\n[compat]\nabi_epoch=" +
        std::to_string(uint64_t{UINT32_MAX} + 1 + caps.abi_epoch));
    CHECK_FALSE(alias.ok);
    CHECK(alias.code == caliper_codes::kInstrumentBadManifest);
    // The signed components of semver_cmp include INT32_MAX.
    CHECK(semver_cmp("1.0.02147483647", "1.0.2147483647") == 0);
    CHECK(semver_cmp("1.2147483646.0", "1.2147483647.0") < 0);
}

TEST_CASE("the loader chooses the newest representable copy and rejects a larger component") {
    namespace fs = std::filesystem;
    const auto root = caliper_test::unique_temp_path("manifest-versions");
    const auto caps = host_caps();
    InstrumentLoader loader(caps, (root / "data").string());
    // A scan checks that the binary exists but does not open it. The signed
    // patch component of semver_cmp ends at INT32_MAX.
    for (const char* version : {"1.0.2147483646", "1.0.2147483647", "1.0.2147483648"}) {
        const auto folder = root / version;
        fs::create_directories(folder);
        std::ofstream(folder / instrument_library_name("example")) << "fixture";
        std::ofstream(folder / "example.caliper.toml")
            << "[instrument]\nid='a.b'\nname='A'\nversion='" << version
            << "'\n[compat]\nabi_epoch=" << caps.abi_epoch << "\n";
        CHECK(loader.scan(folder.string()) == 1);
    }
    fs::remove_all(root);
    REQUIRE(loader.count() == 3);
    const int winner = loader.find("a.b");
    REQUIRE(winner >= 0);
    CHECK(loader.at(winner).manifest.version == "1.0.2147483647");
    CHECK(loader.at(winner).status == InstrumentStatus::Ready);
    for (int i = 0; i < loader.count(); ++i) {
        const auto& entry = loader.at(i);
        if (fs::path(entry.folder).filename() == "1.0.2147483648") {
            CHECK(entry.status == InstrumentStatus::Failed);
            CHECK(entry.refusal_code == caliper_codes::kInstrumentBadManifest);
            CHECK(entry.status_text == "instrument.version.patch must be at most 2147483647.");
        } else if (i != winner) {
            CHECK(entry.status == InstrumentStatus::Shadowed);
        }
    }
}
