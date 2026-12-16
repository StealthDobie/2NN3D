in vec3 a_position;
out vec2 uv;
void main(){
    uv = .5+.5*a_position.xy;
    gl_Position = vec4(a_position.xy,0.,1.);
}
