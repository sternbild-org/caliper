/* Draw one ramp on the frame thread. The caller owns the core and pixels.
 * Return 2 if the canvas cannot attach and 1 for other errors. */
// --8<-- [start:example]
#include <caliper/embed.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

int check_embed_version(uint32_t lib);

int main(void) {
    if (!check_embed_version(caliper_embed_api_version())) return 1;
    const int width = 640;
    const int height = 400;

    CaliperCoreDesc desc = { .struct_size = sizeof desc };
    desc.renderer = CALIPER_RENDERER_DEFAULT;
    CaliperCore* core = caliper_core_create(&desc);
    if (!core) {
        fprintf(stderr, "caliper_core_create failed\n");
        return 1;
    }

    CaliperCanvasDesc canvas = { .struct_size = sizeof canvas };
    canvas.mode          = CALIPER_CANVAS_OFFSCREEN;
    canvas.width         = width;
    canvas.height        = height;
    canvas.content_scale = 1.0f;
    if (!caliper_core_attach_canvas(core, NULL, &canvas)) {
        fprintf(stderr, "attach_canvas failed: %s\n", caliper_core_last_error(core));
        caliper_core_shutdown(core);
        return 2;
    }

    float ramp[64 * 64];
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            ramp[y * 64 + x] = (float)(x + y) / 126.0f;
        }
    }
    CaliperTensor t = { .struct_size = sizeof t };
    t.data = ramp;
    t.dtype = CALIPER_DT_F32;
    t.ndim = 2;
    t.shape[0] = 64;  t.shape[1] = 64;
    t.strides[0] = 64; t.strides[1] = 1;
    t.device = CALIPER_DEV_CPU;

    CaliperViewDesc v = { .struct_size = sizeof v };
    v.name = "ramp";
    v.tensor = &t;
    v.colormap = 0;
    v.vmin = 0.0f;
    v.vmax = 1.0f;
    v.flags = CALIPER_VIEW_FLAG_RAW;
    if (!caliper_core_view_tensor(core, &v)) {
        fprintf(stderr, "view_tensor failed: %s\n", caliper_core_last_error(core));
        caliper_core_shutdown(core);
        return 1;
    }

    caliper_core_frame(core);

    uint8_t* pixels = (uint8_t*)calloc((size_t)width * (size_t)height * 4u, 1u);
    int ok = pixels && caliper_core_read_pixels(core, pixels, width * 4);
    if (ok) {
        printf("top_left=(%u,%u,%u,%u)\n", pixels[0], pixels[1], pixels[2], pixels[3]);
        /* The raw ramp starts at the first color of the selected table. */
        uint32_t colors[256];
        ok = caliper_core_colormap_lut(v.colormap, colors);
        for (int i = 0; ok && i < 4; ++i) {
            ok = pixels[i] == (uint8_t)(colors[0] >> (8 * i));
        }
    }
    free(pixels);

    caliper_core_shutdown(core);
    return ok ? 0 : 1;
}
// --8<-- [end:example]
