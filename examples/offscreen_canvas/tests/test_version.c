/* Check compatibility without a core. The test owns no shared state.
 * Return an error for any change to the major or minor version rule. */
#include <caliper/embed.h>

int check_embed_version(uint32_t lib);

int main(void) {
    const int major = CALIPER_EMBED_VERSION_MAJOR;
    const int minor = CALIPER_EMBED_VERSION_MINOR;
    if (!check_embed_version(CALIPER_EMBED_VERSION)) return 1;
    if (!check_embed_version(CALIPER_EMBED_MAKE_VERSION(major, minor + 1, 0))) return 1;
    if (check_embed_version(CALIPER_EMBED_MAKE_VERSION(major + 1, minor, 0))) return 1;
    if (minor && check_embed_version(CALIPER_EMBED_MAKE_VERSION(major, minor - 1, 0))) return 1;
    return 0;
}
