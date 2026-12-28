/* Supply each library version in turn to the same check as the canvas.
 * The test runs on one thread and needs no live core. */
#include <caliper/embed.h>

int check_embed_version(void);

static uint32_t library_version;

uint32_t caliper_embed_api_version(void) {
    return library_version;
}

int main(void) {
    const int major = CALIPER_EMBED_VERSION_MAJOR;
    const int minor = CALIPER_EMBED_VERSION_MINOR;
    library_version = CALIPER_EMBED_VERSION;
    if (!check_embed_version()) return 1;
    library_version = CALIPER_EMBED_MAKE_VERSION(major, minor + 1, 0);
    if (!check_embed_version()) return 1;
    library_version = CALIPER_EMBED_MAKE_VERSION(major + 1, minor, 0);
    if (check_embed_version()) return 1;
    if (minor) {
        library_version = CALIPER_EMBED_MAKE_VERSION(major, minor - 1, 0);
        if (check_embed_version()) return 1;
    }
    return 0;
}
