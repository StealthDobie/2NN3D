in vec2 uv;
out vec4 color;
uniform highp sampler2D sunMap, imageMap, depthMap, historyMap;
uniform mat4 clip, previous, shadow;
uniform vec3 eye, sun, phase;
uniform highp sampler2D clouds;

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
        vec2 sphere=vec2(.345+atan(ray.x,-ray.z)/6.2831853,
                         clamp(asin(clamp(ray.y,0.,1.))*.63662,.001,.999));
        raw=textureLod(clouds,sphere,0.).rgb*vec3(.93,.965,1.);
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
    // Integrate low, patchy mist only in the section of the ray crossing
    // the valley. A changing ceiling and thinning base leave holes over ridges.
    float mist=.00264*distanceM+.34*smoothstep(104.,164.,distanceM);
    float bank=0.;
    if(ray.z<-.1 && pos.z< -37.){
        float start=max(0.,(-37.-eye.z)/ray.z);
        float reachFog=min(distanceM,(-113.-eye.z)/ray.z)-start;
        for(int i=0;i<14;i++){
            float t=start+reachFog*(float(i)+jitter)/14.;
            vec3 p=eye+t*ray;
            vec2 flow=p.xz*vec2(.027,.049);
            float pockets=noise(flow)+.35*noise(flow*2.91+.07*p.y);
            float level=1.3+pockets*4.3+2.1*sin(p.x*.097+p.z*.063);
            float top=1.-smoothstep(level-2.8,level+2.4,p.y);
            float bottom=smoothstep(-6.,-1.,p.y);
            float fade=smoothstep(37.,58.,-p.z)*(1.-smoothstep(86.,110.,-p.z));
            bank+=top*bottom*fade*smoothstep(.32,1.03,pockets);
        }
        mist+=bank*reachFog*.0023;
        horizon+=vec3(.096,.093,.078)*smoothstep(.9,4.,bank);
    }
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
    color=vec4(rgb,z);
}
