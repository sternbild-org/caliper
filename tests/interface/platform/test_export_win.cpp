#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "../export_fixture.h"
// ===========================================================================
// Windows-only: the atomic replace-existing rename on NTFS. The PNG writer
// writes <name>.caliper_tmp then fs::rename over the target, which the
// MSVC STL maps to MoveFileExW(MOVEFILE_REPLACE_EXISTING). Two NTFS-sensitive
// claims are proven ON THE BOX (never from docs): (a) a target held open by a
// handle WITHOUT FILE_SHARE_DELETE cannot be supplanted -> the write refuses
// and the original bytes survive; (b) once that handle is closed, the very same
// path is replaced atomically with the new contents.
// ===========================================================================
TEST_CASE("png writer on NTFS: a held-open handle refuses; replace-existing then succeeds") {
    const std::string path = tmp_path("held_open.png");
    std::ofstream(path, std::ios::binary) << "ORIGINAL_BYTES";
    const auto before = read_file(path);
    REQUIRE(std::string(before.begin(), before.end()) == "ORIGINAL_BYTES");
    std::vector<uint8_t> px(2 * 2 * 4, 0x55);

    // Open the target for reading with a share mode that EXCLUDES
    // FILE_SHARE_DELETE, so the temp-then-rename cannot replace it out from
    // under the open handle. FILE_SHARE_READ still lets our own read_file()
    // reopen it below to prove the bytes are intact.
    const std::wstring wpath = fs::path(path).wstring();
    HANDLE h = CreateFileW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);

    const bool replaced_while_held = export_write_png_atomic(path, px.data(), 2, 2);
    MESSAGE("NTFS held-open (share=READ, no DELETE): export_write_png_atomic returned "
            << std::string(replaced_while_held ? "true" : "false"));
    CHECK(replaced_while_held == false);          // rename onto a locked target fails
    const auto during = read_file(path);
    CHECK(during == before);                       // original byte-for-byte intact

    CloseHandle(h);

    // Replace-existing success path: the handle is gone, so the second write
    // supplants the file atomically with the new contents.
    const bool replaced_after_close = export_write_png_atomic(path, px.data(), 2, 2);
    MESSAGE("NTFS replace-existing (handle closed): export_write_png_atomic returned "
            << std::string(replaced_after_close ? "true" : "false"));
    CHECK(replaced_after_close == true);
    const auto after = read_file(path);
    REQUIRE(after.size() > 8);
    CHECK(after[1] == 'P');
    CHECK(after[2] == 'N');
    CHECK(after[3] == 'G');
}
