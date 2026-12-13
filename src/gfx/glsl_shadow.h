#ifndef NN_GFX_GLSL_SHADOW_H
#define NN_GFX_GLSL_SHADOW_H

/* Shared receiver shading. Call shadow_gradient before any alpha discard so
 * derivatives see all four fragments. Rejected texels can skip the taps. */
#define GLSL_SHADOW_TEST \
    "uniform highp sampler2D u_shadow_map;\n" \
    "uniform float u_shadow_strength;\n" \
    "uniform float u_shadow_bias;\n" \
    "uniform bool u_shadow_filtered;\n" \
    "uniform int u_shadow_layers;\n" \
    "uniform bool u_shadow_debug;\n" \
    "uniform vec4 u_shadow_splits;\n" \
    "uniform vec4 u_shadow_transform[4];\n" \
    /* Derivatives must precede the per-fragment cascade selection. Each tile \
     * scales xy and depth by the same factor, so the depth gradient is invariant. */ \
    "vec2 shadow_gradient()\n" \
    "{\n" \
    "    if (u_shadow_strength <= 0.0) return vec2(0.0);\n" \
    "    vec3 dx = dFdx(v_shadow);\n" \
    "    vec3 dy = dFdy(v_shadow);\n" \
    "    float det = dx.x * dy.y - dx.y * dy.x;\n" \
    "    if (det == 0.0) return vec2(0.0);\n" \
    "    return vec2(dy.y * dx.z - dx.y * dy.z, dx.x * dy.z - dy.x * dx.z) / det;\n" \
    "}\n" \
    /* Clamp each comparison to its own tile before applying the atlas origin. \
     * Correct depth at the actual sampled centre, including duplicated edge taps. */ \
    "float shadow_tap(vec3 pos, ivec2 p, ivec2 dim, ivec2 origin, vec2 gradient)\n" \
    "{\n" \
    "    p = clamp(p, ivec2(0), dim - 1);\n" \
    "    vec2 offset = (vec2(p) + 0.5) / vec2(dim) - pos.xy;\n" \
    "    float receiver = pos.z + min(dot(gradient, offset), 0.0);\n" \
    "    float z = texelFetch(u_shadow_map, p + origin, 0).r;\n" \
    "    return receiver - u_shadow_bias > z ? 1.0 : 0.0;\n" \
    "}\n" \
    "float shadow_coverage(vec3 pos, ivec2 dim, ivec2 origin, vec2 gradient)\n" \
    "{\n" \
    "    vec2 grid = pos.xy * vec2(dim);\n" \
    "    if (!u_shadow_filtered) return shadow_tap(pos, ivec2(grid), dim, origin, gradient);\n" \
    "    ivec2 low = ivec2(floor(grid - 0.5));\n" \
    "    vec2 f = fract(grid - 0.5);\n" \
    "    float a = shadow_tap(pos, low, dim, origin, gradient);\n" \
    "    float b = shadow_tap(pos, low + ivec2(1, 0), dim, origin, gradient);\n" \
    "    float c = shadow_tap(pos, low + ivec2(0, 1), dim, origin, gradient);\n" \
    "    float d = shadow_tap(pos, low + ivec2(1, 1), dim, origin, gradient);\n" \
    "    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);\n" \
    "}\n" \
    "float shadow_attenuation(vec2 gradient, out int layer)\n" \
    "{\n" \
    "    layer = 0;\n" \
    "    if (u_shadow_strength <= 0.0) return 1.0;\n" \
    "    vec3 pos = v_shadow;\n" \
    "    ivec2 dim = textureSize(u_shadow_map, 0);\n" \
    "    ivec2 origin = ivec2(0);\n" \
    "    if (u_shadow_layers > 0) {\n" \
    "        float depth = 1.0 / gl_FragCoord.w;\n" \
    "        vec4 crossed = vec4(greaterThan(vec4(depth), u_shadow_splits));\n" \
    "        layer = int(dot(crossed, vec4(1.0)));\n" \
    "        vec4 m = u_shadow_transform[min(layer, u_shadow_layers - 1)];\n" \
    "        pos = pos * m.w + m.xyz;\n" \
    "        dim /= 2;\n" \
    "        origin = dim * ivec2(layer % 2, layer / 2);\n" \
    "    }\n" \
    "    if ((u_shadow_layers == 0 || layer < u_shadow_layers) &&\n" \
    "        all(greaterThanEqual(pos, vec3(0.0))) && all(lessThanEqual(pos, vec3(1.0)))) {\n" \
    "        float coverage = shadow_coverage(pos, dim, origin, gradient);\n" \
    "        return 1.0 - u_shadow_strength * coverage;\n" \
    "    }\n" \
    "    return 1.0;\n" \
    "}\n" \
    "vec3 shadow_tint(vec3 albedo, int layer)\n" \
    "{\n" \
    "    if (u_shadow_debug && layer < u_shadow_layers && u_shadow_strength > 0.0) {\n" \
    "        vec3 tint = layer == 0 ? vec3(1,0,0) : layer == 1 ? vec3(0,1,0)\n" \
    "                  : layer == 2 ? vec3(0,0,1) : vec3(1,1,0);\n" \
    "        albedo = mix(albedo, tint, 0.4);\n" \
    "    }\n" \
    "    return albedo;\n" \
    "}\n" \
    "vec3 fog_color(vec3 lit)\n" \
    "{\n" \
    "    float visibility = exp(-u_fog_density / gl_FragCoord.w);\n" \
    "    return mix(u_fog_color, lit, visibility);\n" \
    "}\n"

#endif /* NN_GFX_GLSL_SHADOW_H */
