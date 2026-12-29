// A transfer must still take the right path when a texel differs from the picture record.
#include "support/gfx/texture_transfer.h"

#include <doctest/doctest.h>

namespace {

void check_transfer(const picture_test::TextureTransfer& row) {
    CAPTURE(row.name);
    CHECK(row.path == row.expected_path);
    // The bridge uploads one RGBA8 image from host storage. The device reads its own storage in place.
    CHECK(row.copies == (row.host_upload ? 1 : 0));
    CHECK(row.bytes == (row.host_upload ? row.pixels * 4 : 0));
}

}  // namespace

TEST_CASE("gfx/texture transfers: creation and update from a device tensor") {
    picture_test::each_texture_transfer(picture_test::TransferSource::Tensor, check_transfer);
}

TEST_CASE("gfx/texture transfers: update from a shared allocation") {
    picture_test::each_texture_transfer(picture_test::TransferSource::Allocation, check_transfer);
}
