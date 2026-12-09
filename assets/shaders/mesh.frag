#version 150

in vec3 v_normal;
in vec2 v_uv;

uniform sampler2D u_albedo;
uniform vec3 u_light_dir;
uniform vec3 u_tint;

out vec4 f_color;

void main()
{
    vec3 normal = normalize(v_normal);
    vec3 travel = normalize(u_light_dir);
    float ndotl = max(dot(normal, -travel), 0.0);
    float light = 0.38 + 0.62 * ndotl;
    vec3 albedo = texture(u_albedo, v_uv).rgb * u_tint;
    f_color = vec4(albedo * light, 1.0);
}
