in vec2 uv;
out vec4 color;
uniform highp sampler2D imageMap;
uniform vec3 survey;

void main(){
    vec3 rgb=texture(imageMap,uv).rgb;
    vec2 screenSize=vec2(textureSize(imageMap,0));
    // The route indicator fills on the descent and reverses on the return.
    vec2 size=screenSize;
    vec2 p=(uv-vec2(.5,.929))*size*720./size.y;
    vec3 accent=mix(vec3(.97,.72,.31),vec3(.47,.87,.79),survey.y);
    float amount=survey.z>.5 ? 1. : clamp(survey.x,0.,1.);
    float x=survey.y>.5 ? -p.x : p.x;
    if(abs(x)<85. && abs(p.y)<2.){
        rgb=mix(rgb,vec3(.044,.06,.066),.62);
        if(abs(p.y)<1. && x<170.*amount-84.) rgb=accent;
    }
    float mark=abs(abs(p.x)-94.)+abs(p.y);
    if(mark<6.5) rgb=mix(rgb,vec3(.055),.71);
    if(mark<5. && (x<0. || mark>2.8 || survey.z>.5)) rgb=accent;
    color=vec4(rgb,1.);
}
