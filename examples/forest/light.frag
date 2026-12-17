in vec3 pos, normal, tint, local;
in vec2 uv;
flat in int kind;
uniform mat4 shadow;
uniform vec3 bake, origin;
uniform highp sampler2D environment, clouds;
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

// Select the dominant axis of a ray from the probe, then project to
// the same basis used for its six renders. Alpha zero is uncovered sky.
vec3 surroundings(vec3 ray, float reach){
    vec2 sphere=vec2(.345+atan(ray.x,-ray.z)/6.2831853,
                     clamp(asin(clamp(ray.y,0.,1.))*.63662,.002,.998));
    vec3 sky=textureLod(clouds,sphere,2.).rgb;
    if(bake.x>.5) return sky;
    vec3 d=pos-origin+reach*ray;
    vec3 a=abs(d);
    vec2 st, tile;
    if(a.x>max(a.y,a.z)){
        st=vec2(sign(d.x)*d.z,d.y)/a.x;
        tile=vec2(d.x>0. ? 0. : 1.,0.);
    }else if(a.y>a.z){
        st=vec2(-d.x,-sign(d.y)*d.z)/a.y;
        tile=d.y>0. ? vec2(2.,0.) : vec2(0.,1.);
    }else{
        st=vec2(-sign(d.z)*d.x,d.y)/a.z;
        tile=vec2(d.z>0. ? 1. : 2.,1.);
    }
    vec4 sampleEnv=texture(environment,(tile+.5+.499*st)/vec2(3.,2.));
    return sampleEnv.rgb+sky*(1.-sampleEnv.a);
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
        float z=min(pos.z,0.);
        float turn=6.*(1.-cos(.148*max(0.,pos.z-5.)));
        float d=abs(pos.x-.06*max(pos.z,0.)-turn+.34*z+2.*(1.-cos(z*.28)));
        float silt=fbm(vec2(d*19.+.42*stain,p.y*.94));
        float track=exp(-pow(abs(d-1.04+.08*sin(p.y*1.37)+.14*(silt-.5))/.34,2.));
        float rut=1.-smoothstep(.04,.42,abs(d-1.07+.065*sin(z*.9)+.13*(stain-.5)));
        float shoulder=smoothstep(1.72,2.81,d+1.41*(stain-.5)+.38*(fleck-.5)
                                  +.39*(noise(p*6.)-.5));
        SampleMap loose=scan(vec2(2,0),p*.38+vec2(.037,.019)*noise(p*.47));
        SampleMap fine=scan(vec2(0,1),p*.59);
        SampleMap soil=scan(vec2(1,0),p*.34);
        float shoal=smoothstep(.31,.69,fbm(p*1.13)+.36*(silt-.5));
        float grit=clamp(.61-.52*track+.54*shoal+.3*(stain-.5),.06,1.);
        vec3 gravel=mix(fine.color*.97,loose.color*.73,grit);
        gravel=(gravel-.39)*1.56+.401;
        gravel=mix(vec3(gray(gravel)),gravel,.23);
        float damp=smoothstep(.33,.8,fbm(p*.73)+.23*rut);
        float pool=smoothstep(.714,.79,.44*fbm(p*1.2)+.19*rut+.34*damp
                               +.08*fleck+.033*(silt-.5));
        float wet=(1.-shoulder)*pool;
        float sand=noise(vec2(p.x*16.+.33*stain,p.y*1.1));
        gravel*=1.02-.14*damp+.15*(grain-.5)+.12*sand;
        gravel*=mix(vec3(.97,.99,1.03),vec3(1.045,1.01,.965),shoal);
        gravel*=1.+track*(.09+.31*(silt-.5))+.14*(silt-.5);
        gravel+=.29*(fine.occlusion-.88)*(1.-grit);
        gravel+=.084*rut*(.65+stain)+.152*(loose.occlusion-.84);
        float gritNoise=hash(floor(p*89.)+floor(p*16.));
        float stones=smoothstep(.25,.71,gritNoise)*smoothstep(.18,.84,fleck);
        gravel+=.18*(stones-.23)*(1.-.57*rut);
        gravel=mix(gravel,vec3(.157,.131,.095),pool*.69);
        gravel*=1.-.15*(1.-pool)*smoothstep(.5,.97,damp);
        float moss=smoothstep(.45,.72,fbm(p*.69)+.21*(fleck-.5));
        base=mix(gravel,soil.color*mix(vec3(.88),vec3(.62,.97,.48),moss),shoulder);
        vec3 bump=mix(mix(fine.bump,loose.bump,grit),soil.bump,shoulder);
        n=normalize(n+vec3(bump.x,0.,-bump.y)*.83);
        n=normalize(mix(n,vec3(.01*(fleck-.5),1.,0.),wet));
        ao=mix(mix(fine.occlusion,loose.occlusion,grit),soil.occlusion,shoulder);
        vec2 feet=p-patrol.xz;
        float angle=1.57+1.57*tanh(10.*sin(motion.y-.17));
        angle-=.47*(1.-smoothstep(.0,.31,motion.y));
        angle+=patrol.z>0. ? .06 : -.34-.56*sin(.28*patrol.z);
        feet=mat2(cos(angle),sin(angle),-sin(angle),cos(angle))*feet;
        ao*=1.-.49*exp(-3.95*dot(feet,feet));
        float phase=fract(motion.x+.25+.5*step(0.,feet.x));
        float leg=phase<.5 ? .2-.8*phase : mix(-.2,.2,smoothstep(.5,1.,phase));
        feet.y-=leg*tanh(20.*sin(motion.y));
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
        float verge=1.-smoothstep(.03,.43,p.x+2.93+.28*stain-.16*fleck);
        float foundation=verge*(1.-smoothstep(2.93,3.62,abs(p.y)));
        base=mix(base,soil.color*vec3(.54,.56,.29),foundation);
        ao*=1.-.4*foundation;
        if(abs(pos.z+26.)<.1 && d<2.2 && grain>.22) base=vec3(.9,.68,.28);
        if(p.y< -40.){
            SampleMap shale=scan(vec2(0),vec2(p.x*.087,(pos.y+pos.z*.13)*.184));
            float escarpment=smoothstep(.18,.63,1.-abs(n.y)+.34*stain);
            vec2 ledge=vec2(p.x*.36,pos.y*1.65+p.x*.21+.47*noise(p*.39));
            float joint=smoothstep(.49,.72,fbm(ledge));
            float strata=noise(vec2(p.x*.18,pos.y*.94+p.x*.044));
            vec3 stone=vec3(gray(shale.color))*(.61+.41*strata+.19*noise(p*1.2)-.32*joint);
            vec3 ridge=mix(vec3(.19,.238,.156)*(.69+.57*stain),stone,escarpment);
            base=mix(base,ridge,smoothstep(41.,58.,-p.y));
        }
    }else if(kind>=3 && kind<=5){
        vec4 sampleColor=texture(leaves,uv,-.82);
        if(sampleColor.a<.31) discard;
        base*=.39+sampleColor.r*.9;
        ao=kind==3 ? .9 : mix(.35,1.,fract(uv.y*2.));
        if(kind==4 || kind==5){
            base*=.72+.51*stain+.16*grain;
            base*=mix(vec3(.74,.89,.71),vec3(1.28,1.,.89),noise(pos.xz*.84));
            if(kind==5) base*=vec3(.85,.85,.73);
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
            base*=bark.color*vec3(2.85,3.69,4.05)*(.55+.46*grooves+.36*scales);
            base*=.55+.45*smoothstep(.25,.55,grooves);
        }
    }else if(kind==7){
        vec4 spray=texture(leaves,uv,-.82);
        if(spray.a<.22) discard;
        base*=.6+.79*spray.r+.24*(grain-.5);
        base*=mix(vec3(.69,.77,.86),vec3(1.23,1.21,.91),smoothstep(.3,.75,stain));
        // Bias low branches towards the diffuse sky without flattening their lighting.
        n=normalize(.57*n+vec3(.12,.91,.14));
        ao=.7+.3*spray.r;
    }else if(kind==12){
        base*=.63+.54*stain+.26*fleck;
        base*=vec3(.92,.92,.91);
        rough=.54+.21*stain;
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
        float crust=fbm(pos.xz*2.8+pos.y*.61);
        float fault=abs(fract(pos.y*2.63+.42*pos.x+.23*pos.z+.17*stain)-.5);
        float seam=1.-smoothstep(.006,.056,fault);
        float lichen=smoothstep(.66,.88,.48*n.y+.67*crust+.17*fleck-.12*seam);
        vec3 slate=vec3(.094,.098,.107)+gray(base)*vec3(.6,.58,.55);
        slate*=.72+.47*stain+.28*(fleck-.5)-.16*seam;
        base=mix(slate,base*vec3(.58,.73,.49),lichen);
        rough=mix(.61+.23*crust,.94,lichen);
        ao=rockX.occlusion*blend.x+rockY.occlusion*blend.y+rockZ.occlusion*blend.z;
        n=normalize(n+.59*(rockX.bump.zyx*blend.x+rockY.bump.xzy*blend.y+rockZ.bump*blend.z));
    }else if(kind==2){
        base=vec3(.046,.065,.072);
        rough=.12;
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
        vec2 casing=local.xy+local.z*vec2(.34,.83);
        float chips=fbm(casing*47.);
        base*=.6+.37*chips+.19*noise(casing*472.);
        if(kind==16 && tint.r>1.45*tint.g) glow=1.35;
        else if(kind==16){
            base*=vec3(.68,.72,.69);
            base+=vec3(.124,.076,.041)*smoothstep(.62,.79,chips);
            base+=.12*surroundings(reflect(-v,n),14.);
        }
        if(kind==15) base=mix(base,vec3(gray(base)),.21)*vec3(.64,.61,.54);
    }else if(kind>=20){
        n=normalize(normal);
        vec2 thread=local.xy+local.z*vec2(.67,.43);
        float fuzz=noise(thread*611.);
        float mottling=fbm(thread*57.);
        float glancing=pow(1.-clamp(abs(dot(n,v)),0.,1.),3.);
        float contact=length((local-vec3(.241,-.204,-.574))*vec3(.9,1.,.64));
        if(kind==22){
            // Distances to the four sides of each flat painted region.
            vec2 q=vec2(uv.x,1.-uv.y);
            vec2 margin=min(q,tint.xy-q);
            float d=max(0.,min(margin.x,margin.y));
            float aa=max(.00065,fwidth(d));
            float wear=1.-smoothstep(.00035,.0011+aa,d);
            float side=step(.39,tint.z);
            float finish=smoothstep(.17,.27,tint.z);
            vec3 paint=mix(vec3(.115,.116,.123),vec3(.205,.239,.244),finish);
            paint=mix(paint,vec3(.38,.36,.285),side);
            float scratches=noise(q*vec2(136.,1650.))*.67+fuzz*.33;
            float chips=smoothstep(.54,.72,mottling+.26*(fuzz-.5));
            float border=1.-smoothstep(.002,.006+aa,d);
            float fade=border*chips+.43*wear;
            vec3 bare=vec3(.52,.52,.476);
            base=mix(paint,bare,clamp(fade*.76,0.,1.));
            base*=.64+.33*mottling+.21*fuzz+.13*scratches;
            // Printed rescue-yellow livery and a narrow contrasting pinstripe.
            vec2 panel=q/max(tint.xy,vec2(.0001));
            float band=panel.x-.21*panel.y;
            float label=step(.085,max(tint.x,tint.y))*step(.024,min(tint.x,tint.y))*finish;
            label*=1.-smoothstep(.0,.024,min(abs(band-.16)-.062,abs(band-.27)-.009));
            base=mix(base,vec3(.81,.571,.196),label*(.85-.56*chips)*(1.-wear));
            vec3 bevel=dFdx(pos)*dFdx(d)+dFdy(pos)*dFdy(d);
            n=normalize(n-.48*wear*bevel/max(length(bevel),.0000001));
            vec3 env=reflect(-v,n);
            float sky=smoothstep(-.2,.45,env.y+.19*noise(env.xz*12.));
            base+=vec3(.099,.115,.141)*sky*(.32+.68*glancing);
            vec3 glint=surroundings(env,11.);
            base+=.017*glancing+.045*wear+glint*(.064+.13*wear);
            rough=clamp(.49+.26*mottling-.24*wear,.29,.88);
            ao*=.55+.45*smoothstep(.025,.13,contact);
        }else{
            float weave=thread.y*1480.+4.*mottling;
            float rib=.5+.5*cos(weave)*(1.-smoothstep(1.,3.1,fwidth(weave)));
            float fold=sin(local.z*114.+local.y*46.+mottling*4.7);
            if(kind==20){
                vec3 knit=texture(fabric,uv,-.48).rgb;
                base=(.84*knit+.16*gray(knit))*tint*vec3(1.13,1.2,1.24);
                base+=.032+.038*glancing;
            }else if(kind==23){
                float patches=fbm(thread*21.)+.21*(noise(thread*140.)-.5);
                base=mix(vec3(.124,.133,.099),vec3(.268,.288,.182),smoothstep(.38,.41,patches));
                base=mix(base,vec3(.397,.37,.258),smoothstep(.535,.559,patches));
                base=mix(base,vec3(.132,.119,.097),smoothstep(.64,.667,patches));
            }else{
                base=mix(vec3(.134,.138,.132),vec3(.266,.248,.195),smoothstep(.13,.41,tint.g));
            }
            base*=.78+.27*mottling+.16*fuzz+.13*rib;
            if(kind==23){
                base*=.89+.14*fold;
                n=normalize(n+vec3(.073,.16,.11)*fold);
            }else{
                base*=vec3(1.17,1.1,.96);
                base+=vec3(.083,.069,.055)*smoothstep(.43,.77,mottling);
            }
            ao*=.34+.66*smoothstep(.026,.112,contact);
            rough=.91;
            n=normalize(n+.092*(fuzz-.5)*vec3(.52,.47,-.79));
        }
    }else{
        n=normalize(normal);
        if(kind==10){
            base=texture(finishMap,uv).rgb*vec3(.64,.82,.68)*tint;
            float edge=1.-max(0.,dot(n,v));
            vec2 plate=local.xy+local.z*vec2(.34,.83);
            float wear=noise(62.*plate);
            float dirt=fbm(plate*vec2(55.,11.));
            base*=.75+.34*dirt+.12*noise(plate*380.);
            base+=vec3(.12,.064,.014)*smoothstep(.62,.78,dirt);
            base=mix(base,vec3(.62,.61,.55),smoothstep(.62,.94,wear)*edge);
        }
        if(kind==11) glow=.97;
        rough=kind==10 ? .42 : .27;
    }
    float direct=lightAt(pos+n*.018);
    if(pos.z< -36.){
        float clearing=smoothstep(-82.,-51.,pos.z)*(1.-smoothstep(-51.,-34.,pos.z));
        direct=.39+.46*noise(pos.xz*.05)+.27*clearing;
        if(kind==3){
            float clump=noise(pos.xz*.114);
            base*=mix(vec3(.54,.62,.65),vec3(.89,.87,.62),clearing);
            direct*=.45+.46*clump;
            base*=mix(vec3(.74,.86,.95),vec3(1.15,1.03,.89),clump);
        }
    }
    float hemi=.5+.5*n.y;
    float diffuse=max(0.,dot(n,l));
    float spec=pow(max(dot(n,normalize(v+l)),0.),mix(145.,5.,rough));
    float fresnel=pow(1.-max(0.,dot(v,n)),4.);
    float bounce=1.-abs(n.y);
    vec3 skylight=mix(vec3(.36,.327,.282),vec3(.696,.78,.889),hemi);
    skylight+=bounce*vec3(.09,.099,.061)*ao;
    vec3 beam=vec3(.918,.839,.719);
    vec3 rgb=base*(skylight*ao+beam*diffuse*direct*.94+glow);
    rgb+=beam*spec*direct*(1.-rough)*.67;
    rgb+=vec3(.64,.77,.87)*fresnel*(1.-rough)*.45;
    if(kind==0 && rough<.51){
        vec3 wave=normalize(n+.016*vec3(fleck-.5,0.,stain-.5));
        vec3 reflected=surroundings(reflect(-v,wave),16.);
        float amount=1.-smoothstep(.17,.51,rough);
        rgb=mix(rgb,reflected,amount*(.29+.43*fresnel))+.017*amount;
    }
    if(kind==2){
        vec3 warped=normalize(n+vec3(0.,stain-.5,fleck-.5)*.018);
        vec3 reflection=surroundings(reflect(-v,warped),13.);
        float grime=fbm(vec2(pos.x+pos.z,pos.y)*vec2(41.,2.1));
        // Project the transmitted view onto a recessed blind behind the glazing.
        vec3 behind=pos-v*.36/max(.16,abs(dot(v,n)));
        float u=abs(n.x)>.5 ? behind.z : behind.x;
        float blade=(behind.y+.009*sin(4.*u))*19.;
        float shade=smoothstep(.08,.25,fract(blade))*(1.-smoothstep(.48,.79,fract(blade)));
        shade*=1.-smoothstep(.09,.51,fwidth(blade));
        float low=smoothstep(1.55,1.76,behind.y);
        float room=low*(1.-smoothstep(2.4,2.68,behind.y));
        float tungsten=exp(-pow(abs(u+.95)*1.63,2.))*room;
        vec3 light=vec3(.12,.136,.13)*room+vec3(.35,.199,.073)*tungsten;
        rgb=base*.38+reflection*vec3(.51,.54,.57)*(.67+.41*fresnel);
        rgb+=light*(.73-.44*shade)*(1.-fresnel);
        rgb+=.11*smoothstep(.56,.76,grime)*stain+.025*grain;
        rgb*=.52+.48*smoothstep(.0,.28,2.79-pos.y);
    }
    if(kind==1 || kind==14){
        rgb+=base*vec3(.211,.231,.247);
        rgb*=.84+.29*noise((pos.xy+vec2(pos.z,0.))*148.);
        vec2 panel=vec2(pos.x+pos.z,pos.y);
        float runoff=fbm(panel*vec2(26.,1.72));
        float streak=smoothstep(.46,.71,runoff+.18*stain);
        rgb*=1.-.32*streak*exp(-abs(pos.y-1.49)*2.);
        if(kind==14 || tint.r>.92){
            float chip=smoothstep(.66,.79,.49*noise(panel*119.)+.51*runoff);
            rgb=mix(rgb,vec3(.29,.275,.25),chip*.84);
        }
        if(kind==1 && tint.r<.46){
            float iron=smoothstep(.64,.78,.68*stain+.32*fleck);
            rgb=mix(rgb,vec3(.246,.143,.084)*(.62+.5*direct),iron*.73);
            rgb+=.064*fresnel+.027*stain;
        }
        float low=1.-smoothstep(.0,.34,pos.y-.064*stain);
        rgb*=1.-.29*low;
    }
    if(kind>=9 && kind<=11){
        float metal=kind==9 ? .45 : .075;
        vec3 r=reflect(-v,n);
        vec3 env=mix(vec3(.078,.082,.075),vec3(.65,.73,.79),smoothstep(-.04,.28,r.y));
        env=mix(env,surroundings(r,13.),.66);
        rgb=mix(rgb,env*sqrt(base),metal*.68);
        rgb+=vec3(.48,.51,.54)*metal*pow(max(0.,dot(n,normalize(v+vec3(-.52,1.,.4)))),36.);
        rgb*=.73+.27*smoothstep(.01,.39,local.y);
    }
    if(kind==10) rgb*=vec3(1.05,1.10,1.06);
    if(kind>=20){
        float rim=pow(1.-abs(dot(n,v)),3.);
        rgb*=mix(.81,1.,ao);
        rgb+=base*(.25+.11*n.y)+vec3(.036,.039,.037)*rim;
        if(kind==21) rgb+=vec3(.058,.057,.051)*pow(max(0.,n.y),4.);
    }
    vec3 lamp=pos-vec3(-3.42,2.84,3.32);
    rgb+=base*vec3(1.,.55,.19)*1.25/(.44+dot(lamp,lamp)*2.5);
    float confidence=kind>=20 ? .24 : ((kind>=9 && kind<=11) || kind==16 ? .52 : 1.);
    // Reserve an alpha interval for shallow water in the lighting buffer.
    if(kind==0 && rough<.51) confidence=.89-.16*(1.-smoothstep(.17,.51,rough));
    color=vec4(rgb,bake.x>.5 ? 1. : confidence);
}
