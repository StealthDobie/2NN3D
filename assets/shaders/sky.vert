#version 150

in vec3 a_position;

uniform mat4 u_view_proj;

out vec3 v_dir;

void main()
{
    v_dir = a_position;
    vec4 clip = u_view_proj * vec4(a_position, 1.0);
    gl_Position = clip.xyww;
}
