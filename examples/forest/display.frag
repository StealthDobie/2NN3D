precision highp int;
in vec2 uv;
out vec4 color;
uniform highp sampler2D imageMap;
uniform vec3 survey;

// Each row of the small survey readout holds five monochrome pixels.
float glyph(vec2 p, int code){
    ivec2 cell=ivec2(floor(p));
    if(cell.x<0 || cell.x>=5 || cell.y<0 || cell.y>=7) return 0.;
    const int rows[25]=int[25](
        0x0e1111,0x040c04,0x0e1101,0x1e0101,0x02060a,0x1f1010,0x0e1010,0x1f0102,0x0e1111,0x0e1111,
        0x0f1010,0x111111,0x1e1111,0x111111,0x1f1010,0x11110a,0x1f0404,0x111919,0x0f1010,0x0e1111,
        0x111b15,0x1e1111,0x101010,0x191902,0x000000);
    const int tail[25]=int[25](
        0x1111110e,0x0404040e,0x0204081f,0x0e01011e,0x121f0202,0x1e01011e,0x1e11110e,0x04080808,
        0x0e11110e,0x0f01010e,0x0e01011e,0x1111110e,0x1e141211,0x11110a04,0x1e10101f,0x04040404,
        0x04040404,0x15131311,0x1010100f,0x1111110e,0x15111111,0x1e101010,0x1010101f,0x04081313,
        0x00000000);
    int bits=cell.y<3 ? rows[code]>>((2-cell.y)*8) : tail[code]>>((6-cell.y)*8);
    return float((bits>>(4-cell.x))&1);
}

float readout(vec2 p){
    // SURVEY, RETURN and COMPLETE share a compact set of glyphs.
    const int words[20]=int[20](10,11,12,13,14,15,12,14,16,11,12,17,18,19,20,21,22,14,16,14);
    bool done=survey.z>.5;
    float x=p.x+(done ? 30. : 42.);
    int i=int(floor(x/8.));
    if(i<0 || i>10) return 0.;
    int code=24;
    if(i<(done ? 8 : 6)) code=words[i+(done ? 12 : (survey.y>.5 ? 6 : 0))];
    else if(!done && i>=7){
        int amount=int(100.*clamp(survey.x,0.,1.));
        if(i==7 && amount==100) code=1;
        if(i==8 && amount>=10) code=(amount/10)%10;
        if(i==9) code=amount%10;
        if(i==10) code=23;
    }
    return glyph(vec2(mod(x,8.),p.y),code);
}
void main(){
    vec3 rgb=texture(imageMap,uv).rgb;
    vec2 screenSize=vec2(textureSize(imageMap,0));
    // Smooth residual silhouette stair steps along the local edge tangent.
    vec2 px=1./screenSize;
    vec3 luma=vec3(.25,.62,.13);
    float nw=dot(texture(imageMap,uv-px).rgb,luma);
    float ne=dot(texture(imageMap,uv+vec2(px.x,-px.y)).rgb,luma);
    float sw=dot(texture(imageMap,uv+vec2(-px.x,px.y)).rgb,luma);
    float se=dot(texture(imageMap,uv+px).rgb,luma);
    float lo=min(min(nw,ne),min(sw,se)), hi=max(max(nw,ne),max(sw,se));
    vec2 axis=vec2(sw+se-nw-ne,sw+nw-se-ne);
    axis=px*axis/max(.036,length(axis));
    vec3 along=.5*(texture(imageMap,uv+.75*axis).rgb+texture(imageMap,uv-.75*axis).rgb);
    float edge=smoothstep(.061,.21,hi-lo);
    // Bound the luminance excursion to avoid outlining the moving prop.
    float mid=dot(rgb,luma), mean=.25*(nw+ne+sw+se);
    float detail=clamp((mid-mean)*.62,-.031,.031);
    float isolated=smoothstep(.06,.21,max(lo-mid,mid-hi));
    rgb=mix(rgb+detail*(1.-edge),along,.67*max(edge,isolated));
    rgb+=.49*isolated*(mean-dot(rgb,luma));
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
    // Keep text in physical pixels so it stays crisp at non-integer scales.
    float scale=max(1.,floor(min(size.x/210.,size.y/442.)+.5));
    vec2 label=(gl_FragCoord.xy-floor(vec2(.5,.929)*size))*vec2(1.,-1.)/scale;
    label.y+=min(14.,floor(size.y*.06/scale));
    if(abs(label.x)<55. && abs(label.y-3.)<12.){
        float shade=(1.-smoothstep(30.,55.,abs(label.x)))
                   *(1.-smoothstep(3.,11.,abs(label.y-3.)));
        rgb*=1.-.54*shade;
        rgb=mix(rgb,mix(vec3(.96),accent,.36),readout(label));
    }
    color=vec4(rgb,1.);
}
