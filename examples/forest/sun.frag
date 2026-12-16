uniform sampler2D leaves;
in vec2 uv;
flat in int kind;
out vec4 color;
void main(){
    if(kind>=3 && kind<=5 && texture(leaves,uv).a<.38) discard;
    color = vec4(1.);
}
