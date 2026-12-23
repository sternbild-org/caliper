// The part of the CUDA language that the prelude uses, for the processor. NVRTC
// supplies the same names to a device kernel. One thread stands for each
// invocation, and host.cpp sets the indexes, the grid and the barrier.
#pragma once
#include <barrier>
#include <cmath>
#include <cstring>

#define __device__
#define __forceinline__ inline
#define __global__
#define __shared__ static

struct Index {
    unsigned x, y, z;
};
inline thread_local Index threadIdx, blockIdx;
inline Index gridDim;
inline std::barrier<>* barrier;
inline void __syncthreads() { barrier->arrive_and_wait(); }

// A CUDA atomic function is relaxed and returns the value before the change.
constexpr int kOrder = __ATOMIC_RELAXED;
template <class T> T atomicExch(T* x, T v) { return __atomic_exchange_n(x, v, kOrder); }
template <class T> T atomicAdd(T* x, T v) { return __atomic_fetch_add(x, v, kOrder); }
template <class T> T atomicSub(T* x, T v) { return __atomic_fetch_sub(x, v, kOrder); }
template <class T> T atomicAnd(T* x, T v) { return __atomic_fetch_and(x, v, kOrder); }
template <class T> T atomicOr(T* x, T v) { return __atomic_fetch_or(x, v, kOrder); }
template <class T> T atomicXor(T* x, T v) { return __atomic_fetch_xor(x, v, kOrder); }
template <class T> T atomicCAS(T* x, T compare, T v) {
    __atomic_compare_exchange_n(x, &compare, v, false, kOrder, kOrder);
    return compare;
}
template <class T> T atomicMin(T* x, T v) {
    T old = __atomic_load_n(x, kOrder);
    while (v < old && !__atomic_compare_exchange_n(x, &old, v, false, kOrder, kOrder)) {
    }
    return old;
}
template <class T> T atomicMax(T* x, T v) {
    T old = __atomic_load_n(x, kOrder);
    while (v > old && !__atomic_compare_exchange_n(x, &old, v, false, kOrder, kOrder)) {
    }
    return old;
}
