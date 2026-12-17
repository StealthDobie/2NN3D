in vec3 a_position, a_normal;
in vec2 a_uv;
in vec4 a_tangent;
uniform mat4 clip, camera;
uniform vec3 walk, clockSec;
uniform vec3 patrol, motion;
out vec3 pos, normal, tint, local;
out vec2 uv;
flat out int kind;

void main(){
    kind = int(a_tangent.w+.5);
    tint = a_tangent.xyz;
    pos = a_position;
    local = a_position;
    normal = a_normal;
    uv = a_uv;
    if(kind >= 3 && kind <= 5){
        uv = uv*.994+.003;
        uv.x = uv.x*.25 + (kind==3 ? 0. : .25);
        if(kind!=3) uv.y = uv.y*.5 + (kind==4 ? .5 : 0.);
    }
    if(kind==7) uv.x = .502+.496*uv.x;
    if(kind>=9 && kind<=11){
        float phase=fract(motion.x+.25+.5*step(0.,pos.x));
        float leg=phase<.5 ? .2-.8*phase : mix(-.2,.2,smoothstep(.5,1.,phase));
        float weight = 1.-smoothstep(.03,.71,pos.y);
        float direction=tanh(20.*sin(motion.y));
        float lift=max(0.,-sin(6.283185*phase))*motion.z;
        pos.z += weight*leg*direction;
        pos.y += weight*.106*lift;
        pos.z += .072*lift*smoothstep(.05,.32,pos.y)*(1.-smoothstep(.34,.7,pos.y));
        pos.y += (1.-weight)*.019*cos(12.56637*motion.x)*motion.z;
        pos.x += .026*sin(6.283185*motion.x)*(1.-weight)*motion.z;
        float angle = 1.57+1.57*tanh(10.*sin(motion.y-.17));
        angle-=.47*(1.-smoothstep(0.,.31,motion.y));
        float sway=.04*sin(clockSec.x*1.82);
        angle+=sway*(1.-smoothstep(0.,.53,motion.z));
        pos.y+=.009*(1.-weight)*sin(clockSec.x*2.8);
        angle += patrol.z>0. ? .06 : -.34-.56*sin(.28*patrol.z);
        mat2 spin = mat2(cos(angle),-sin(angle),sin(angle),cos(angle));
        pos.xz = spin*pos.xz;
        normal.xz = spin*normal.xz;
        pos.y+=weight*pos.z*.064;
        pos += patrol;
    }
    if(kind==16){
        pos.y+=.084*sin(clockSec.x*2.67);
        pos.x+=.28*sin(clockSec.x*.62);
    }
    if(kind>=20){
        pos.xy+=vec2(.021,-.004)+walk.y*vec2(.009*sin(walk.x),.006*cos(walk.x*2.));
        pos.y+=.0022*sin(walk.z*1.9);
        pos=(camera*vec4(pos,1.)).xyz;
        normal=mat3(camera)*normal;
    }
    uv.y = 1.-uv.y;
    gl_Position = clip*vec4(pos,1.);
}
