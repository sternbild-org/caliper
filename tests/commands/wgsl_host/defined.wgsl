// Each entry writes the words of its case in expected.json. The index of the
// invocation keeps an operation out of the constant evaluator of WGSL.
@group(0) @binding(0) var<storage, read_write> out: array<u32>;

@compute @workgroup_size(1)
fn integers(@builtin(local_invocation_index) zero: u32) {
    let z = i32(zero);
    let low = bitcast<i32>(zero | 0x80000000u);
    let high = ~low;
    out[0] = 7u / zero;
    out[1] = 7u % zero;
    out[2] = u32(-5 / z);
    out[3] = u32(-5 % z);
    out[4] = u32(low / -1);
    out[5] = u32(low % -1);
    out[6] = u32(high + 1);
    out[7] = u32(low - 1);
    out[8] = u32(low * 2);
    out[9] = u32(-low);
    out[10] = u32(abs(low));
    out[11] = 7u << (zero + 33u);
    out[12] = u32(low >> (zero + 63u));
    out[13] = u32(firstTrailingBit(z));
    out[14] = firstLeadingBit(zero);
    out[15] = extractBits(~zero, zero + 36u, 6u);
    out[16] = insertBits(9u, 3u, 31u, zero + 40u);
    out[17] = u32(extractBits(low, 31u, zero + 9u));
    out[18] = insertBits(0u, 7u, zero, 32u);
    out[19] = firstLeadingBit(~zero) + countOneBits(~zero);
    out[20] = countLeadingZeros(zero) + countTrailingZeros(zero) + 100u * countTrailingZeros(zero + 5u);
    out[21] = reverseBits(zero + 0x12345678u);
    let v = vec2<u32>(zero, 16u);
    let w = extractBits(insertBits(v, ~v, 2u, zero + 40u), 1u, 3u);
    out[22] = w.x + 10u * w.y;
    out[23] = u32(firstLeadingBit(-2 - z));
    out[24] = u32(-7 / (z + 2)) + 10u * u32(-7 % (z + 2));
    out[25] = dot(vec3<u32>(vec3<i32>(low, 3, -2)), vec3<u32>(vec3<i32>(2, 5, 7)));
    out[26] = insertBits(~zero, 0u, zero + 31u, zero);
    out[27] = u32(extractBits(~z, zero + 40u, 1u)) + 2u * u32(extractBits(~z, 3u, zero));
}

@compute @workgroup_size(1)
fn comparisons(@builtin(local_invocation_index) zero: u32) {
    let a = vec3<f32>(f32(zero), 1.0, 2.0);
    let b = vec3<f32>(1.0);
    let ones = vec3<u32>(1u, 10u, 100u);
    let none = vec3<u32>(0u);
    out[0] = dot(select(none, ones, a < b), vec3<u32>(1u));
    out[1] = dot(select(none, ones, a <= b), vec3<u32>(1u));
    out[2] = dot(select(none, ones, a > b), vec3<u32>(1u));
    out[3] = dot(select(none, ones, a >= b), vec3<u32>(1u));
    out[4] = dot(select(none, ones, a == b), vec3<u32>(1u));
    out[5] = dot(select(none, ones, a != b), vec3<u32>(1u));
    let mask = vec3<bool>(true, false, zero == 0u);
    out[6] = dot(select(none, ones, mask & (a < b)), vec3<u32>(1u));
    out[7] = dot(select(none, ones, mask | (a == b)), vec3<u32>(1u));
    out[8] = dot(select(none, ones, !mask), vec3<u32>(1u));
    out[9] = u32(all(mask)) + 2u * u32(any(mask)) + 4u * u32(all(vec3<i32>(-1) < vec3<i32>(i32(zero)))) +
        8u * u32(all(ones > vec3<u32>(1u))) + 16u * u32(any(ones < vec3<u32>(2u)));
    let bits = (vec2<u32>(6u, 5u) & vec2<u32>(3u, 12u)) | (vec2<u32>(16u) ^ vec2<u32>(zero, 48u));
    out[10] = bits.x + 1000u * bits.y;
}

@compute @workgroup_size(1)
fn scalars(@builtin(local_invocation_index) zero: u32) {
    let z = i32(zero);
    let f = f32(zero) + 7.0;
    let yes = zero == 0u;
    let no = zero == 1u;
    out[0] = u32(f / 2.0 * 10.0);
    out[1] = u32((z - 3) << (zero + 2u));
    out[2] = (zero + 0x80000000u) >> (zero + 4u);
    out[3] = u32((z + 6) & 3 | 8) + 100u * u32((z + 6) ^ 3);
    out[4] = u32(yes == no) + 2u * u32(yes != no) + 4u * u32(yes && no) + 8u * u32(yes || no);
    out[5] = u32(i32(yes)) + 10u * u32(i32(z + 3)) + 100u * u32(zero + 4u);
    out[6] = u32(f32(f)) + 10u * u32(bool(z)) + 100u * u32(bool(zero + 2u)) + 1000u * u32(bool(yes));
    out[7] = abs(zero + 5u) + 100u * max(zero + 3u, 9u);
    out[8] = u32(sign(z - 4) + 10 * sign(z) + 100 * sign(z + 4));
    out[9] = u32(countOneBits(z - 1) + 100 * countLeadingZeros(z + 1) + 10000 * countTrailingZeros(z + 8));
    out[10] = u32(reverseBits(z + 1));
    out[11] = u32(insertBits(z, -1, zero + 4u, 8u));
    out[12] = u32(insertBits(z, -1, 0u, zero + 32u));
    out[13] = u32(distance(f, 10.0));
    out[14] = u32(clamp(z - 7, -3, 3));
    out[15] = clamp(zero + 9u, 2u, 5u);
}

@compute @workgroup_size(1)
fn conversions(@builtin(local_invocation_index) zero: u32) {
    let big = f32(zero) + 1e30;
    out[0] = u32(i32(big));
    out[1] = u32(i32(-big));
    out[2] = u32(big);
    out[3] = u32(-big);
    out[4] = u32(i32(f32(zero) - 2.75));
    let halves = vec4<f32>(0.5, 1.5, 2.5, -3.5) + f32(zero);
    let r = vec4<u32>(vec4<i32>(round(halves)));
    out[5] = r.x;
    out[6] = r.y;
    out[7] = r.z;
    out[8] = r.w;
    out[9] = bitcast<u32>(f32(zero + 16777217u));
    out[10] = bitcast<u32>(vec2<f32>(vec2<bool>(zero == 0u, zero == 1u)).x);
    out[11] = u32(all(vec2<bool>(halves.xy)));
}

// The words that WGSL defines and that Metal gets wrong. The signed dot product
// of Naga uses the signed arithmetic of Metal, where an overflow is undefined.
// Apple's compiler gives 0 for an empty insertion at bit 32 of a known offset.
// The program `integers` holds forms that Metal gets right.
@compute @workgroup_size(1)
fn wrong_on_metal(@builtin(local_invocation_index) zero: u32) {
    let low = bitcast<i32>(zero | 0x80000000u);
    out[0] = u32(abs(low));
    out[1] = u32(dot(vec3<i32>(low, 3, -2), vec3<i32>(2, 5, 7)));
    out[2] = insertBits(~zero, 0u, zero + 40u, 1u);
}

// WGSL leaves these words open. Its section Floating Point Conversion says: "If
// X is a NaN, the result is an indeterminate value in T." An implementation may
// also assume that no NaN occurs. The CUDA form gives the results of IEEE 754,
// and zero for a conversion.
@compute @workgroup_size(1)
fn not_a_number(@builtin(local_invocation_index) zero: u32) {
    let nan = bitcast<f32>(0x7fc00000u + zero);
    out[0] = u32(i32(nan));
    out[1] = u32(nan);
    out[2] = u32(nan == nan) + 2u * u32(nan != nan) + 4u * u32(nan < 1.0) + 8u * u32(!(nan >= 1.0));
}

fn put(i: u32, v: vec2<f32>) {
    let n = bitcast<vec2<u32>>(v);
    out[2u * i] = n.x;
    out[2u * i + 1u] = n.y;
}

@compute @workgroup_size(1)
fn functions(@builtin(local_invocation_index) zero: u32) {
    let v = vec2<f32>(0.3, 0.7) + f32(zero);
    let w = vec2<f32>(1.3, 2.1) + f32(zero);
    put(0u, acos(v));
    put(1u, asin(v));
    put(2u, atan(w));
    put(3u, atanh(v));
    put(4u, cos(w));
    put(5u, sin(w));
    put(6u, tan(v));
    put(7u, cosh(w));
    put(8u, sinh(w));
    put(9u, tanh(v));
    put(10u, asinh(w));
    put(11u, acosh(w));
    put(12u, atan2(-v, w));
    put(13u, exp(v));
    put(14u, exp2(w));
    put(15u, log(w));
    put(16u, log2(w));
    put(17u, pow(w, v));
    put(18u, sqrt(w));
    put(19u, inverseSqrt(w));
    put(20u, degrees(v));
    put(21u, radians(w * 50.0));
    put(22u, mix(v, w, 0.25));
    put(23u, mix(v, w, v.yx));
    put(24u, smoothstep(vec2<f32>(0.1), vec2<f32>(0.9), v));
    put(25u, fma(v, w, v));
    put(26u, -w % vec2<f32>(0.4, 0.9));
    put(27u, fract(-w));
    put(28u, saturate(w - 1.6));
    put(29u, clamp(w, v, vec2<f32>(1.6)));
    put(30u, ceil(w) + floor(-w) + trunc(-w));
    put(31u, sign(v - 0.5) + step(v, vec2<f32>(0.5)));
    put(32u, min(v, vec2<f32>(0.6)) + max(v, vec2<f32>(0.4)));
    put(33u, ldexp(v, vec2<i32>(3, -1)) + abs(-w));
    let parts = modf(-w);
    put(34u, parts.fract * 0.5 + parts.whole);
    let split = frexp(w * 8.0);
    put(35u, split.fract + vec2<f32>(split.exp));
    put(36u, vec2<f32>(modf(w.y).fract, frexp(w.y).fract));
}

@compute @workgroup_size(1)
fn vectors(@builtin(local_invocation_index) zero: u32) {
    let z = f32(zero);
    let a = vec3<f32>(1.0, 2.0, 3.0) + z;
    let b = vec3<f32>(3.0, 1.0, -4.0) + z;
    put(0u, vec2<f32>(length(b), distance(a, vec3<f32>(1.0, 5.0, 7.0))));
    put(1u, vec2<f32>(dot(a, b), length(-z - 2.0)));
    let c = cross(a, b);
    put(2u, c.xy);
    put(3u, vec2<f32>(c.z, normalize(a).y));
    let normal = vec3<f32>(z, 1.0, z);
    let bounce = reflect(vec3<f32>(0.6, -0.8, z), normal);
    put(4u, bounce.xy);
    let through = refract(vec3<f32>(0.6, -0.8, z), normal, 0.5);
    put(5u, through.xy);
    put(6u, refract(vec3<f32>(0.8, -0.6, z), normal, 2.0).xy);
    put(7u, faceForward(a, b, a).xy);
    put(8u, faceForward(a, -b, a).yz);
    let scaled = 0.5 * b + b * 2.0;
    put(9u, scaled.xz);
    put(10u, faceForward(a, normal.xzz, normal).xy);
    put(11u, vec4<f32>(a.xy, b.xy).yz);
}

@compute @workgroup_size(1)
fn packs(@builtin(local_invocation_index) zero: u32) {
    let v = vec4<f32>(0.5, 2.0, -0.25, -2.0) + f32(zero);
    out[0] = pack4x8snorm(v);
    out[1] = pack4x8unorm(v);
    out[2] = pack2x16snorm(v.xw);
    out[3] = pack2x16unorm(v.xy);
    let s = unpack4x8snorm(zero + 0x80817f40u);
    out[4] = u32(all(abs(s - vec4<f32>(64.0 / 127.0, 1.0, -1.0, -1.0)) < vec4<f32>(1e-6)));
    let u = unpack4x8unorm(zero + 0x80ff0040u);
    out[5] = u32(all(abs(u - vec4<f32>(64.0 / 255.0, 0.0, 1.0, 128.0 / 255.0)) < vec4<f32>(1e-6)));
    out[6] = u32(all(abs(unpack2x16snorm(zero + 0x80007fffu) - vec2<f32>(1.0, -1.0)) < vec2<f32>(1e-6)));
    out[7] = u32(all(abs(unpack2x16unorm(zero + 0x8000ffffu) - vec2<f32>(1.0, 32768.0 / 65535.0)) < vec2<f32>(1e-6)));
    let bytes = vec4<i32>(2, -2, 300, -129) + i32(zero);
    out[8] = pack4xI8(bytes);
    out[9] = pack4xI8Clamp(bytes);
    out[10] = pack4xU8(vec4<u32>(bytes));
    out[11] = pack4xU8Clamp(vec4<u32>(2u, 300u, 255u, 256u) + zero);
    out[12] = u32(dot4I8Packed(out[8], 0x01020304u));
    out[13] = dot4U8Packed(out[10], 0x01020304u);
    let i = unpack4xI8(out[9]);
    out[14] = u32(i.x + i.y * 3 + i.z * 5 + i.w * 7);
    let n = unpack4xU8(out[9]);
    out[15] = n.x + n.y * 3u + n.z * 5u + n.w * 7u;
    // Each value is an exact half after the scale, and WGSL rounds it up. An instruction of a device
    // can give the even number, which is another result for each value but 0.5.
    let f = f32(zero);
    out[16] = pack4x8snorm(vec4<f32>(0.035433073, 0.996063, -0.5, 0.5) + f);
    out[17] = pack2x16snorm(vec2<f32>(0.007827998, -0.5) + f);
    out[18] = pack4x8unorm(vec4<f32>(0.0019607844, 0.009803922, 0.99803925, 0.5) + f);
    out[19] = pack2x16unorm(vec2<f32>(0.0019607844, 0.9999924) + f);
}

struct Record { v: vec3<u32>, x: u32, a: array<vec3<u32>, 2> }
@group(0) @binding(1) var<storage, read_write> records: array<Record>;
@group(0) @binding(2) var<storage, read_write> matrices: array<mat2x3<f32>>;

@compute @workgroup_size(1)
fn layouts(@builtin(local_invocation_index) i: u32) {
    let v = vec3<u32>(i + 1u, 2u, 3u);
    records[i + 1u] = Record(v, 4u, array<vec3<u32>, 2>(v.yzx, v.zxy));
    let r = records[i + 1u];
    out[0] = r.v.y + 10u * r.x + 100u * r.a[i + 1u].z;
    matrices[i + 1u] = mat2x3<f32>(vec3<f32>(v), vec3<f32>(v.zzx));
    out[1] = arrayLength(&records) + 10u * arrayLength(&matrices);
}

@compute @workgroup_size(1)
fn algebra(@builtin(local_invocation_index) i: u32) {
    let one = f32(i + 1u);
    let m = mat2x3<f32>(vec3<f32>(one, 2.0, 3.0), vec3<f32>(4.0, 5.0, 6.0));
    let t = transpose(m);
    let square = t * m;
    out[0] = u32(dot(square[0], vec2<f32>(1000.0, 1.0))) + 100000u * u32(square[1][1]);
    out[1] = u32((m * vec2<f32>(one, 10.0)).z) + 1000u * u32(dot(m[0] * m, vec2<f32>(10.0, 1.0)));
    let sum = m + m * 2.0 - 0.5 * m;
    out[2] = u32(sum[0].x * 2.0) + 100u * u32(sum[1].z);
    var local = mat2x2<f32>(2.0, 1.0, 4.0, 3.0);
    out[3] = u32(round(determinant(local)));
    local[i + 9u][i + 9u] = 7.0;
    out[4] = u32(round(determinant(local)));
    out[5] = u32(round(determinant(mat3x3<f32>(2.0, 0.0, 1.0, one, 3.0, 2.0, 1.0, 1.0, 4.0))));
    let wide = mat4x4<f32>(2.0, 1.0, 0.0, 0.0, 0.0, one, 3.0, 0.0, 0.0, 0.0, 4.0, 1.0, 5.0, 0.0, 0.0, 1.0);
    out[6] = u32(i32(round(determinant(wide))));
}

var<private> calls: u32 = 2u;
var<private> unset: array<vec2<u32>, 3>;
fn increment(p: ptr<function, u32>) {
    *p += calls;
    calls += 1u;
}

fn root(n: u32) -> u32 {
    for (var i = 0u; ; i++) {
        if i * i >= n { return i; }
    }
    return 0u;
}

@compute @workgroup_size(1)
fn control_flow(@builtin(local_invocation_index) zero: u32) {
    var x: u32;
    var i: u32;
    loop {
        switch i {
            case 0u, 1u: { increment(&x); }
            case 2u: { continue; }
            default: { x += 10u; }
        }
        continuing { i += 1u; break if i == 4u; }
    }
    out[0] = x;
    out[1] = calls;
    // The continuing block reads the value step of the body.
    var sum = 0u;
    i = zero;
    loop {
        let step = i * 2u + 1u;
        if i == 1u { continue; }
        sum += step;
        continuing { i += step; break if step > 20u; }
    }
    out[2] = sum;
    out[3] = i;
    out[4] = root(zero + 17u);
    // A variable of a loop body starts with zero in each round.
    for (var k = 0u; k < 3u; k++) {
        var fresh: u32;
        fresh += k + 1u;
        out[5] = fresh;
    }
    out[6] = unset[zero + 2u].y;
}

@group(0) @binding(1) var<storage, read_write> counter: atomic<i32>;
@compute @workgroup_size(1)
fn atoms() {
    atomicStore(&counter, -4);
    out[0] = u32(atomicLoad(&counter));
    out[1] = u32(atomicAdd(&counter, 9));
    out[2] = u32(atomicSub(&counter, 2));
    out[3] = u32(atomicMax(&counter, 7));
    out[4] = u32(atomicMin(&counter, 5));
    out[5] = u32(atomicAnd(&counter, 3));
    out[6] = u32(atomicOr(&counter, 9));
    out[7] = u32(atomicXor(&counter, 3));
    out[8] = u32(atomicExchange(&counter, 6));
    let r = atomicCompareExchangeWeak(&counter, 6, 11);
    out[9] = u32(r.old_value);
    out[10] = u32(r.exchanged);
    let q = atomicCompareExchangeWeak(&counter, 6, 0);
    out[11] = u32(q.old_value);
    out[12] = u32(q.exchanged);
}

var<workgroup> sum: atomic<u32>;
var<workgroup> peak: atomic<i32>;
var<workgroup> shared_value: u32;
var<workgroup> slots: array<vec2<u32>, 256>;

@compute @workgroup_size(2, 4, 8)
fn positions(@builtin(local_invocation_index) i: u32, @builtin(local_invocation_id) local: vec3<u32>) {
    out[i] = local.x + 10u * local.y + 100u * local.z;
}

struct IDs {
    @builtin(local_invocation_index) i: u32,
    @builtin(local_invocation_id) local: vec3<u32>,
    @builtin(global_invocation_id) id: vec3<u32>,
    @builtin(workgroup_id) group: vec3<u32>,
    @builtin(num_workgroups) grid: vec3<u32>,
}

// CUDA limits a block to 64 threads on its third axis. One axis of the block
// carries all 256 invocations, thus this size is valid.
@compute @workgroup_size(1, 2, 128)
fn groups(ids: IDs) {
    slots[ids.i].y += ids.i + 1u;
    atomicAdd(&sum, 1u);
    atomicMax(&peak, i32(ids.i));
    workgroupBarrier();
    if ids.i == 0u { shared_value = atomicLoad(&sum) + u32(atomicLoad(&peak)); }
    let n = workgroupUniformLoad(&shared_value);
    storageBarrier();
    if ids.local.z == 127u && ids.local.y == 1u {
        // Three different axis lengths show an exchange of two axes.
        let at = ids.group.x + ids.grid.x * (ids.group.y + ids.grid.y * ids.group.z);
        let count = ids.grid.x * ids.grid.y * ids.grid.z;
        let grid = ids.grid.x + 10u * ids.grid.y + 100u * ids.grid.z;
        out[at] = ids.id.z + 1000u * (ids.id.y + 10u * (ids.id.x + 10u * grid));
        out[at + count] = n;
        out[at + 2u * count] = slots[255u - ids.i].y + slots[ids.i - 1u].y;
    }
}

var<workgroup> mirrored: array<u32, 8>;

// Each device of the suites has this workgroup size, thus Vulkan runs it too. An invocation adds
// to a word that starts at zero in each workgroup and reads the word of another invocation.
@compute @workgroup_size(8)
fn mirror(@builtin(global_invocation_id) id: vec3<u32>, @builtin(local_invocation_index) i: u32) {
    mirrored[i] += id.x + 1u;
    workgroupBarrier();
    out[id.x] = mirrored[7u - i];
}
