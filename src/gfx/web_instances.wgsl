// Keep the engine's column-major matrices and the two vec4 instance attributes.
struct View {
    clip: mat4x4<f32>,
    clearAmbient: vec4<f32>,
    lightIntensity: vec4<f32>,
    sunColor: vec4<f32>,
}
struct Instance {
    rootYaw: vec4<f32>,
    scaleTint: vec4<f32>,
}

@group(0) @binding(0) var<uniform> view: View;
@group(0) @binding(1) var<storage, read> records: array<Instance>;

struct Surface {
    @builtin(position) position: vec4f,
    @location(0) normal: vec3f,
    @location(1) @interpolate(flat) tint: vec3f,
}

@vertex
fn vertex(@location(0) point: vec3f, @location(1) normal: vec3f,
          @builtin(instance_index) i: u32) -> Surface {
    let item = records[i];
    let c = cos(item.rootYaw.w);
    let s = sin(item.rootYaw.w);
    let turn = mat2x2f(c, -s, s, c);
    let pair = turn * point.xz;
    let n = turn * normal.xz;
    let world = item.rootYaw.xyz + vec3f(pair.x, point.y, pair.y) * item.scaleTint.x;
    let p = view.clip * vec4f(world, 1.0);
    // Rasterize in the same bottom-up viewport as WebGL. Flipping the sign
    // before viewport rounding matters for subpixel triangle edges.
    return Surface(vec4f(p.x, -p.y, 0.5 * (p.z + p.w), p.w),
                   vec3f(n.x, normal.y, n.y), item.scaleTint.yzw);
}

@fragment
fn fragment(input: Surface) -> @location(0) vec4f {
    let direction = view.lightIntensity.xyz;
    let travel = direction / max(length(direction), 1e-20);
    let direct = max(dot(normalize(input.normal), -travel), 0.0);
    let sun = view.sunColor.xyz * view.lightIntensity.w;
    let light = vec3f(view.clearAmbient.w) + sun * direct;
    return vec4f(input.tint * light, 1.0);
}

// Display the bottom-up image without filtering, resampling or a CPU copy.
@group(0) @binding(2) var source: texture_2d<f32>;

@vertex
fn screen(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
    let xy = array<vec2f,3>(vec2f(-1.0, -1.0), vec2f(3.0, -1.0), vec2f(-1.0, 3.0));
    return vec4f(xy[i], 0.0, 1.0);
}

@fragment
fn present(@builtin(position) p: vec4f) -> @location(0) vec4f {
    let row = i32(textureDimensions(source).y) - 1 - i32(p.y);
    return textureLoad(source, vec2i(i32(p.x), row), 0);
}
