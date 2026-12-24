// The builder tests share the PNG reader. The app cases need the GPU skip count.
#define DOCTEST_CONFIG_IMPLEMENT
#include "../../../../tests/support/gpu_skip.h"
CALIPER_GPU_TEST_MAIN()

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
