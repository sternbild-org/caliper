// Each kind of access with an index that is certainly out of range. The result is defined by the bounds rule:
// a load from a buffer gives zero, a store has no effect, and an index into a variable of a function moves to the last element.
struct Item { a: vec3<f32>, b: u32, c: array<u32, 3> }
struct Wide { m: mat3x3<f32>, v: vec2<f32>, c: array<u32, 3> }
@group(0) @binding(0) var<storage, read> input: array<u32>;
@group(0) @binding(1) var<storage, read> items: array<Item>;
@group(0) @binding(2) var<storage, read_write> out: array<u32>;
@group(0) @binding(3) var<storage, read_write> marks: array<atomic<u32>>;
@group(0) @binding(4) var<uniform> table: array<vec4<u32>, 4>;
@group(0) @binding(5) var<storage, read_write> wides: array<Wide>;

fn beyond(i: u32, n: u32) -> u32 {
  switch (i % 8u) {
    case 0u: { return n; }
    case 1u: { return n + 1u; }
    case 2u: { return n + i; }
    case 3u: { return 0x3fffffffu; }
    case 4u: { return 0x40000000u + i; }
    case 5u: { return 0x80000000u; }
    case 6u: { return 0xffffffffu; }
    default: { return 0xffffffffu / 4u + 1u; }
  }
}

@compute @workgroup_size(64)
fn load_input(@builtin(global_invocation_id) id: vec3<u32>) {
  if (id.x >= arrayLength(&out)) { return; }
  out[id.x] = 7u + input[beyond(id.x, arrayLength(&input))];
}

@compute @workgroup_size(64)
fn load_member(@builtin(global_invocation_id) id: vec3<u32>) {
  if (id.x >= arrayLength(&out)) { return; }
  let item = items[beyond(id.x, arrayLength(&items))];
  let one = items[0].c[3u + id.x];
  out[id.x] = 7u + item.b + item.c[id.x % 3u] + bitcast<u32>(item.a.y) + one;
}

@compute @workgroup_size(64)
fn load_uniform(@builtin(global_invocation_id) id: vec3<u32>) {
  if (id.x >= arrayLength(&out)) { return; }
  out[id.x] = 7u + table[4u + beyond(id.x, 0u) % 1024u].y;
}

@compute @workgroup_size(64)
fn store_output(@builtin(global_invocation_id) id: vec3<u32>) {
  out[beyond(id.x, arrayLength(&out))] = 0xdeadbeefu;
}

@compute @workgroup_size(64)
fn atomic_output(@builtin(global_invocation_id) id: vec3<u32>) {
  let old = atomicAdd(&marks[beyond(id.x, arrayLength(&marks))], 3u);
  if (id.x < arrayLength(&out)) { out[id.x] = 7u + old; }
}

@compute @workgroup_size(64)
fn atomic_exchange(@builtin(global_invocation_id) id: vec3<u32>) {
  let i = beyond(id.x, arrayLength(&marks));
  atomicStore(&marks[i], 5u);
  let old = atomicLoad(&marks[i]) + atomicExchange(&marks[i], 6u) + atomicMax(&marks[i], 9u);
  let result = atomicCompareExchangeWeak(&marks[i], 0u, 8u);
  if (id.x < arrayLength(&out)) { out[id.x] = 7u + old + result.old_value + u32(result.exchanged); }
}

@compute @workgroup_size(64)
fn store_item(@builtin(global_invocation_id) id: vec3<u32>) {
  let i = beyond(id.x, arrayLength(&wides));
  var wide = wides[i];
  if (id.x < arrayLength(&out)) { out[id.x] = 7u + bitcast<u32>(wide.m[id.x % 3u].z) + bitcast<u32>(wide.v.y) + wide.c[id.x % 3u]; }
  wide.m[1] = vec3<f32>(5.0);
  wide.v = vec2<f32>(6.0);
  wide.c[2] = 9u;
  wides[i] = wide;
}

@compute @workgroup_size(64)
fn local_array(@builtin(global_invocation_id) id: vec3<u32>) {
  if (id.x >= arrayLength(&out)) { return; }
  var a = array<u32, 5>(10u, 11u, 12u, 13u, 14u);
  var v = vec4<u32>(20u, 21u, 22u, 23u);
  a[5u + id.x % 9u] = 15u + id.x;
  v[4u + id.x % 3u] = 24u + id.x;
  out[id.x] = a[5u + id.x] * 1000u + a[0] + a[4] + v[4u + id.x] + v[0];
}
