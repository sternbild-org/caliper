// Run the example on the frame thread. Decode its output in a private folder
// and check that the two ends of the raw ramp have different colors.
#include <algorithm>
#include <iterator>

#include "embed_support.h"

int my_viewer_example(int argc, char** argv);

TEST_CASE("embed/offscreen: the example exports the ramp to a PNG file") {
    std::string path = (fresh_scratch_dir("ramp") / "ramp.png").string();
    char name[] = "my_viewer";
    char* args[] = {name, path.data(), nullptr};
    const int status = my_viewer_example(2, args);
    if (status == 2) {
        CHECK_FALSE(fs::exists(path));
        handle_no_gpu("the example could not attach an offscreen canvas");
        return;
    }
    REQUIRE(status == 0);
    std::vector<uint8_t> pixels;
    REQUIRE(verify_png_bytes(read_file_bytes(path), 640, 400, &pixels));
    const size_t last = (63 * 640 + 63) * 4;
    CHECK_FALSE(std::equal(pixels.begin(), pixels.begin() + 4, pixels.begin() + last));
}
