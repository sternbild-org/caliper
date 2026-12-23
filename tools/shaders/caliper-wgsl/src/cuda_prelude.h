// CUDA C++ support for one WGSL compute entry. The caller owns the bindings.
// Only Input and Output can access their bytes. Invalid reads return zero and
// invalid writes do nothing. Each invocation has its own values except for
// workgroup variables and the buffers that the caller shares.
#ifdef __CUDACC_RTC__
#define FN __device__ __forceinline__
#define KERNEL extern "C" __global__ void
#define SHARED __shared__
#else
#include <cmath>
#include <cstring>
#define FN inline
#define KERNEL void
#define SHARED static
#endif

namespace caliper_kernel {
using f32 = float;
using i32 = int;
using u32 = unsigned int;
using u64 = unsigned long long;
using u8 = unsigned char;
template <class T> using Ref = T&;

template <class To, class From> FN To bits(From v) {
    static_assert(sizeof(To) == sizeof(From));
    To result;
    memcpy(&result, &v, sizeof result);
    return result;
}

// WGSL clamps local indices to the last element. A binding instead carries
// the validity of every enclosing index through to the final word access.
FN bool within(u64 i, u64 count) { return i < count; }

template <class T, int N> struct V {
    T c[N];
    FN T& at(u32 i) { return c[within(i, N) ? i : N - 1]; }
    FN const T& at(u32 i) const { return c[within(i, N) ? i : N - 1]; }
};
template <int C, int R> struct M {
    V<f32, R> c[C];
    FN V<f32, R>& at(u32 i) { return c[within(i, C) ? i : C - 1]; }
    FN const V<f32, R>& at(u32 i) const { return c[within(i, C) ? i : C - 1]; }
};
template <class T, u32 N, u32 Stride> struct A {
    T c[N];
    FN T& at(u32 i) { return c[within(i, N) ? i : N - 1]; }
    FN const T& at(u32 i) const { return c[within(i, N) ? i : N - 1]; }
};

struct Place {
    u64 off;
    bool valid;
};
FN Place base() { return {0, true}; }
FN Place field(Place p, u32 offset) { return {p.off + offset, p.valid}; }
FN Place element(Place p, u32 i, u64 count, u32 stride) {
    // Do not add an invalid product. All valid offsets fit in the WGSL buffer.
    if (within(i, count))
        p.off += u64(i) * stride;
    else
        p.valid = false;
    return p;
}

enum class Op { Load, Exchange, Compare, Add, Sub, Min, Max, And, Or, Xor };

// Workgroup and storage atoms have the same relaxed WGSL operations.
template <class T> FN T atomic_op(T& x, Op op, T v = 0, T compare = 0) {
#ifdef __CUDACC_RTC__
    switch (op) {
    case Op::Load:
        return atomicAdd(&x, T(0));
    case Op::Exchange:
        return atomicExch(&x, v);
    case Op::Compare:
        return atomicCAS(&x, compare, v);
    case Op::Add:
        return atomicAdd(&x, v);
    case Op::Sub:
        return atomicSub(&x, v);
    case Op::Min:
        return atomicMin(&x, v);
    case Op::Max:
        return atomicMax(&x, v);
    case Op::And:
        return atomicAnd(&x, v);
    case Op::Or:
        return atomicOr(&x, v);
    case Op::Xor:
        return atomicXor(&x, v);
    }
#else
    constexpr int order = __ATOMIC_RELAXED;
    switch (op) {
    case Op::Load:
        return __atomic_load_n(&x, order);
    case Op::Exchange:
        return __atomic_exchange_n(&x, v, order);
    case Op::Compare:
        __atomic_compare_exchange_n(&x, &compare, v, false, order, order);
        return compare;
    case Op::Add:
        return __atomic_fetch_add(&x, v, order);
    case Op::Sub:
        return __atomic_fetch_sub(&x, v, order);
    case Op::And:
        return __atomic_fetch_and(&x, v, order);
    case Op::Or:
        return __atomic_fetch_or(&x, v, order);
    case Op::Xor:
        return __atomic_fetch_xor(&x, v, order);
    case Op::Min:
    case Op::Max: {
        T old = __atomic_load_n(&x, order);
        while ((op == Op::Min ? v < old : v > old) &&
               !__atomic_compare_exchange_n(&x, &old, v, false, order, order)) {
        }
        return old;
    }
    }
#endif
    return 0;
}

template <class Result, class T> FN Result compare_exchange(T& x, T v, T compare) {
    T old = atomic_op(x, Op::Compare, v, compare);
    return {old, old == compare};
}

class Input {
    u8* address;
    u64 bytes;
    friend class Output;

    // Each scalar in a host-shareable WGSL type is a word. Subtract before
    // comparison so that even a length near the address limit cannot wrap.
    FN bool contains(Place p) const { return p.valid && within(p.off, bytes >= 4 ? bytes - 3 : 0); }

  public:
    FN u64 len(Place p, u32 stride) const { return p.valid && bytes > p.off ? (bytes - p.off) / stride : 0; }
    template <class T> FN T load(Place p) const {
        static_assert(sizeof(T) == 4);
        T v{};
        if (contains(p)) memcpy(&v, address + p.off, sizeof v);
        return v;
    }
};

class Output : public Input {
  public:
    template <class T> FN void store(Place p, T v) const {
        static_assert(sizeof(T) == 4);
        if (contains(p)) memcpy(address + p.off, &v, sizeof v);
    }
    template <class T> FN T atomic(Place p, Op op, T v = 0) const {
        if (!contains(p)) return 0;
        return atomic_op(*reinterpret_cast<T*>(address + p.off), op, v);
    }
    template <class Result, class T> FN Result compare(Place p, T v, T compare) const {
        if (!contains(p)) return {};
        return compare_exchange<Result>(*reinterpret_cast<T*>(address + p.off), v, compare);
    }
};
static_assert(sizeof(Input) == 16 && sizeof(Output) == 16);

// Never read a C++ aggregate from WGSL memory. Naga supplies member offsets
// and array strides. Matrix columns follow WGSL vector alignment.
template <class T> struct Mem : T {};
template <class T> struct Word {
    static FN T get(Input b, Place p) { return b.load<T>(p); }
    static FN void put(Output b, Place p, T v) { b.store(p, v); }
};
template <> struct Mem<u32> : Word<u32> {};
template <> struct Mem<i32> : Word<i32> {};
template <> struct Mem<f32> : Word<f32> {};
template <class T, int N> struct Mem<V<T, N>> {
    static FN V<T, N> get(Input b, Place p) {
        V<T, N> r;
        for (int i = 0; i < N; ++i) r.c[i] = b.load<T>(field(p, 4 * i));
        return r;
    }
    static FN void put(Output b, Place p, V<T, N> v) {
        for (int i = 0; i < N; ++i) b.store(field(p, 4 * i), v.c[i]);
    }
};
template <int C, int R> struct Mem<M<C, R>> {
    static constexpr u32 stride = R == 2 ? 8 : 16;
    static FN M<C, R> get(Input b, Place p) {
        M<C, R> r;
        for (int i = 0; i < C; ++i) r.c[i] = Mem<V<f32, R>>::get(b, field(p, i * stride));
        return r;
    }
    static FN void put(Output b, Place p, M<C, R> v) {
        for (int i = 0; i < C; ++i) Mem<V<f32, R>>::put(b, field(p, i * stride), v.c[i]);
    }
};
template <class T, u32 N, u32 S> struct Mem<A<T, N, S>> {
    static FN A<T, N, S> get(Input b, Place p) {
        A<T, N, S> r;
        for (u32 i = 0; i < N; ++i) r.c[i] = Mem<T>::get(b, field(p, i * S));
        return r;
    }
    static FN void put(Output b, Place p, const A<T, N, S>& v) {
        for (u32 i = 0; i < N; ++i) Mem<T>::put(b, field(p, i * S), v.c[i]);
    }
};

// ---- scalar operators with the results that WGSL defines
FN i32 add(i32 a, i32 b) { return i32(u32(a) + u32(b)); }
FN u32 add(u32 a, u32 b) { return a + b; }
FN f32 add(f32 a, f32 b) { return a + b; }
FN i32 sub(i32 a, i32 b) { return i32(u32(a) - u32(b)); }
FN u32 sub(u32 a, u32 b) { return a - b; }
FN f32 sub(f32 a, f32 b) { return a - b; }
FN i32 mul(i32 a, i32 b) { return i32(u32(a) * u32(b)); }
FN u32 mul(u32 a, u32 b) { return a * b; }
FN f32 mul(f32 a, f32 b) { return a * b; }
FN u32 div(u32 a, u32 b) { return b ? a / b : a; }
FN u32 mod(u32 a, u32 b) { return b ? a % b : 0u; }
FN i32 div(i32 a, i32 b) { return b == 0 || (a == i32(0x80000000u) && b == -1) ? a : a / b; }
FN i32 mod(i32 a, i32 b) { return b == 0 || b == -1 ? 0 : a % b; }
FN f32 div(f32 a, f32 b) { return a / b; }
FN f32 mod(f32 a, f32 b) { return fmodf(a, b); }
FN i32 neg(i32 a) { return i32(0u - u32(a)); }
FN f32 neg(f32 a) { return -a; }
FN u32 bnot(u32 a) { return ~a; }
FN i32 bnot(i32 a) { return ~a; }
FN bool lnot(bool a) { return !a; }
FN u32 shl(u32 a, u32 b) { return a << (b & 31u); }
FN i32 shl(i32 a, u32 b) { return i32(u32(a) << (b & 31u)); }
FN u32 shr(u32 a, u32 b) { return a >> (b & 31u); }
FN i32 shr(i32 a, u32 b) { return a >> (b & 31u); }
// One overload for each scalar type: a template for any operand would also
// take two vectors, and it would then compete with the vector form below.
#define COMPARE(f, op)                          \
    FN bool f(f32 a, f32 b) { return a op b; }  \
    FN bool f(i32 a, i32 b) { return a op b; }  \
    FN bool f(u32 a, u32 b) { return a op b; }
#define BITWISE(f, op)                          \
    FN i32 f(i32 a, i32 b) { return a op b; }   \
    FN u32 f(u32 a, u32 b) { return a op b; }   \
    FN bool f(bool a, bool b) { return a op b; }
COMPARE(eq, ==) COMPARE(ne, !=) COMPARE(lt, <) COMPARE(le, <=) COMPARE(gt, >) COMPARE(ge, >=)
FN bool eq(bool a, bool b) { return a == b; }
FN bool ne(bool a, bool b) { return a != b; }
BITWISE(band, &) BITWISE(bor, |) BITWISE(bxor, ^)
FN bool land(bool a, bool b) { return a && b; }
FN bool lor(bool a, bool b) { return a || b; }
FN i32 to_i32(f32 v) {
    return v >= 2147483648.0f ? 2147483647 : v <= -2147483648.0f ? i32(0x80000000u) : v == v ? i32(v) : 0;
}
FN u32 to_u32(f32 v) { return v >= 4294967296.0f ? ~0u : v > 0.0f ? u32(v) : 0u; }
FN i32 to_i32(u32 v) { return i32(v); }
FN i32 to_i32(i32 v) { return v; }
FN i32 to_i32(bool v) { return v; }
FN u32 to_u32(i32 v) { return u32(v); }
FN u32 to_u32(u32 v) { return v; }
FN u32 to_u32(bool v) { return v; }
FN f32 to_f32(i32 v) { return f32(v); }
FN f32 to_f32(u32 v) { return f32(v); }
FN f32 to_f32(f32 v) { return v; }
FN f32 to_f32(bool v) { return v ? 1.0f : 0.0f; }
FN bool to_bool(i32 v) { return v != 0; }
FN bool to_bool(u32 v) { return v != 0; }
FN bool to_bool(f32 v) { return v != 0.0f; }
FN bool to_bool(bool v) { return v; }

// ---- scalar math
FN f32 m_abs(f32 a) { return fabsf(a); }
FN i32 m_abs(i32 a) { return a < 0 ? neg(a) : a; }
FN u32 m_abs(u32 a) { return a; }
FN f32 m_min(f32 a, f32 b) { return fminf(a, b); }
FN f32 m_max(f32 a, f32 b) { return fmaxf(a, b); }
FN i32 m_min(i32 a, i32 b) { return b < a ? b : a; }
FN i32 m_max(i32 a, i32 b) { return a < b ? b : a; }
FN u32 m_min(u32 a, u32 b) { return b < a ? b : a; }
FN u32 m_max(u32 a, u32 b) { return a < b ? b : a; }
template <class T> FN T m_clamp(T e, T lo, T hi) { return m_min(m_max(e, lo), hi); }
FN f32 m_saturate(f32 a) { return m_clamp(a, 0.0f, 1.0f); }
FN f32 m_cos(f32 a) { return cosf(a); }
FN f32 m_sin(f32 a) { return sinf(a); }
FN f32 m_tan(f32 a) { return tanf(a); }
FN f32 m_cosh(f32 a) { return coshf(a); }
FN f32 m_sinh(f32 a) { return sinhf(a); }
FN f32 m_tanh(f32 a) { return tanhf(a); }
FN f32 m_acos(f32 a) { return acosf(a); }
FN f32 m_asin(f32 a) { return asinf(a); }
FN f32 m_atan(f32 a) { return atanf(a); }
FN f32 m_atan2(f32 a, f32 b) { return atan2f(a, b); }
FN f32 m_asinh(f32 a) { return asinhf(a); }
FN f32 m_acosh(f32 a) { return acoshf(a); }
FN f32 m_atanh(f32 a) { return atanhf(a); }
FN f32 m_radians(f32 a) { return a * 0.017453292519943295f; }
FN f32 m_degrees(f32 a) { return a * 57.29577951308232f; }
FN f32 m_ceil(f32 a) { return ceilf(a); }
FN f32 m_floor(f32 a) { return floorf(a); }
FN f32 m_round(f32 a) { return rintf(a); }
FN f32 m_trunc(f32 a) { return truncf(a); }
FN f32 m_fract(f32 a) { return a - floorf(a); }
FN f32 m_ldexp(f32 a, i32 e) { return ldexpf(a, e); }
FN f32 m_exp(f32 a) { return expf(a); }
FN f32 m_exp2(f32 a) { return exp2f(a); }
FN f32 m_log(f32 a) { return logf(a); }
FN f32 m_log2(f32 a) { return log2f(a); }
FN f32 m_pow(f32 a, f32 b) { return powf(a, b); }
FN f32 m_sign(f32 a) { return a > 0.0f ? 1.0f : a < 0.0f ? -1.0f : 0.0f; }
FN i32 m_sign(i32 a) { return a > 0 ? 1 : a < 0 ? -1 : 0; }
FN f32 m_fma(f32 a, f32 b, f32 c) { return fmaf(a, b, c); }
FN f32 m_mix(f32 a, f32 b, f32 t) { return a * (1.0f - t) + b * t; }
FN f32 m_step(f32 e, f32 x) { return e <= x ? 1.0f : 0.0f; }
FN f32 m_smoothstep(f32 lo, f32 hi, f32 x) {
    f32 t = m_saturate((x - lo) / (hi - lo));
    return t * t * (3.0f - 2.0f * t);
}
FN f32 m_sqrt(f32 a) { return sqrtf(a); }
FN f32 m_inversesqrt(f32 a) { return 1.0f / sqrtf(a); }
FN u32 m_popcount(u32 a) {
    a = a - ((a >> 1) & 0x55555555u);
    a = (a & 0x33333333u) + ((a >> 2) & 0x33333333u);
    return (((a + (a >> 4)) & 0x0f0f0f0fu) * 0x01010101u) >> 24;
}
FN i32 m_popcount(i32 a) { return i32(m_popcount(u32(a))); }
FN u32 m_reverse(u32 a) {
    u32 r = 0;
    for (int i = 0; i < 32; ++i) r |= ((a >> i) & 1u) << (31 - i);
    return r;
}
FN i32 m_reverse(i32 a) { return i32(m_reverse(u32(a))); }
FN u32 m_clz(u32 a) {
    u32 n = 0;
    while (n < 32 && !(a & (0x80000000u >> n))) ++n;
    return n;
}
FN i32 m_clz(i32 a) { return i32(m_clz(u32(a))); }
FN u32 m_ctz(u32 a) {
    u32 n = 0;
    while (n < 32 && !(a & (1u << n))) ++n;
    return n;
}
FN i32 m_ctz(i32 a) { return i32(m_ctz(u32(a))); }
FN u32 m_ftb(u32 a) { return a ? m_ctz(a) : 0xffffffffu; }
FN i32 m_ftb(i32 a) { return i32(m_ftb(u32(a))); }
FN u32 m_flb(u32 a) { return a ? 31u - m_clz(a) : 0xffffffffu; }
FN i32 m_flb(i32 a) { return i32(m_flb(u32(a < 0 ? ~a : a))); }
FN u32 m_extract(u32 e, u32 o, u32 n) {
    o = m_min(o, 32u);
    n = m_min(n, 32u - o);
    return n == 0 ? 0u : (e << (32u - o - n)) >> (32u - n);
}
FN i32 m_extract(i32 e, u32 o, u32 n) {
    o = m_min(o, 32u);
    n = m_min(n, 32u - o);
    return n == 0 ? 0 : i32(u32(e) << (32u - o - n)) >> (32u - n);
}
FN u32 m_insert(u32 e, u32 v, u32 o, u32 n) {
    o = m_min(o, 32u);
    n = m_min(n, 32u - o);
    if (n == 0) return e;
    u32 m = (n == 32u ? 0xffffffffu : (1u << n) - 1u) << o;
    return (e & ~m) | ((v << o) & m);
}
FN i32 m_insert(i32 e, i32 v, u32 o, u32 n) { return i32(m_insert(u32(e), u32(v), o, n)); }
FN bool m_isnan(f32 a) { return a != a; }
FN bool m_isinf(f32 a) { return fabsf(a) == bits<f32>(0x7f800000u); }

// ---- the same functions for vectors, a component at a time
#define MAP1(f)                                                                                                   \
    template <class T, int N> FN auto f(V<T, N> a) -> V<decltype(f(a.c[0])), N> {                                 \
        V<decltype(f(a.c[0])), N> r;                                                                              \
        for (int i = 0; i < N; ++i) r.c[i] = f(a.c[i]);                                                           \
        return r;                                                                                                 \
    }
#define MAP2(f)                                                                                                   \
    template <class T, class U, int N> FN auto f(V<T, N> a, V<U, N> b) -> V<decltype(f(a.c[0], b.c[0])), N> {     \
        V<decltype(f(a.c[0], b.c[0])), N> r;                                                                      \
        for (int i = 0; i < N; ++i) r.c[i] = f(a.c[i], b.c[i]);                                                   \
        return r;                                                                                                 \
    }
#define MAP3(f)                                                                                                   \
    template <class T, int N> FN V<T, N> f(V<T, N> a, V<T, N> b, V<T, N> c) {                                     \
        V<T, N> r;                                                                                                \
        for (int i = 0; i < N; ++i) r.c[i] = f(a.c[i], b.c[i], c.c[i]);                                           \
        return r;                                                                                                 \
    }
MAP1(neg) MAP1(bnot) MAP1(lnot) MAP1(to_i32) MAP1(to_u32) MAP1(to_f32) MAP1(to_bool) MAP1(m_abs)
MAP1(m_saturate) MAP1(m_cos) MAP1(m_sin) MAP1(m_tan) MAP1(m_cosh) MAP1(m_sinh) MAP1(m_tanh) MAP1(m_acos)
MAP1(m_asin) MAP1(m_atan) MAP1(m_asinh) MAP1(m_acosh) MAP1(m_atanh) MAP1(m_radians) MAP1(m_degrees)
MAP1(m_ceil) MAP1(m_floor) MAP1(m_round) MAP1(m_trunc) MAP1(m_fract) MAP1(m_exp) MAP1(m_exp2) MAP1(m_log)
MAP1(m_log2) MAP1(m_sign) MAP1(m_sqrt) MAP1(m_inversesqrt) MAP1(m_popcount) MAP1(m_reverse) MAP1(m_clz)
MAP1(m_ctz) MAP1(m_ftb) MAP1(m_flb) MAP1(m_isnan) MAP1(m_isinf)
MAP2(add) MAP2(sub) MAP2(mul) MAP2(div) MAP2(mod) MAP2(shl) MAP2(shr) MAP2(m_min) MAP2(m_max) MAP2(m_atan2)
MAP2(m_pow) MAP2(m_step) MAP2(m_ldexp) MAP2(land) MAP2(lor) MAP2(eq) MAP2(ne) MAP2(lt) MAP2(le) MAP2(gt)
MAP2(ge) MAP2(band) MAP2(bor) MAP2(bxor)
MAP3(m_clamp) MAP3(m_fma) MAP3(m_mix) MAP3(m_smoothstep)

template <class T, int N> FN V<T, N> mul(V<T, N> a, T b) {
    V<T, N> r;
    for (int i = 0; i < N; ++i) r.c[i] = mul(a.c[i], b);
    return r;
}
template <class T, int N> FN V<T, N> mul(T a, V<T, N> b) {
    V<T, N> r;
    for (int i = 0; i < N; ++i) r.c[i] = mul(a, b.c[i]);
    return r;
}
template <class T, int N> FN V<T, N> m_mix(V<T, N> a, V<T, N> b, T t) {
    V<T, N> r;
    for (int i = 0; i < N; ++i) r.c[i] = m_mix(a.c[i], b.c[i], t);
    return r;
}
template <int N, class T> FN V<T, N> splat(T a) {
    V<T, N> r;
    for (int i = 0; i < N; ++i) r.c[i] = a;
    return r;
}
template <class T, int N> FN V<T, N> sel(V<bool, N> k, V<T, N> a, V<T, N> b) {
    V<T, N> r;
    for (int i = 0; i < N; ++i) r.c[i] = k.c[i] ? a.c[i] : b.c[i];
    return r;
}
template <class T> FN T sel(bool k, T a, T b) { return k ? a : b; }
template <class T, int N> FN T m_dot(V<T, N> a, V<T, N> b) {
    T s = mul(a.c[0], b.c[0]);
    for (int i = 1; i < N; ++i) s = add(s, mul(a.c[i], b.c[i]));
    return s;
}
template <int N> FN bool m_all(V<bool, N> a) {
    bool r = true;
    for (int i = 0; i < N; ++i) r = r && a.c[i];
    return r;
}
FN bool m_all(bool a) { return a; }
template <int N> FN bool m_any(V<bool, N> a) {
    bool r = false;
    for (int i = 0; i < N; ++i) r = r || a.c[i];
    return r;
}
FN bool m_any(bool a) { return a; }
FN f32 m_length(f32 a) { return fabsf(a); }
template <int N> FN f32 m_length(V<f32, N> a) { return sqrtf(m_dot(a, a)); }
FN f32 m_distance(f32 a, f32 b) { return fabsf(a - b); }
template <int N> FN f32 m_distance(V<f32, N> a, V<f32, N> b) { return m_length(sub(a, b)); }
template <int N> FN V<f32, N> m_normalize(V<f32, N> a) { return mul(a, 1.0f / m_length(a)); }
FN V<f32, 3> m_cross(V<f32, 3> a, V<f32, 3> b) {
    return V<f32, 3>{
        {a.c[1] * b.c[2] - a.c[2] * b.c[1], a.c[2] * b.c[0] - a.c[0] * b.c[2], a.c[0] * b.c[1] - a.c[1] * b.c[0]}};
}
template <int N> FN V<f32, N> m_reflect(V<f32, N> e, V<f32, N> n) { return sub(e, mul(n, 2.0f * m_dot(n, e))); }
template <int N> FN V<f32, N> m_faceforward(V<f32, N> a, V<f32, N> b, V<f32, N> c) {
    return m_dot(b, c) < 0.0f ? a : neg(a);
}
template <int C, int R> FN V<f32, R> mul(M<C, R> m, V<f32, C> v) {
    V<f32, R> r = mul(m.c[0], v.c[0]);
    for (int i = 1; i < C; ++i) r = add(r, mul(m.c[i], v.c[i]));
    return r;
}
template <int C, int R> FN V<f32, C> mul(V<f32, R> v, M<C, R> m) {
    V<f32, C> r;
    for (int i = 0; i < C; ++i) r.c[i] = m_dot(v, m.c[i]);
    return r;
}
template <int K, int C, int R> FN M<K, R> mul(M<C, R> a, M<K, C> b) {
    M<K, R> r;
    for (int i = 0; i < K; ++i) r.c[i] = mul(a, b.c[i]);
    return r;
}
template <int C, int R> FN M<C, R> mul(M<C, R> a, f32 b) {
    for (int i = 0; i < C; ++i) a.c[i] = mul(a.c[i], b);
    return a;
}
template <int C, int R> FN M<C, R> mul(f32 b, M<C, R> a) { return mul(a, b); }
template <int C, int R> FN M<C, R> add(M<C, R> a, M<C, R> b) {
    for (int i = 0; i < C; ++i) a.c[i] = add(a.c[i], b.c[i]);
    return a;
}
template <int C, int R> FN M<C, R> sub(M<C, R> a, M<C, R> b) {
    for (int i = 0; i < C; ++i) a.c[i] = sub(a.c[i], b.c[i]);
    return a;
}
template <int C, int R> FN M<R, C> m_transpose(M<C, R> a) {
    M<R, C> r;
    for (int i = 0; i < C; ++i)
        for (int j = 0; j < R; ++j) r.c[j].c[i] = a.c[i].c[j];
    return r;
}

template <class T, int N> FN V<T, N> m_extract(V<T, N> x, u32 offset, u32 count) {
    for (int i = 0; i < N; ++i) x.c[i] = m_extract(x.c[i], offset, count);
    return x;
}
template <class T, int N> FN V<T, N> m_insert(V<T, N> x, V<T, N> y, u32 offset, u32 count) {
    for (int i = 0; i < N; ++i) x.c[i] = m_insert(x.c[i], y.c[i], offset, count);
    return x;
}

template <int N> FN V<f32, N> m_refract(V<f32, N> e, V<f32, N> n, f32 ratio) {
    f32 d = m_dot(n, e);
    f32 k = 1 - ratio * ratio * (1 - d * d);
    if (k < 0) return {};
    return sub(mul(e, ratio), mul(n, ratio * d + sqrtf(k)));
}

template <int N> FN f32 m_determinant(M<N, N> m) {
    if constexpr (N == 2) {
        return m.c[0].c[0] * m.c[1].c[1] - m.c[1].c[0] * m.c[0].c[1];
    } else {
        f32 sum = 0;
        for (int i = 0; i < N; ++i) {
            M<N - 1, N - 1> minor;
            for (int c = 0; c < N - 1; ++c)
                for (int r = 0; r < N - 1; ++r) minor.c[c].c[r] = m.c[c + (c >= i)].c[r + 1];
            sum += (i % 2 ? -1 : 1) * m.c[i].c[0] * m_determinant(minor);
        }
        return sum;
    }
}

template <class R> FN R m_modf(f32 x) {
    R r;
    r.m0 = modff(x, &r.m1);
    return r;
}
template <class R> FN R m_frexp(f32 x) {
    R r;
    r.m0 = frexpf(x, &r.m1);
    return r;
}
template <class R, int N> FN R m_modf(V<f32, N> x) {
    R r;
    for (int i = 0; i < N; ++i) r.m0.c[i] = modff(x.c[i], &r.m1.c[i]);
    return r;
}
template <class R, int N> FN R m_frexp(V<f32, N> x) {
    R r;
    for (int i = 0; i < N; ++i) r.m0.c[i] = frexpf(x.c[i], &r.m1.c[i]);
    return r;
}

// IEEE 754 binary16 has 10 fraction bits and a bias of 15. Round to nearest,
// ties to even, including the transition from subnormal to normal.
FN u32 half_bits(f32 x) {
    u32 b = bits<u32>(x);
    u32 sign = (b >> 16) & 0x8000u;
    u32 mag = b & 0x7fffffffu;
    if (mag > 0x7f800000u) return sign | 0x7e00u;
    if (mag >= 0x47800000u) return sign | 0x7c00u;
    if (mag < 0x38800000u) return sign | u32(rintf(ldexpf(fabsf(x), 24)));
    return sign | ((mag - 0x38000000u + 0xfffu + ((mag >> 13) & 1)) >> 13);
}
FN f32 half_value(u32 h) {
    u32 e = (h >> 10) & 31, f = h & 1023, sign = (h & 0x8000u) << 16;
    if (e == 0) return bits<f32>(sign | bits<u32>(ldexpf(f32(f), -24)));
    return bits<f32>(sign | ((e == 31 ? 255 : e + 112) << 23) | (f << 13));
}
FN f32 m_quantizetof16(f32 x) { return half_value(half_bits(x)); }
MAP1(m_quantizetof16)
FN u32 m_pack2x16float(V<f32, 2> x) { return half_bits(x.c[0]) | (half_bits(x.c[1]) << 16); }
FN V<f32, 2> m_unpack2x16float(u32 x) { return {{half_value(x), half_value(x >> 16)}}; }

template <int N, bool Signed> FN u32 pack_norm(V<f32, N> x) {
    constexpr int width = 32 / N;
    constexpr u32 mask = (1u << width) - 1;
    constexpr f32 scale = Signed ? mask >> 1 : mask;
    u32 result = 0;
    for (int i = 0; i < N; ++i) {
        f32 v = m_clamp(x.c[i], Signed ? -1.0f : 0.0f, 1.0f);
        result |= (u32(i32(floorf(0.5f + scale * v))) & mask) << (width * i);
    }
    return result;
}
template <int N, bool Signed> FN V<f32, N> unpack_norm(u32 x) {
    constexpr int width = 32 / N;
    constexpr u32 mask = (1u << width) - 1;
    V<f32, N> result;
    for (int i = 0; i < N; ++i)
        result.c[i] = Signed ? m_max(-1.0f, f32(m_extract(i32(x), i * width, width)) / (mask >> 1))
                             : f32(m_extract(x, i * width, width)) / mask;
    return result;
}
FN u32 m_pack4x8unorm(V<f32, 4> x) { return pack_norm<4, false>(x); }
FN u32 m_pack4x8snorm(V<f32, 4> x) { return pack_norm<4, true>(x); }
FN u32 m_pack2x16unorm(V<f32, 2> x) { return pack_norm<2, false>(x); }
FN u32 m_pack2x16snorm(V<f32, 2> x) { return pack_norm<2, true>(x); }
FN V<f32, 4> m_unpack4x8unorm(u32 x) { return unpack_norm<4, false>(x); }
FN V<f32, 4> m_unpack4x8snorm(u32 x) { return unpack_norm<4, true>(x); }
FN V<f32, 2> m_unpack2x16unorm(u32 x) { return unpack_norm<2, false>(x); }
FN V<f32, 2> m_unpack2x16snorm(u32 x) { return unpack_norm<2, true>(x); }
template <class T> FN u32 pack_bytes(V<T, 4> x) {
    u32 result = 0;
    for (int i = 0; i < 4; ++i) result |= (u32(x.c[i]) & 255u) << (i * 8);
    return result;
}
FN u32 m_pack4xi8(V<i32, 4> x) { return pack_bytes(x); }
FN u32 m_pack4xu8(V<u32, 4> x) { return pack_bytes(x); }
FN u32 m_pack4xi8clamp(V<i32, 4> x) { return pack_bytes(m_clamp(x, splat<4>(-128), splat<4>(127))); }
FN u32 m_pack4xu8clamp(V<u32, 4> x) { return pack_bytes(m_min(x, splat<4>(255u))); }
FN V<u32, 4> m_unpack4xu8(u32 x) { return {{x & 255, (x >> 8) & 255, (x >> 16) & 255, x >> 24}}; }
FN V<i32, 4> m_unpack4xi8(u32 x) {
    V<i32, 4> r;
    for (int i = 0; i < 4; ++i) r.c[i] = m_extract(i32(x), i * 8, 8);
    return r;
}
FN u32 m_dot4u8packed(u32 x, u32 y) { return m_dot(m_unpack4xu8(x), m_unpack4xu8(y)); }
FN i32 m_dot4i8packed(u32 x, u32 y) { return m_dot(m_unpack4xi8(x), m_unpack4xi8(y)); }

// The finite bound prevents a C++ compiler from assuming that an endless
// WGSL loop cannot occur. Unsigned wrap marks the end of 2^64 iterations.
struct Rounds {
    u64 count = 0;
    FN bool next() { return ++count != 0; }
};

#ifdef __CUDACC_RTC__
FN void sync_group() { __syncthreads(); }
FN u32 local_index() { return threadIdx.x; }
FN V<u32, 3> block_id() { return {{blockIdx.x, blockIdx.y, blockIdx.z}}; }
FN V<u32, 3> grid_size() { return {{gridDim.x, gridDim.y, gridDim.z}}; }
#endif
FN V<u32, 3> local_id(u32 i, V<u32, 3> size) {
    return {{i % size.c[0], i / size.c[0] % size.c[1], i / size.c[0] / size.c[1]}};
}

// Locations carry a copy of the binding and of every index. Copying a
// location never exposes the address or converts an Input to an Output.
template <class B> class Location {
    B binding;
    Place p;

  public:
    FN Location(B b, Place p) : binding(b), p(p) {}
    FN Location member(u32 offset) const { return {binding, field(p, offset)}; }
    FN Location item(u32 i, u32 stride, u64 count) const { return {binding, element(p, i, count, stride)}; }
    FN Location item(u32 i, u32 stride) const { return item(i, stride, binding.len(p, stride)); }
    FN u32 length(u32 stride) const { return u32(binding.len(p, stride)); }
    template <class T> FN T get() const { return Mem<T>::get(binding, p); }
    template <class T> FN void put(T v) const { Mem<T>::put(binding, p, v); }
    template <class T> FN T atomic(Op op, T v = 0) const { return binding.template atomic<T>(p, op, v); }
    template <class R, class T> FN R compare(T v, T c) const { return binding.template compare<R>(p, v, c); }
};
template <class B> FN Location<B> location(B b) { return {b, base()}; }

template <class T, int N> FN void append(V<T, N>& r, int& i, T v) { r.c[i++] = v; }
template <class T, int N, int K> FN void append(V<T, N>& r, int& i, V<T, K> v) {
    for (int j = 0; j < K; ++j) append(r, i, v.c[j]);
}
template <class R, class... Args> FN R vector(Args... args) {
    R r;
    int i = 0;
    (append(r, i, args), ...);
    return r;
}
