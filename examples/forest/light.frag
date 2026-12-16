in vec3 pos, normal, tint, local;
in vec2 uv;
flat in int kind;
uniform mat4 shadow;
uniform vec3 eye, sun, patrol, motion;
uniform highp sampler2D sunMap, leaves, finishMap, albedoAO, normalRough, fabric;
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
// The atlas holds six periodic scans. Differentiate before wrapping and
// keep anisotropic footprints inside their own tile at oblique angles.
struct SampleMap {vec3 color; vec3 bump; float occlusion; float roughness;};
SampleMap scan(vec2 tile, vec2 p){
    vec2 dim=vec2(3.,2.);
    vec2 dx=dFdx(p), dy=dFdy(p);
    vec2 guard=min(vec2(.24),max(abs(dx),abs(dy))+.001);
    vec2 tc=(tile+clamp(fract(p),guard,1.-guard))/dim;
    vec4 a=textureGrad(albedoAO,tc,dx/dim,dy/dim);
    vec4 b=textureGrad(normalRough,tc,dx/dim,dy/dim);
    return SampleMap(a.rgb,b.xyz*2.-1.,a.a,b.a);
}
float gray(vec3 c){return dot(c,vec3(.26,.61,.13));}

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
        float z=min(pos.z,0.);
        float turn=6.*(1.-cos(.148*max(0.,pos.z-5.)));
        float d=abs(pos.x-.06*max(pos.z,0.)-turn+.34*z+2.*(1.-cos(z*.28)));
        float rut=1.-smoothstep(.04,.42,abs(d-1.07+.065*sin(z*.9)+.13*(stain-.5)));
        float shoulder=smoothstep(1.72,2.81,d+1.41*(stain-.5)+.38*(fleck-.5)
                                  +.39*(noise(p*6.)-.5));
        SampleMap loose=scan(vec2(2,0),p*.43);
        SampleMap fine=scan(vec2(0,1),p*.59);
        SampleMap soil=scan(vec2(1,0),p*.34);
        float grit=clamp(.88-.46*rut+.47*(stain-.5),.22,1.);
        vec3 gravel=mix(fine.color*.97,loose.color*.73,grit);
        gravel=(gravel-.354)*1.41+.35;
        gravel=mix(vec3(gray(gravel)),gravel,.23);
        float damp=smoothstep(.33,.8,fbm(p*.73)+.23*rut);
        float pool=smoothstep(.76,.825,.44*fbm(p*1.2)+.22*rut+.33*damp+.055*fleck);
        float wet=(1.-shoulder)*pool;
        gravel*=1.14-.31*damp+.33*(grain-.5);
        float gritNoise=hash(floor(p*89.)+floor(p*16.));
        float stones=smoothstep(.25,.71,gritNoise)*smoothstep(.18,.84,fleck);
        gravel+=.18*(stones-.23)*(1.-.57*rut);
        float mirrored=texture(leaves,vec2(.007+.23*fract(pos.x*.31+pos.z*.085),
                            .22+.58*abs(v.y)),.48).a;
        gravel=mix(gravel,vec3(.19,.196,.21)*(.99-.61*mirrored)+.03*grain,pool);
        float moss=smoothstep(.45,.72,fbm(p*.69)+.21*(fleck-.5));
        base=mix(gravel,soil.color*mix(vec3(.88),vec3(.62,.97,.48),moss),shoulder);
        vec3 bump=mix(mix(fine.bump,loose.bump,grit),soil.bump,shoulder);
        n=normalize(n+vec3(bump.x,0.,-bump.y)*.83);
        n=normalize(mix(n,vec3(.01*(fleck-.5),1.,0.),wet));
        ao=mix(mix(fine.occlusion,loose.occlusion,grit),soil.occlusion,shoulder);
        vec2 feet=p-patrol.xz;
        float angle=1.57+1.57*tanh(13.*sin(motion.y-.11));
        angle+=patrol.z>0. ? .06 : -.34-.56*sin(.28*patrol.z);
        feet=mat2(cos(angle),sin(angle),-sin(angle),cos(angle))*feet;
        ao*=1.-.49*exp(-3.95*dot(feet,feet));
        feet.y-=sign(feet.x)*sin(motion.x)*.215*tanh(20.*sin(motion.y));
        feet.x=abs(feet.x)-.21;
        ao*=1.-.89*exp(-feet.x*feet.x*67.-feet.y*feet.y*8.);
        base*=ao*.43+.57;
        ao*=1.-.6*exp(-max(0.,p.x+3.)*2.-max(0.,abs(p.y)-3.));
        ao*=1.-.32*exp(-pow(abs(d-2.87)*2.5,2.));
        rough=mix(.49+.4*loose.roughness,.17,wet);
        vec2 botDelta=p-vec2(-.86,8.27);
        ao*=1.-.82*exp(-dot(botDelta,botDelta)*18.);
        float apron=smoothstep(1.86,2.81,-p.x)*(1.-smoothstep(3.45,5.6,abs(p.y)));
        base=mix(base,gravel*.88,apron);
        if(abs(pos.z+26.)<.1 && d<2.2 && grain>.22) base=vec3(.9,.68,.28);
        if(p.y< -40.){
            SampleMap shale=scan(vec2(0),vec2(p.x*.087,(pos.y+pos.z*.13)*.184));
            float escarpment=smoothstep(.23,.74,1.-n.y+.33*stain);
            vec3 stone=vec3(gray(shale.color))*(.64+.23*noise(p*1.2));
            vec3 ridge=mix(vec3(.19,.238,.156)*(.69+.57*stain),stone,escarpment);
            base=mix(base,ridge,smoothstep(41.,58.,-p.y));
        }
    }else if(kind>=3 && kind<=5){
        vec4 sampleColor=texture(leaves,uv,-.82);
        if(sampleColor.a<.31) discard;
        base*=.39+sampleColor.r*.9;
        ao=kind==3 ? .9 : mix(.35,1.,fract(uv.y*2.));
        if(kind==4 || kind==5){
            base*=.66+.42*stain+.26*grain;
            if(kind==5) base*=vec3(.9,1.04,.79);
        }
        if(kind==3){
            base*=.72+.36*stain+.27*fleck;
            base*=.74+.54*smoothstep(.03,.45,uv.y);
        }
        n=normalize(vec3(.22,1.,.2));
    }else if(kind==6){
        vec2 wood=vec2(pos.x+pos.z+.016*stain,pos.y);
        vec3 barkAxis=normalize(mix(n,normal,.63));
        vec2 barkUV=mix(pos.zy,pos.xy,smoothstep(.22,.82,abs(n.z)));
        SampleMap bark=scan(vec2(1,1),barkUV*.7);
        vec3 tangent=normalize(vec3(-n.z,.0001,n.x));
        n=normalize(barkAxis+.89*(bark.bump.x*tangent+bark.bump.y*vec3(0.,1.,0.)));
        ao=bark.occlusion;
        rough=bark.roughness;
        float grooves=fbm(wood*vec2(39.,3.7));
        float scales=fbm(wood*vec2(84.,14.));
        float scars=noise(wood*vec2(9.,54.));
        if(tint.r>.57){
            base*=.46+gray(bark.color)*.98+.25*stain-.55*smoothstep(.7,.86,scars);
            base*=1.-.48*smoothstep(.62,.79,grooves);
        }else{
            base*=bark.color*vec3(2.32,3.23,3.84)*(.55+.46*grooves+.36*scales);
            base*=.55+.45*smoothstep(.25,.55,grooves);
        }
    }else if(kind==7){
        vec4 spray=texture(leaves,uv,-.82);
        if(spray.a<.22) discard;
        base*=.6+.79*spray.r+.24*(grain-.5);
        base*=mix(vec3(.69,.77,.86),vec3(1.23,1.21,.91),smoothstep(.3,.75,stain));
        n=normalize(n+vec3(0.,.78,0.));
        ao=.7+.3*spray.r;
    }else if(kind==12){
        base*=.86+.29*grain;
    }else if(kind==13){
        glow=1.1;
    }else if(kind==8){
        n=normalize(mix(n,normal,.54)+.18*vec3(fleck-.5,stain-.5,grain-.5));
        vec3 blend=pow(abs(n),vec3(4.));
        blend/=dot(blend,vec3(1.));
        SampleMap rockX=scan(vec2(0),pos.zy*.43);
        SampleMap rockY=scan(vec2(0),pos.xz*.43);
        SampleMap rockZ=scan(vec2(0),pos.xy*.43);
        base=blend.x*rockX.color+blend.y*rockY.color+blend.z*rockZ.color;
        base*=mix(vec3(.66,.63,.61),vec3(.68,.84,.56),smoothstep(.22,.91,stain+.42*n.y));
        ao=rockX.occlusion*blend.x+rockY.occlusion*blend.y+rockZ.occlusion*blend.z;
        n=normalize(n+.59*(rockX.bump.zyx*blend.x+rockY.bump.xzy*blend.y+rockZ.bump*blend.z));
    }else if(kind==2){
        vec3 r=reflect(-v,n);
        base=mix(vec3(.084,.12,.12),vec3(.49,.59,.63),
                 smoothstep(.08,.34,r.y+.24*fbm(r.xz*14.)));
        vec2 glass=vec2(fract((r.x+r.z)*4.8)*.245,clamp(r.y*.93+.12,.012,.97));
        float silhouette=texture(leaves,glass).a;
        vec2 sky=vec2(fract(atan(r.z,r.x)*2.6)*.24,clamp(.31+r.y*1.11,.02,.99));
        float canopy=texture(leaves,sky,-.5).a;
        base=vec3(.039,.056,.06)+.28*base*(1.-.74*canopy)*(1.-.65*silhouette);
        base+=.047*stain+.029*(grain-.5);
        base*=.42+.58*smoothstep(0.,.25,2.78-pos.y);
        rough=.15;
    }else if(kind==1 || kind==14){
        base*=.66+.43*stain+.14*fleck+.15*(grain-.5);
        base*=.55+.45*smoothstep(0.,.64,pos.y);
        vec2 wall=vec2(pos.x+pos.z,pos.y);
        float streak=fbm(wall*vec2(18.,1.));
        base*=.78+.37*streak;
        if(pos.y<1.6) base*=1.-.42*smoothstep(1.16,1.57,pos.y)*streak;
        if(pos.y>2.7) base*=.92;
        if(kind==14 || (tint.b>.44 && tint.r<.86)){
            SampleMap concrete=scan(vec2(2,1),wall*.49);
            vec3 cement=vec3(gray(concrete.color))*vec3(1.,.99,.95);
            float grime=fbm(wall*vec2(7.4,1.16))+.21*(grain-.5);
            float flake=smoothstep(.59,.77,grime+.11*fleck);
            base=kind==14 ? mix(tint*(.65+.52*gray(cement)),cement,flake) : cement;
            base*=.62+.52*grime+.22*(fleck-.5);
            base*=.46+.54*smoothstep(.02,.63,pos.y+.15*(stain-.5));
            base*=1.-.58*smoothstep(.89,1.54,pos.y)*step(pos.y,1.54)*streak;
            base*=1.-.59*smoothstep(2.7,3.17,pos.y);
            base*=mix(vec3(.47,.51,.32),vec3(1.),smoothstep(.0,.31,pos.y-.14*grime));
            n=normalize(n+.51*vec3(concrete.bump.x,concrete.bump.y,concrete.bump.x));
            ao*=concrete.occlusion;
            vec2 panel=fract((wall+vec2(.34,.1))/vec2(1.42,.79));
            vec2 edge=min(panel,1.-panel);
            float seam=min(edge.x*1.42,edge.y*.79);
            float hole=length((edge-.14)*vec2(1.42,.79));
            base*=.68+.32*smoothstep(.0,.009,seam);
            base*=.35+.65*smoothstep(.011,.024,hole);
            base*=.89+.17*noise(floor(wall*136.));
            base*=1.-.21*smoothstep(.59,.77,streak+stain*.12);
        }
    }else if(kind==15 || kind==16){
        n=normalize(normal);
        rough=.38;
        if(kind==16 && tint.r>1.45*tint.g) glow=.93;
        if(kind==15) base=mix(base,vec3(gray(base)),.21)*vec3(.64,.61,.54);
    }else if(kind>=20){
        n=normalize(normal);
        vec2 fabricUV=local.xy+local.z*vec2(.63,.73);
        float weave=noise(fabricUV*398.);
        float dirt=fbm(fabricUV*42.);
        if(kind==20){
            vec3 cloth=texture(fabric,uv).rgb;
            base=mix(cloth,vec3(gray(cloth)),.57)*tint*vec3(1.39,1.28,1.12);
            float stitch=step(.47,fract(fabricUV.y*171.))*smoothstep(.89,.98,cloth.r);
            base=base*(.78+.37*weave+.21*dirt)+.074*stitch;
            ao*=.59+.41*smoothstep(.231,.342,-local.y);
        }else if(kind==23){
            float pattern=fbm(fabricUV*20.)+.08*noise(fabricUV*230.);
            base=mix(vec3(.15,.15,.12),vec3(.315,.335,.211),smoothstep(.42,.44,pattern));
            base=mix(base,vec3(.51,.448,.325),smoothstep(.565,.59,pattern));
            base=mix(base,vec3(.105,.11,.087),smoothstep(.683,.7,pattern));
            base*=.79+.32*weave+.14*dirt;
        }else{
            float rim=pow(1.-abs(dot(n,v)),3.);
            float coat=smoothstep(.2,.38,tint.g);
            vec3 paint=mix(vec3(.087,.089,.079),vec3(.182,.188,.148),coat);
            vec3 alloy=mix(vec3(.13,.128,.119),vec3(.27,.269,.238),coat);
            base=mix(paint,alloy,smoothstep(.57,.78,gray(tint)));
            base*=.78+.44*dirt+.135*weave;
            base+=.108*rim*smoothstep(.44,.83,dirt);
            rough=.57+.29*dirt;
            ao*=.49+.51*smoothstep(.025,.136,local.y+.247);
            n=normalize(n+.068*(weave-.5)*vec3(1.,.42,-.9));
        }
    }else{
        n=normalize(normal);
        if(kind==10){
            base=texture(finishMap,uv).rgb*vec3(.76,.91,.72);
            float edge=1.-max(0.,dot(n,v));
            float wear=noise(62.*(local.xy+local.z));
            base=mix(base,vec3(.62,.61,.55),smoothstep(.62,.94,wear)*edge);
        }
        if(kind==11) glow=.97;
        rough=kind==10 ? .42 : .27;
    }
    float direct=lightAt(pos+n*.018);
    if(pos.z< -36.){
        float clearing=smoothstep(-82.,-51.,pos.z)*(1.-smoothstep(-51.,-34.,pos.z));
        direct=.39+.46*noise(pos.xz*.05)+.27*clearing;
        if(kind==3) base*=mix(vec3(.69,.8,.84),vec3(1.07,1.12,.83),clearing);
    }
    float hemi=.5+.5*n.y;
    float diffuse=max(0.,dot(n,l));
    float spec=pow(max(dot(n,normalize(v+l)),0.),mix(145.,5.,rough));
    float fresnel=pow(1.-max(0.,dot(v,n)),4.);
    vec3 skylight=mix(vec3(.32,.29,.23),vec3(.737,.789,.839),hemi);
    vec3 beam=vec3(1.,.86,.63);
    vec3 rgb=base*(skylight*ao+beam*diffuse*direct*.82+glow);
    rgb+=beam*spec*direct*(1.-rough)*.67;
    rgb+=vec3(.64,.77,.87)*fresnel*(1.-rough)*.45;
    if(kind==0) rgb+=vec3(.54,.65,.73)*pow(1.-rough,3.)*.19;
    if(kind==1 || kind==14) rgb+=base*.11;
    if(kind>=9 && kind<=11){
        float metal=kind==9 ? .45 : .075;
        vec3 r=reflect(-v,n);
        vec3 env=mix(vec3(.078,.082,.075),vec3(.65,.73,.79),smoothstep(-.04,.28,r.y));
        env*=.64+.36*noise(r.xz*14.);
        rgb=mix(rgb,env*sqrt(base),metal*.68);
        rgb+=vec3(.48,.51,.54)*metal*pow(max(0.,dot(n,normalize(v+vec3(-.52,1.,.4)))),36.);
        rgb*=.73+.27*smoothstep(.01,.39,local.y);
    }
    if(kind==10) rgb*=vec3(1.16,1.09,1.04);
    if(kind>=20){
        float rim=pow(1.-abs(dot(n,v)),3.);
        rgb*=mix(.81,1.,ao);
        rgb+=base*(.19+.11*n.y)+vec3(.036,.039,.037)*rim;
        if(kind==21) rgb+=vec3(.058,.057,.051)*pow(max(0.,n.y),4.);
    }
    vec3 lamp=pos-vec3(-3.42,2.84,3.32);
    rgb+=base*vec3(1.,.55,.19)*1.25/(.44+dot(lamp,lamp)*2.5);
    float confidence=kind>=20 ? .24 : ((kind>=9 && kind<=11) || kind==16 ? .52 : 1.);
    color=vec4(rgb,confidence);
}
