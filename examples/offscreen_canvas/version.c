/* Check the loaded library on any thread. No core is necessary.
 * Report an incompatible version and return zero. */
#include <caliper/embed.h>
#include <stdio.h>

int check_embed_version(uint32_t lib) {
    uint32_t major = lib >> 16;
    uint32_t minor = (lib >> 8) & 0xffu;
    uint32_t patch = lib & 0xffu;

    if (major != CALIPER_EMBED_VERSION_MAJOR || minor < CALIPER_EMBED_VERSION_MINOR) {
        fprintf(stderr, "embed library %u.%u.%u does not match required %d.%d+\n",
                major, minor, patch,
                CALIPER_EMBED_VERSION_MAJOR, CALIPER_EMBED_VERSION_MINOR);
        return 0;
    }
    return 1;
}
