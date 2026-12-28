// The settings file of the desktop: the precedence of edits on disk, invalid files, saves and the move of the old zoom file.
#include "app/shell/desktop_settings.h"

#include "runtime/ui/sternbild_theme.h"
#include "support/settings_files.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <string>

using namespace caliper_host;
using namespace settings_test;
using nlohmann::json;

TEST_SUITE_BEGIN("settings");

TEST_CASE("desktop settings: disk edits and replacement take precedence over stale zoom changes") {
    const fs::path dir = tmp_dir("desktop-reload");
    const auto path = dir / "settings.json";
    DesktopSettings desktop;
    desktop.start(dir);
    CHECK(desktop.zoom().percent() == 100);
    CHECK_FALSE(fs::exists(path));

    write_text(path, R"({"interface_size":110,"future":{"mode":[1,true]}})");
    desktop.refresh();
    CHECK(desktop.zoom().percent() == 110);
    const auto timestamp = fs::last_write_time(path);
    const auto replacement = dir / "replacement";
    const std::string other = R"({"interface_size":120,"future":{"mode":[2,true]}})";
    write_text(replacement, other);
    fs::last_write_time(replacement, timestamp);
    fs::rename(replacement, path);
    desktop.refresh();
    CHECK(desktop.zoom().percent() == 120);

    write_text(path, R"({"interface_size":91,"future":{"mode":[3,true]}})");
    desktop.set_zoom({});
    CHECK(desktop.zoom().percent() == 91);
    CHECK(read_text(path.string()) == R"({"interface_size":91,"future":{"mode":[3,true]}})");
    desktop.set_zoom({});
    CHECK(desktop.zoom().percent() == 100);
    CHECK(json::parse(read_text(path.string())) == json::parse(R"({"interface_size":100,"future":{"mode":[3,true]}})"));

    fs::remove(path);
    desktop.refresh();
    CHECK(desktop.zoom().percent() == 100);
    CHECK(desktop.note().empty());
    CHECK_FALSE(fs::exists(path));
    desktop.set_zoom({sternbild::DesktopZoom::maximum});
    DesktopSettings reopened;
    reopened.start(dir);
    CHECK(reopened.zoom().percent() == 120);
    write_text(path, "{}");
    reopened.refresh();
    CHECK(reopened.zoom().percent() == 100);
    CHECK(reopened.zoom_editable());
}

TEST_CASE("desktop settings: invalid and unreadable files keep defaults and retain their contents") {
    const fs::path dir = tmp_dir("desktop-invalid");
    const auto path = dir / "settings.json";
    DesktopSettings desktop;
    desktop.start(dir);
    for (const std::string invalid : {"", "{", "[]", R"({"interface_size":110.0})",
                                       R"({"interface_size":"110"})", R"({"interface_size":111})"}) {
        CAPTURE(invalid);
        write_text(path, R"({"interface_size":120})");
        desktop.refresh();
        REQUIRE(desktop.zoom().percent() == 120);
        write_text(path, invalid);
        desktop.set_zoom({sternbild::DesktopZoom::minimum});
        CHECK(desktop.zoom().percent() == 100);
        CHECK_FALSE(desktop.zoom_editable());
        CHECK_FALSE(desktop.note().empty());
        desktop.set_zoom({sternbild::DesktopZoom::maximum});
        CHECK(read_text(path.string()) == invalid);
    }

    write_text(path, R"({"interface_size":120})");
    desktop.refresh();
    fs::permissions(path, fs::perms::none);
    if (!std::ifstream(path)) {  // A privileged test user can still read the file.
        desktop.refresh();
        CHECK(desktop.zoom().percent() == 100);
        CHECK_FALSE(desktop.zoom_editable());
        desktop.set_zoom({sternbild::DesktopZoom::minimum});
    }
    fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write);
    desktop.refresh();
    CHECK(desktop.zoom().percent() == 120);
    CHECK(desktop.zoom_editable());
    CHECK(desktop.note().empty());

    fs::remove(path);
    fs::create_directory(path);
    write_text(path / "keep.txt", "keep");
    desktop.refresh();
    CHECK(desktop.zoom().percent() == 100);
    CHECK_FALSE(desktop.zoom_editable());
    desktop.set_zoom({sternbild::DesktopZoom::maximum});
    CHECK(read_text((path / "keep.txt").string()) == "keep");
}

TEST_CASE("desktop settings: a save preserves permissions and truncates shorter JSON") {
    const fs::path dir = tmp_dir("desktop-write");
    const auto path = dir / "settings.json";
    const std::string original = R"({ "interface_size": 120, "future": true })" + std::string(100, ' ');
    write_text(path, original);
    const auto mode = fs::perms::owner_read | fs::perms::group_read;
    fs::permissions(path, mode);
    DesktopSettings desktop;
    desktop.start(dir);
    if (!std::fstream(path, std::ios::in | std::ios::out)) {
        desktop.set_zoom({sternbild::DesktopZoom::minimum});
        CHECK(desktop.zoom().percent() == 120);
        CHECK_FALSE(desktop.note().empty());
        CHECK(read_text(path.string()) == original);
    }

    fs::permissions(path, mode | fs::perms::owner_write);
    desktop.refresh();
    CHECK(desktop.note().empty());
    desktop.set_zoom({sternbild::DesktopZoom::minimum});
    CHECK(desktop.zoom().percent() == 83);
    CHECK(fs::status(path).permissions() == (mode | fs::perms::owner_write));
    CHECK(read_text(path.string()) == "{\"future\":true,\"interface_size\":83}\n");

    const auto backup = dir / "backup";
    fs::rename(path, backup);
    fs::create_symlink(backup.filename(), path);
    desktop.set_zoom({sternbild::DesktopZoom::maximum});
    CHECK_FALSE(desktop.zoom_editable());
    CHECK(fs::is_symlink(path));
    CHECK(read_text(backup.string()) == "{\"future\":true,\"interface_size\":83}\n");
}

TEST_CASE("desktop settings: out-of-range numbers never lose their original values") {
    const fs::path dir = tmp_dir("desktop-number-range");
    const auto path = dir / "settings.json";
    DesktopSettings desktop;
    desktop.start(dir);
    for (const std::string number : {"1e400", "1e-400", "18446744073709551616"}) {
        CAPTURE(number);
        const std::string original = R"({"interface_size":110,"future":[{"number":)" + number + "}]}";
        write_text(path, original);
        desktop.refresh();
        desktop.set_zoom({sternbild::DesktopZoom::maximum});
        CHECK(desktop.zoom().percent() == 100);
        CHECK_FALSE(desktop.zoom_editable());
        CHECK(desktop.note() == "Fix out-of-range numbers in settings.json.");
        CHECK(read_text(path.string()) == original);
    }

    write_text(path, R"({"interface_size":110,"future":[18446744073709551615,1e300,0e-400,"\"1e400"]})");
    desktop.refresh();
    CHECK(desktop.note().empty());
    CHECK(desktop.zoom_editable());
    desktop.set_zoom({sternbild::DesktopZoom::maximum});
    CHECK(desktop.zoom().percent() == 120);
    CHECK(json::parse(read_text(path.string()))["future"] ==
          json::parse(R"([18446744073709551615,1e300,0e-400,"\"1e400"])"));
}

TEST_CASE("desktop settings: legacy zoom migrates only once and keeps the original files") {
    const fs::path dir = tmp_dir("desktop-migration");
    const auto path = dir / "settings.json";
    const auto legacy = dir / "desktop-zoom.json";
    const auto backup = dir / "desktop-zoom.json.bak";
    write_text(legacy, R"({"half_steps":1})");
    write_text(backup, "keep");

    write_text(path, "{");
    DesktopSettings blocked;
    blocked.start(dir);
    CHECK(blocked.zoom().percent() == 100);
    CHECK_FALSE(blocked.zoom_editable());
    CHECK(read_text(path.string()) == "{");
    fs::remove(path);
    blocked.refresh();
    CHECK_FALSE(fs::exists(path));

    fs::permissions(legacy, fs::perms::none);
    if (!std::ifstream(legacy)) {
        DesktopSettings unreadable;
        unreadable.start(dir);
        CHECK(unreadable.zoom().percent() == 100);
        CHECK_FALSE(fs::exists(path));
    }
    fs::permissions(legacy, fs::perms::owner_read | fs::perms::owner_write);

    // An interrupted staged write leaves no published file or completed marker.
    const auto stage = dir / ".settings-write-interrupted";
    fs::create_directory(stage);
    write_text(stage / "settings.json", "{");
    DesktopSettings desktop;
    desktop.start(dir);
    CHECK(desktop.zoom().percent() == 91);
    CHECK(json::parse(read_text(path.string())) == json::parse(R"({"interface_size":91})"));
    CHECK(read_text(legacy.string()) == R"({"half_steps":1})");
    CHECK(read_text(backup.string()) == "keep");
    CHECK(read_text((stage / "settings.json").string()) == "{");

    fs::remove(path);
    desktop.refresh();
    CHECK(desktop.zoom().percent() == 100);
    DesktopSettings reopened;
    reopened.start(dir);
    CHECK(reopened.zoom().percent() == 100);
    CHECK_FALSE(fs::exists(path));
}

TEST_SUITE_END();
