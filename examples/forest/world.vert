in vec3 a_position, a_normal;
in vec2 a_uv;
in vec4 a_tangent;
uniform mat4 clip;
uniform vec3 patrol, motion;
out vec3 pos, normal, tint;
out vec2 uv;
flat out int kind;

void main(){
    kind = int(a_tangent.w+.5);
    tint = a_tangent.xyz;
    pos = a_position;
    normal = a_normal;
    uv = a_uv;
    if(kind >= 3 && kind <= 5){
        uv = uv*.994+.003;
        uv.x = uv.x*.25 + (kind==3 ? 0. : .25);
        if(kind!=3) uv.y = uv.y*.5 + (kind==4 ? .5 : 0.);
    }
    if(kind==7) uv.x = .502+.496*uv.x;
    if(kind>=9 && kind<=11){
        float leg = sign(pos.x)*sin(motion.x);
        float weight = 1.-smoothstep(.03,.71,pos.y);
        pos.z += weight*leg*.19;
        pos.y += weight*max(0.,sign(pos.x)*cos(motion.x))*.09*smoothstep(0.,.4,motion.x);
        pos.y += (1.-weight)*.021*cos(2.*motion.x);
        float angle = 1.57+1.57*tanh(13.*sin(motion.y-.11));
        angle -= .34-.46*cos(patrol.z*.115);
        mat2 spin = mat2(cos(angle),-sin(angle),sin(angle),cos(angle));
        pos.xz = spin*pos.xz;
        normal.xz = spin*normal.xz;
        pos += patrol;
    }
    uv.y = 1.-uv.y;
    gl_Position = clip*vec4(pos,1.);
}
