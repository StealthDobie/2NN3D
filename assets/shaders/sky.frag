#version 150

in vec3 v_dir;

uniform samplerCube u_sky;

out vec4 f_color;

void main()
{
    f_color = texture(u_sky, normalize(v_dir));
}
