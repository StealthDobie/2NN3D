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
        float wet=(1.-moss)*rut*damp*(.6+.5*fleck);
        if(abs(pos.z+26.)<.1 && d<2.2 && grain>.22) base=vec3(.9,.68,.28);
        rough=mix(.78,.16,wet);
        n=normalize(n+vec3(fleck-.5,0.,noise(p*67.)-.5)*(.5-.44*wet));
        ao*=1.-.74*exp(-4.*dot(p-patrol.xz,p-patrol.xz));
        ao*=1.-.6*exp(-max(0.,p.x+3.)*2.-max(0.,abs(p.y)-3.));
        ao*=1.-moss*.23;
        float shoulder=smoothstep(1.85,3.15,d+stain*.62-.32);
        float litter=smoothstep(.37,.63,fbm(p*.94)+.14*(fleck-.5));
        vec3 earth=mix(vec3(.21,.166,.112),vec3(.39,.284,.172),fleck);
        earth*=.62+.39*grain+.38*noise(p*16.);
        base=mix(base,earth,shoulder*(.1+.79*litter));
        base=mix(base,vec3(.16,.219,.161)*(.64+.48*stain),
                 smoothstep(41.,74.,-p.y));
        base*=1.-.34*exp(-pow(abs(d-2.87)*2.5,2.));
        float chip=noise(p*103.)*noise(p*38.);
        base+=.105*(smoothstep(.31,.49,chip)-.23)*(1.-wet);
    }else if(kind>=3 && kind<=5){
        vec4 sampleColor=texture(leaves,uv,-.82);
        if(sampleColor.a<.31) discard;
        base*=.39+sampleColor.r*.9;
        ao=kind==3 ? .9 : mix(.35,1.,fract(uv.y*2.));
        if(kind==3){
            base*=.72+.36*stain+.27*fleck;
            base*=.74+.54*smoothstep(.03,.45,uv.y);
        }
        n=normalize(vec3(.22,1.,.2));
    }else if(kind==6){
        vec2 wood=vec2(pos.x+pos.z+.016*stain,pos.y);
        float grooves=fbm(wood*vec2(39.,3.7));
        float scales=fbm(wood*vec2(84.,14.));
        float scars=noise(wood*vec2(9.,54.));
        if(tint.r>.57){
            base*=.81+.31*stain-.69*smoothstep(.7,.86,scars);
            base*=1.-.48*smoothstep(.62,.79,grooves);
        }else{
            base*=.28+.57*grooves+.72*scales+.21*(grain-.5);
            base*=.55+.45*smoothstep(.25,.55,grooves);
        }
    }else if(kind==7){
        vec4 spray=texture(leaves,uv,-.82);
        if(spray.a<.22) discard;
        base*=.65+.84*spray.r+.18*(grain-.5);
        n=normalize(n+vec3(0.,.78,0.));
        ao=.7+.3*spray.r;
    }else if(kind==12){
        base*=.59+.7*grain;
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
        vec2 glass=vec2(fract((r.x+r.z)*4.8)*.245,clamp(r.y*.93+.12,.012,.97));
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
        if(tint.b>.44 && tint.r<.86){
            vec2 panel=fract((wall+vec2(.34,.1))/vec2(1.42,.79));
            vec2 edge=min(panel,1.-panel);
            float seam=min(edge.x*1.42,edge.y*.79);
            float hole=length((edge-.14)*vec2(1.42,.79));
            base*=.68+.32*smoothstep(.0,.009,seam);
            base*=.35+.65*smoothstep(.011,.024,hole);
            base*=.89+.17*noise(floor(wall*136.));
            base*=1.-.21*smoothstep(.59,.77,streak+stain*.12);
        }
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
    vec3 skylight=mix(vec3(.32,.29,.23),vec3(.695,.787,.865),hemi);
    vec3 beam=vec3(1.,.86,.63);
    vec3 rgb=base*(skylight*ao+beam*diffuse*direct*.82+glow);
    rgb+=beam*spec*direct*(1.-rough)*.67;
    rgb+=vec3(.64,.77,.87)*fresnel*(1.-rough)*.45;
    if(kind==0) rgb+=vec3(.54,.69,.81)*pow(1.-rough,3.)*.27;
    if(kind>=9 && kind<=11) rgb+=base*.13;
    if(kind==10) rgb*=vec3(1.16,1.09,1.04);
    vec3 lamp=pos-vec3(-3.42,2.84,3.32);
    rgb+=base*vec3(1.,.55,.19)*1.25/(.44+dot(lamp,lamp)*2.5);
    color=vec4(rgb,1.);
}
