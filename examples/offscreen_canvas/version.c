/* Check the loaded library on any thread. No core is necessary.
 * Report an incompatible version and return zero. */
// --8<-- [start:check]
#include <caliper/embed.h>
#include <stdio.h>

int check_embed_version(void) {
    uint32_t lib = caliper_embed_api_version();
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
// --8<-- [end:check]
