in vec2 uv;
out vec4 color;
uniform highp sampler2D sunMap, imageMap, depthMap, historyMap;
uniform mat4 clip, previous, shadow;
uniform vec3 eye, sun, phase, survey;

float hash(vec2 p){
    vec3 q=fract(p.xyx*.1031);
    q+=dot(q,q.yzx+33.33);
    return fract((q.x+q.y)*q.z);
}
float noise(vec2 p){
    vec2 i=floor(p), f=fract(p);
    f=f*f*(3.-2.*f);
    return mix(mix(hash(i),hash(i+vec2(1,0)),f.x),
               mix(hash(i+vec2(0,1)),hash(i+1.),f.x),f.y);
}
void main(){
    float depth=texture(depthMap,uv).r;
    vec4 world=inverse(clip)*vec4(uv*2.-1.,depth*2.-1.,1.);
    vec3 pos=world.xyz/world.w;
    vec3 ray=normalize(pos-eye);
    float distanceM=length(pos-eye);
    float forwardLight=max(0.,dot(ray,normalize(sun)));
    vec3 horizon=vec3(.69,.747,.78);
    vec2 screenSize=vec2(textureSize(historyMap,0));
    vec4 scene=texture(imageMap,uv);
    if(float(textureSize(imageMap,0).x)>screenSize.x){
        vec2 o=vec2(.24,-.24)/screenSize;
        scene=(texture(imageMap,uv+o)+texture(imageMap,uv-o)
              +texture(imageMap,uv+o.xx)+texture(imageMap,uv-o.xx))*.25;
    }
    vec3 raw=scene.rgb;
    vec2 pixelSize=1./vec2(textureSize(imageMap,0));
    // Clear pixels have zero alpha. Fill uncovered subpixels with the sky
    // before temporal accumulation, even when the centre hits a fine branch.
    bool skyline=depth>=1.;
    if(!skyline && scene.a<.999 && ray.y>.01){
        vec2 px=vec2(pixelSize.x,0.), py=vec2(0.,pixelSize.y);
        skyline=max(max(texture(depthMap,uv+px).r,texture(depthMap,uv-px).r),
                    max(texture(depthMap,uv+py).r,texture(depthMap,uv-py).r))>=1.;
    }
    if(skyline){
        vec2 sky=ray.xz/max(.04,ray.y+.09);
        float cloud=noise(sky*1.9)*.48+noise(sky*4.6)*.26+noise(sky*13.)*.13
                   +noise(sky*28.)*.08+noise(sky*65.)*.05;
        raw=mix(vec3(.47,.525,.601),vec3(.82,.81,.792),smoothstep(.24,.74,cloud));
        raw=mix(horizon,raw,smoothstep(.02,.31,ray.y));
        raw+=vec3(1.,.85,.58)*pow(forwardLight,48.)*.23;
        raw=scene.rgb+raw*(1.-scene.a);
    }
    // Integrate sun visibility along the camera ray in light space.
    float jitter=hash(gl_FragCoord.xy+phase.x*17.);
    float reach=min(distanceM,49.);
    float scatter=0.;
    vec3 q0=(shadow*vec4(eye,1.)).xyz*.5+.5;
    vec3 dq=(shadow*vec4(ray*reach,0.)).xyz*.5;
    for(int i=0;i<24;i++){
        float t=(float(i)+jitter)/24.;
        vec3 q=q0+t*dq;
        float lit=step(q.z,texture(sunMap,q.xy).r);
        if(max(abs(q.x-.5),abs(q.y-.5))>.5) lit=.5;
        scatter+=lit*exp(-.043*t*reach);
    }
    scatter*=reach/24.*(.0012+.009*pow(forwardLight,5.));
    // Low ribbon of fog in the saddle behind the foreground stand.
    float fogBank=0.;
    for(int i=0;i<12;i++){
        float t=(float(i)+jitter)/12.;
        vec3 p=eye+ray*t*min(distanceM,115.);
        float envelope=smoothstep(46.,68.,-p.z)*(1.-smoothstep(74.,91.,-p.z));
        float drift=noise(p.xz*.041)+.35*noise(p.xz*.13);
        float y=(p.y-2.2-2.8*drift)/(1.05+.85*drift);
        fogBank+=envelope*exp(-y*y)*(.12+.96*drift)*(.31+.69*noise(p.xz*.075));
    }
    float mist=.0034*distanceM+.42*smoothstep(109.,158.,distanceM);
    mist+=fogBank*min(distanceM,115.)*.0041;
    horizon+=vec3(.137)*smoothstep(.05,1.4,fogBank);
    float fog=depth>=1. ? 0. : 1.-exp(-mist);
    // Local contact term from depth differences around the receiver.
    float occlusion=0.;
    if(distanceM<28. && depth<1.){
        vec2 pixel=1./vec2(textureSize(depthMap,0));
        vec2 tap=vec2(cos(jitter*6.28),sin(jitter*6.28));
        for(int i=0;i<12;i++){
            tap=mat2(-.737,.675,-.675,-.737)*tap;
            float radius=min(26.,94./distanceM)*(.14+.072*float(i));
            float nearDepth=texture(depthMap,uv+pixel*tap*radius).r;
            float dz=(depth-nearDepth)*distanceM*distanceM/.08;
            occlusion+=smoothstep(.035,.13,dz)*(1.-smoothstep(.15,.56,dz));
        }
    }
    // Bound high-frequency sharpening so a canopy edge cannot halo the sky.
    vec3 blur=vec3(0.);
    float support=0.;
    for(int axis=0;axis<4;axis++){
        vec2 offset=axis<2 ? vec2(1.,0.) : vec2(0.,1.);
        vec2 tap=uv+offset*pixelSize*(axis%2==0 ? 1. : -1.);
        vec4 neighbor=texture(imageMap,tap);
        float valid=step(.94,neighbor.a);
        blur+=neighbor.rgb*valid;
        support+=valid;
    }
    if(depth<1. && support>3.9 && scene.a>.96){
        vec3 detail=raw-blur/support;
        float strength=.44*(1.-smoothstep(.042,.16,length(detail)));
        raw+=clamp(detail*strength,vec3(-.049),vec3(.049));
    }
    raw*=1.-occlusion*(scene.a<.7 ? .013 : .026);
    vec3 rgb=mix(raw,horizon,fog)+vec3(1.,.846,.58)*scatter;
    rgb=(rgb-.38)*1.066+.383;
    rgb+=vec3(.016,.019,.023)*(1.-smoothstep(.0,.36,rgb.g));
    rgb*=1.-.32*dot(uv-.5,uv-.5);
    // Reproject into the previous jittered camera and reject depth discontinuities.
    vec4 old=previous*vec4(pos,1.);
    vec2 back=old.xy/old.w*.5+.5;
    float z=log2(1.+distanceM)/10.;
    // The foreground moves in camera space, independent of camera translation.
    bool foreground=!skyline && scene.a>.1 && scene.a<.35;
    if(foreground) back=uv;
    if(phase.y>.5 && old.w>0. && all(lessThan(abs(back-.5),vec2(.5)))){
        vec4 history=texture(historyMap,back);
        float delta=abs(history.a-z);
        float travel=length((back-uv)/pixelSize);
        vec3 lo=raw, hi=raw;
        vec2 pixel=1./vec2(textureSize(imageMap,0));
        for(int i=-1;i<=1;i++) for(int j=-1;j<=1;j++){
            vec3 s=texture(imageMap,uv+pixel*vec2(i,j)).rgb;
            lo=min(lo,s);
            hi=max(hi,s);
        }
        vec3 bounds=.019+.52*(hi-lo);
        float response=mix(.83,.57,smoothstep(1.,12.,travel));
        if(scene.a<.65 && depth<1.) response=foreground ? .68 : .59;
        vec3 prior=clamp(history.rgb,rgb-bounds,rgb+bounds);
        rgb=mix(rgb,prior,response*(1.-smoothstep(.006,.034,delta)));
    }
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
    color=vec4(rgb,z);
}
