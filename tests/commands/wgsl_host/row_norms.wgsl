struct Shapes { w: vec4<u32> }
struct Params { gain: f32 }
struct Row { row: u32, norm: f32 }
@group(0) @binding(0) var<storage, read> w: array<f32>;
@group(0) @binding(1) var<storage, read_write> norms: array<Row>;
@group(0) @binding(2) var<uniform> shapes: Shapes;
@group(0) @binding(3) var<uniform> params: Params;
@compute @workgroup_size(64)
fn measure(@builtin(global_invocation_id) id: vec3<u32>) {
    let i = id.x;
    let rows = shapes.w.z;
    let cols = shapes.w.w;
    if (i >= rows || i >= 128u) {
        return;
    }
    var sum = 0.0;
    for (var j = 0u; j < cols; j = j + 1u) {
        let v = w[i * cols + j];
        sum = sum + v * v;
    }
    norms[i] = Row(i, sqrt(sum) * params.gain);
}
