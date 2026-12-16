in vec2 uv;
out vec4 color;
uniform highp sampler2D sunMap, imageMap, depthMap, historyMap;
uniform mat4 clip, previous, shadow;
uniform vec3 eye, sun, phase;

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
    vec3 raw=texture(imageMap,uv).rgb;
    if(depth>=1.){
        vec2 sky=ray.xz/max(.04,ray.y+.09);
        float cloud=noise(sky*1.9)*.48+noise(sky*4.6)*.26+noise(sky*13.)*.13
                   +noise(sky*28.)*.08+noise(sky*65.)*.05;
        raw=mix(vec3(.48,.565,.62),vec3(.856,.857,.852),smoothstep(.24,.74,cloud));
        raw=mix(horizon,raw,smoothstep(.02,.31,ray.y));
        raw+=vec3(1.,.85,.58)*pow(forwardLight,48.)*.23;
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
    float low=1.-smoothstep(-4.,9.,pos.y+noise(pos.xz*.038)*4.);
    float mist=.0072*distanceM+low*smoothstep(20.,80.,distanceM)*1.14;
    mist+=.52*smoothstep(95.,153.,distanceM);
    float fog=depth>=1. ? 0. : 1.-exp(-mist);
    vec3 rgb=mix(raw,horizon,fog)+vec3(1.,.846,.58)*scatter;
    rgb=(rgb-.38)*1.032+.37;
    rgb*=1.-.32*dot(uv-.5,uv-.5);
    // Reproject into the previous jittered camera and reject depth discontinuities.
    vec4 old=previous*vec4(pos,1.);
    vec2 back=old.xy/old.w*.5+.5;
    float z=log2(1.+distanceM)/10.;
    if(phase.y>.5 && old.w>0. && all(lessThan(abs(back-.5),vec2(.5)))){
        vec4 history=texture(historyMap,back);
        float delta=abs(history.a-z);
        vec3 lo=raw, hi=raw;
        vec2 pixel=1./vec2(textureSize(imageMap,0));
        for(int i=-1;i<=1;i++) for(int j=-1;j<=1;j++){
            vec3 s=texture(imageMap,uv+pixel*vec2(i,j)).rgb;
            lo=min(lo,s);
            hi=max(hi,s);
        }
        vec3 bounds=.026+.6*(hi-lo);
        vec3 prior=clamp(history.rgb,rgb-bounds,rgb+bounds);
        rgb=mix(rgb,prior,.84*(1.-smoothstep(.006,.039,delta)));
    }
    color=vec4(rgb,z);
}
