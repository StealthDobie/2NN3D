uniform sampler2D leaves;
in vec2 uv;
flat in int kind;
out vec4 color;
void main(){
    bool cutout=(kind>=3 && kind<=5) || kind==7;
    if(cutout && texture(leaves,uv,-.82).a<(kind==7 ? .22 : .31)) discard;
    color = vec4(1.);
}
