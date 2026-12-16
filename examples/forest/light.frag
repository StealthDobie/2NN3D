in vec3 pos, normal, tint;
in vec2 uv;
flat in int kind;
uniform mat4 shadow;
uniform vec3 eye, sun, patrol;
uniform highp sampler2D sunMap, leaves, finishMap;
out vec4 color;

float hash(vec2 p){
    vec3 q = fract(p.xyx*.1031);
    q += dot(q,q.yzx+33.33);
    return fract((q.x+q.y)*q.z);
}
float noise(vec2 p){
    vec2 i=floor(p), f=fract(p);
    f=f*f*(3.-2.*f);
    return mix(mix(hash(i),hash(i+vec2(1,0)),f.x),
               mix(hash(i+vec2(0,1)),hash(i+1.),f.x),f.y);
}
float fbm(vec2 p){
    return .53*noise(p)+.27*noise(p*2.13)+.14*noise(p*4.22)+.06*noise(p*9.1);
}
float lightAt(vec3 p){
    vec3 q=(shadow*vec4(p,1.)).xyz*.5+.5;
    float edge=max(abs(q.x-.5),abs(q.y-.5));
    if(edge>.5) return .67;
    float sum=0.;
    for(int i=-1;i<=1;i++) for(int j=-1;j<=1;j++){
        float d=texture(sunMap,q.xy+vec2(i,j)/vec2(textureSize(sunMap,0))).r;
        sum+=step(q.z-.00022,d);
    }
    return mix(sum/9.,.67,smoothstep(.44,.5,edge));
}
void main(){
    vec3 v=normalize(eye-pos), l=normalize(sun);
    vec3 n=normalize(cross(dFdx(pos),dFdy(pos)));
    vec3 base=tint;
    float rough=.82, ao=1., glow=0.;
    vec2 plane=pos.xz+pos.y*vec2(.73,1.13);
    float grain=hash(floor(plane*265.));
    float stain=fbm(plane*2.2);
    float fleck=noise(plane*58.);
    if(kind==0){
        vec2 p=pos.xz;
        float d=abs(pos.x-4.*sin(pos.z*.115)+.34*pos.z);
        float rut=1.-smoothstep(.085,.37,abs(d-1.12+.06*sin(pos.z*1.6)));
        float moss=smoothstep(2.05,2.83,d+.78*(stain-.5)+.24*(fleck-.5));
        float damp=smoothstep(.36,.68,fbm(p*.85)+rut*.18);
        vec3 soil=mix(vec3(.52,.45,.36),vec3(.25,.235,.21),damp);
        soil+=.12*(noise(p*vec2(18.,1.4))-.5);
        base=mix(soil,vec3(.24,.28,.105),moss);
        base*=.48+.58*stain+.38*fleck+.33*(grain-.5);
        float wet=(1.-moss)*rut*damp;
        if(abs(pos.z+26.)<.1 && d<2.2 && grain>.22) base=vec3(.9,.68,.28);
        rough=mix(.77,.18,wet);
        n=normalize(n+vec3(fleck-.5,0.,noise(p*67.)-.5)*(.5-.44*wet));
        ao*=1.-.74*exp(-4.*dot(p-patrol.xz,p-patrol.xz));
        ao*=1.-.6*exp(-max(0.,p.x+3.)*2.-max(0.,abs(p.y)-3.));
        ao*=1.-moss*.23;
        if(abs(d-2.18)<.048 && abs(pos.z)<3.6 && grain+.5*stain>.56)
            base=vec3(.88,.62,.18);
    }else if(kind>=3 && kind<=5){
        vec4 sampleColor=texture(leaves,uv);
        if(sampleColor.a<.38) discard;
        base*=.39+sampleColor.r*.9;
        ao=kind==3 ? .9 : mix(.35,1.,fract(uv.y*2.));
        if(kind==3){
            base*=.72+.36*stain+.27*fleck;
            base*=.74+.54*smoothstep(.03,.45,uv.y);
        }
        n=normalize(vec3(.22,1.,.2));
    }else if(kind==6){
        float bark=fbm(vec2((pos.x+pos.z)*36.,pos.y*2.));
        base*=.46+bark*.95+.28*(grain-.5);
        if(noise(vec2(plane.x*5.,pos.y*49.))>.76) base*=.4;
    }else if(kind==7){
        base*=.59+stain*.48;
        if(length(pos.xz-eye.xz)<25. && fleck<.24) discard;
    }else if(kind==12){
        base*=.57+.72*grain;
    }else if(kind==13){
        glow=1.1;
    }else if(kind==8){
        n=normalize(mix(n,normal,.54)+.18*vec3(fleck-.5,stain-.5,grain-.5));
        base=mix(base,vec3(.26,.32,.115),smoothstep(.5,.74,stain+.27*n.y+.15*(fleck-.5)));
        base*=.42+.72*stain+.33*fleck+.32*(grain-.5);
    }else if(kind==2){
        vec3 r=reflect(-v,n);
        base=mix(vec3(.084,.12,.12),vec3(.49,.59,.63),
                 smoothstep(.08,.34,r.y+.24*fbm(r.xz*14.)));
        vec2 glass=vec2(fract((r.x+r.z)*4.8)*.49,clamp(r.y*.93+.12,.012,.97));
        float silhouette=texture(leaves,glass).a;
        base*=1.-.49*silhouette;
        base+=.067*stain;
        rough=.15;
    }else if(kind==1){
        base*=.66+.43*stain+.14*fleck+.15*(grain-.5);
        base*=.55+.45*smoothstep(0.,.64,pos.y);
        vec2 wall=vec2(pos.x+pos.z,pos.y);
        float streak=fbm(wall*vec2(18.,1.));
        base*=.78+.37*streak;
        if(pos.y<1.6) base*=1.-.42*smoothstep(1.16,1.57,pos.y)*streak;
        if(pos.y>2.7) base*=.92;
    }else{
        n=normalize(normal);
        if(kind==10) base=texture(finishMap,uv).rgb;
        if(kind==11) glow=1.35;
        rough=kind==10 ? .42 : .27;
    }
    float direct=lightAt(pos+n*.018);
    float hemi=.5+.5*n.y;
    float diffuse=max(0.,dot(n,l));
    float spec=pow(max(dot(n,normalize(v+l)),0.),mix(145.,5.,rough));
    float fresnel=pow(1.-max(0.,dot(v,n)),4.);
    vec3 skylight=mix(vec3(.32,.29,.23),vec3(.68,.78,.86),hemi);
    vec3 beam=vec3(1.,.86,.63);
    vec3 rgb=base*(skylight*ao+beam*diffuse*direct*.82+glow);
    rgb+=beam*spec*direct*(1.-rough)*.67;
    rgb+=vec3(.64,.77,.87)*fresnel*(1.-rough)*.45;
    if(kind==0) rgb+=vec3(.54,.69,.81)*pow(1.-rough,3.)*.27;
    if(kind==10) rgb*=vec3(1.16,1.09,1.04);
    vec3 lamp=pos-vec3(-3.42,2.84,3.32);
    rgb+=base*vec3(1.,.55,.19)*1.25/(.44+dot(lamp,lamp)*2.5);
    color=vec4(rgb,1.);
}
