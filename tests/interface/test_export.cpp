// The host's PNG writers (export_service.h: export_write_png_atomic for the shot tools and the
// blueprint runtime, export_encode_png for Caliper API's capture) and the service registry. These
// cases run on every platform. platform/test_export_mac.cpp holds the Metal window capture, and
// platform/test_export_win.cpp the replacement of an open file on NTFS. MSVC-safe: no compound
// REQUIRE expressions.
#define DOCTEST_CONFIG_IMPLEMENT
#include "export_fixture.h"
#define STB_IMAGE_IMPLEMENTATION            // decode-only (TEST-ONLY, README §)
#define STBI_ONLY_PNG
#include <stb_image.h>

// ===========================================================================
// Platform-neutral: the PNG writers. A failed write creates and truncates
// nothing; a success replaces the file through a sibling temp file; the file
// decodes to the pixels written, top row first; the in-memory encoder writes
// the same bytes.
// ===========================================================================
TEST_CASE("png writer: an unwritable path creates nothing, a success replaces the file") {
    // A path whose parent directory does not exist -> encode/open fails.
    const std::string bad = "/caliper_nonexistent_dir_zzz/should_not_appear.png";
    std::vector<uint8_t> px(4 * 4 * 4, 0x7F);
    std::string why;
    CHECK(export_write_png_atomic(bad, px.data(), 4, 4, &why) == false);
    CHECK(fs::exists(bad) == false);
    CHECK(why.empty() == false);

    // A previous file at the path is replaced as a whole by a good write.
    const std::string png = tmp_path("replaced.png");
    std::ofstream(png, std::ios::binary) << "ORIGINAL";
    CHECK(export_write_png_atomic(png, px.data(), 4, 4) == true);
    const auto after = read_file(png);
    REQUIRE(after.size() > 8);
    CHECK(after[1] == 'P');
    CHECK(after[2] == 'N');
    CHECK(after[3] == 'G');
    CHECK(fs::exists(png + ".caliper_tmp") == false);

    // No pixels: refused, nothing written.
    CHECK(export_write_png_atomic(tmp_path("empty.png"), px.data(), 0, 4) == false);
    CHECK(fs::exists(tmp_path("empty.png")) == false);
}

TEST_CASE("png writer: a directory at the path refuses with the reason, a success keeps why") {
    const std::string path = tmp_path("why.png");
    std::error_code ec;
    fs::remove_all(path, ec);
    REQUIRE(fs::create_directory(path, ec));
    std::vector<uint8_t> px(2 * 2 * 4, 0x40);
    std::string why;
    CHECK(export_write_png_atomic(path, px.data(), 2, 2, &why) == false);
    CHECK(why.find("cannot rename") != std::string::npos);
    CHECK(why.find(path) != std::string::npos);
    CHECK(fs::exists(path + ".caliper_tmp") == false);

    fs::remove_all(path, ec);
    why = "untouched";
    CHECK(export_write_png_atomic(path, px.data(), 2, 2, &why) == true);
    CHECK(why == "untouched");
    fs::remove(path, ec);
}

TEST_CASE("png writer: the file decodes to the pixels, and the encoder gives the same bytes") {
    // An asymmetric 4x2 image: a bottom-up writer would swap the two rows.
    const uint32_t W = 4, H = 2;
    std::vector<uint8_t> px((size_t)W * H * 4);
    for (uint32_t i = 0; i < W * H; ++i) {
        px[i * 4 + 0] = (uint8_t)(i * 30);
        px[i * 4 + 1] = (uint8_t)(i < W ? 255 : 0);
        px[i * 4 + 2] = (uint8_t)(200 - i * 10);
        px[i * 4 + 3] = 255;
    }
    const std::string png = tmp_path("roundtrip.png");
    REQUIRE(export_write_png_atomic(png, px.data(), W, H));
    int w = 0, h = 0, n = 0;
    unsigned char* got = stbi_load(png.c_str(), &w, &h, &n, 4);
    REQUIRE(got != nullptr);
    CHECK(w == (int)W);
    CHECK(h == (int)H);
    CHECK(std::memcmp(got, px.data(), px.size()) == 0);
    stbi_image_free(got);

    std::string bytes;
    REQUIRE(export_encode_png(px.data(), W, H, &bytes));
    const auto file = read_file(png);
    CHECK(bytes == std::string(file.begin(), file.end()));
    CHECK(export_encode_png(px.data(), 0, H, &bytes) == false);
    CHECK(export_encode_png(px.data(), W, H, nullptr) == false);
}

CALIPER_GPU_TEST_MAIN()

// The id list the loader negotiates against and the tables the host vends are
// kept in two places (negotiation.cpp, host_services.cpp); they must agree.
TEST_CASE("services: every advertised id is vended") {
    for (const std::string& id : service_ids()) {
        CAPTURE(id);
        CHECK(services_get(id.c_str()) != nullptr);
    }
    CHECK(services_get("caliper.nope.v1") == nullptr);
}

TEST_CASE("ui v1_1: the v1 prefix is ui.v1's, and dock_hint reaches the sink") {
    const auto* v1 = static_cast<const CaliperUiV1*>(services_get(CALIPER_UI_V1));
    const auto* v11 = static_cast<const CaliperUiV1_1*>(services_get(CALIPER_UI_V1_1));
    REQUIRE(v1 != nullptr);
    REQUIRE(v11 != nullptr);
    CHECK(v11->struct_size == sizeof(CaliperUiV1_1));
    CHECK(v1->struct_size == sizeof(CaliperUiV1));
    CHECK(v11->imgui_context == v1->imgui_context);
    CHECK(v11->imgui_allocators == v1->imgui_allocators);
    REQUIRE(v11->dock_hint != nullptr);

    v11->dock_hint("Window", CALIPER_DOCK_SIDE_TOP);   // no sink: nothing happens
    static std::vector<std::pair<std::string, uint32_t>> seen;
    seen.clear();
    set_dock_hint_sink(
        [](void* user, const char* title, uint32_t role) {
            CHECK(user == &seen);
            seen.emplace_back(title, role);
        },
        &seen);
    v11->dock_hint("Window", CALIPER_DOCK_SIDE_TOP);
    v11->dock_hint(nullptr, CALIPER_DOCK_CENTRAL);      // ignored
    set_dock_hint_sink(nullptr, nullptr);
    v11->dock_hint("After", CALIPER_DOCK_CENTRAL);
    REQUIRE(seen.size() == 1);
    CHECK(seen[0].first == "Window");
    CHECK(seen[0].second == (uint32_t)CALIPER_DOCK_SIDE_TOP);
}
