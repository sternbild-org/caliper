// The builder tests share the PNG reader. The app cases need the GPU skip count.
#ifdef CALIPER_TEST_APP_GPU
#define DOCTEST_CONFIG_IMPLEMENT
#include "../../../../tests/support/gpu_skip.h"
CALIPER_GPU_TEST_MAIN()
#else
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>
#include "../../../../tests/support/test_notice.h"
#endif

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
