// Bytes with 1 to 4 channels to RGBA8 for the direct image path. The renderer
// launches this on the producer's stream. It reads the tensor in place and
// writes the image through a surface object. One channel is gray, a missing
// blue is 0 and a missing alpha is 255. The output for 1, 3 and 4 channels must
// stay the same bytes as the CPU reference expand_u8_to_rgba8.
//
// The host links no toolkit: the build embeds the checked-in PTX. After an edit
// of this file, make the PTX again with:
//   nvcc -ptx -m64 -arch=sm_75 -o expand_u8.ptx expand_u8.cu

#include <cuda_runtime.h>

extern "C" __global__ void caliper_expand_u8(const unsigned char* src,
                                             cudaSurfaceObject_t dst,
                                             int w, int h,
                                             long long stride_x, long long stride_y,
                                             long long stride_c, int channels) {
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= w || y >= h) return;
    const unsigned char* p = src + y * stride_y + x * stride_x;
    const unsigned int r = p[0];
    const unsigned int g = channels > 1 ? p[stride_c] : r;
    const unsigned int b = channels > 2 ? p[2 * stride_c] : channels > 1 ? 0 : r;
    const unsigned int a = channels > 3 ? p[3 * stride_c] : 255;
    surf2Dwrite(r | (g << 8) | (b << 16) | (a << 24), dst, x * 4, y);
}
