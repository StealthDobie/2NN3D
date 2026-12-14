'use strict';

// Capture the starting landscape at higher resolution while parked. Blend to
// Orbit Rush's rolling probe once the truck leaves the capture position.
globalThis.rangeLighting = function rangeLighting(T,scene,renderer,model) {
  const {car,paint,glass,light}=model;
  const size=matchMedia('(pointer:coarse)').matches?192:384;
  const buffer=new T.WebGLCubeRenderTarget(size,{
    generateMipmaps:true,minFilter:T.LinearMipmapLinearFilter
  });
  const eye=new T.CubeCamera(.25,20000,buffer);
  const dome=scene.children.find(o=>o.renderOrder===999&&o.material?.isShaderMaterial);
  const anchor=new T.Vector3(), saved=new T.Vector3();
  const signals=rangeLenses(T,model);
  // The contact shadow is evaluated on the terrain itself, with no floating decal.
  const ground=scene.children.find(o=>o.name==='Range terrain 1 m')?.material;
  if(ground?.isShaderMaterial) {
    ground.fragmentShader=ground.fragmentShader.replace('color*=(1.-under*.79)*(1.-tires*.88);',`
      vec2 chassis=max(abs(q)-vec2(.77,2.41),vec2(0.));
      vec2 wheelPatch=(abs(q)-vec2(.91,1.76))*vec2(1.48,1.);
      float shadeBelow=1.-smoothstep(.06,.84,length(chassis));
      float treadAO=1.-smoothstep(.18,.68,length(wheelPatch));
      color*=(1.-under*.81)*(1.-tires*.89)*(1.-.72*shadeBelow)*(1.-.55*treadAO);
    `);
    ground.needsUpdate=true;
  }
  const uniforms={
    localSky:{value:buffer.texture},localStrength:{value:1},blackWrap:{value:0},
    bodyFrame:{value:car.matrixWorld}
  };
  let valid=false;
  function capture() {
    car.getWorldPosition(anchor);
    eye.position.copy(anchor).y+=1.34;
    if (dome) {
      saved.copy(dome.position);
      dome.position.copy(eye.position);
    }
    car.visible=false;
    try {
      eye.update(renderer,scene);
      valid=true;
    } finally {
      car.visible=true;
      if(dome)dome.position.copy(saved);
    }
  }
  renderer.domElement.addEventListener('webglcontextrestored',()=>{valid=false;});
  function update(d) {
    signals.value=d.braking?1:0;
    const distance=Math.hypot(d.x-anchor.x,d.z-anchor.z);
    if(!valid || distance>600 || (distance>19 && Math.abs(d.speed)<.5)) {
      capture();
      uniforms.localStrength.value=1;
    } else {
      uniforms.localStrength.value=1-T.MathUtils.smoothstep(distance,4,22);
    }
  }
  function setBlack(on) {
    uniforms.blackWrap.value=Number(on);
    model.setFinish(on);
  }
  setBlack(false);
  const common = `
    vec3 eyeDir=normalize(vViewPosition);
    vec3 ray=inverseTransformDirection(reflect(-eyeDir,normal),viewMatrix);
    vec3 worldNormal=inverseTransformDirection(normal,viewMatrix);
    float incidence=clamp(dot(eyeDir,normal),0.,1.);
    float grazing=pow(1.-incidence,4.);
    vec3 rel=mat3(bodyFrame)*bodyPoint-vec3(0.,1.34,0.);
    vec3 direction=normalize(ray+rel/25.);
    float nearby=max(localStrength,1.-probeMix);
  `;
  const pane = `
    vec3 reflection=landscape(direction,.22,nearby);
    float tint=clamp(diffuseColor.b*4.,.21,.9);
    float edge=.335+.62*grazing;
    float top=smoothstep(1.12,1.85,bodyPoint.y);
    vec3 neutral=mix(reflection,vec3(dot(reflection,vec3(.24,.67,.09))),.87);
    outgoingLight=neutral*vec3(.54,.74,1.)*edge*(.48+.75*top)
                 +vec3(.006,.014,.026)*top+outgoingLight*.066;
    diffuseColor.a=clamp(1.03-.197*tint+.37*grazing,.77,.98);
  `;
  const panel = `
    // Blur the reflected terrain along the grain, keeping the folded edges crisp.
    float bias=mix(3.35,4.35,blackWrap);
    vec3 reflected=.5*landscape(direction,bias,nearby)
      +.25*landscape(direction+vec3(0.,.065,0.),bias,nearby)
      +.25*landscape(direction-vec3(0.,.065,0.),bias,nearby);
    float elevation=smoothstep(-.42,.25,ray.y);
    vec3 skyTint=mix(vec3(.175,.154,.135),vec3(.58,.68,.82),elevation);
    float h=bodyPoint.y;
    float floorAO=.36+.64*smoothstep(.34,1.14,h);
    float top=max(0.,worldNormal.y);
    vec3 chrome=mix(vec3(dot(reflected,vec3(.2126,.7152,.0722))),reflected,.31);
    float horizon=smoothstep(-.38,.36,ray.y+(h-.77)*.45);
    float glint=1.-smoothstep(.005,.224,abs(ray.y-.005+(h-.77)*.21));
    vec3 sweep=mix(vec3(.063,.057,.055),vec3(.34,.387,.465),horizon);
    vec3 steelHue=mix(vec3(1.06,1.022,.95),vec3(.927,.965,1.03),horizon);
    vec3 stainless=outgoingLight*.34+.34*chrome*steelHue+sweep*.67;
    stainless+=vec3(.085,.088,.095)*glint+chrome*(.2*grazing+.11*top);
    stainless*=mix(.83,1.,smoothstep(.24,.55,diffuseColor.r));
    vec3 satin=outgoingLight*.39+chrome*(.039+.205*grazing+.042*top)+skyTint*.014;
    satin+=vec3(.006,.008,.012)*glint;
    float fold=smoothstep(.03,.25,worldNormal.y);
    satin+=vec3(.026,.032,.042)*fold;
    stainless+=vec3(.069,.089,.121)*fold;
    // Occlusion along the fender lips and below the mirrors. Use the
    // body frame so the shade stays attached as the suspension rolls.
    vec2 door=vec2(bodyPoint.z,h);
    float flank=smoothstep(.81,.95,abs(bodyPoint.x));
    float archX=abs(abs(bodyPoint.z+.025)-1.755);
    float arch=max(max(archX-.58,h-1.034),dot(vec2(archX-.318,h-1.034),vec2(.778,.628)));
    float shade=(1.-smoothstep(.001,.082,arch))*flank;
    vec2 mirror=(door-vec2(-1.05,1.193))*vec2(5.8,9.);
    shade+=.54*flank*exp(-dot(mirror,mirror));
    float edgeShade=1.-.28*min(1.,shade);
    outgoingLight=mix(stainless,satin,blackWrap)*floorAO*edgeShade;
    // Keep the narrow panel cuts visible in reflections on both finishes.
    outgoingLight*=mix(.48,1.,smoothstep(.32,.67,vColor.r));
    vec3 hot=max(outgoingLight-.77,0.);
    outgoingLight+=hot/(1.+hot*4.3)-hot;
  `;
  for(const mat of [paint,glass]) {
    const isGlass=mat===glass;
    mat.customProgramCacheKey=()=>isGlass?'range-glass':'range-brush';
    mat.onBeforeCompile=shader=>{
      Object.assign(shader.uniforms,uniforms);
      bindPaintProbe(car,shader);
      shader.vertexShader='varying vec3 bodyPoint;\n'+shader.vertexShader.replace(
        '#include <begin_vertex>', '#include <begin_vertex>\nbodyPoint=position;');
      shader.fragmentShader=window.paintProbeGLSL+`
        varying vec3 bodyPoint;
        uniform mat4 bodyFrame;
        uniform samplerCube localSky;
        uniform float localStrength,blackWrap;
        vec3 landscape(vec3 d, float bias, float localWeight) {
          vec3 landscapeColor=textureLod(localSky,d,bias).rgb;
          if(localWeight<.999) {
            landscapeColor=mix(samplePaintProbe(d,max(bias-1.6,0.)),landscapeColor,localWeight);
          }
          return landscapeColor;
        }
      `+shader.fragmentShader.replace('#include <opaque_fragment>',
        common+(isGlass?pane:panel)+'\n#include <opaque_fragment>');
    };
    mat.needsUpdate=true;
  }
  light.onBeforeCompile=shader=>{
    shader.fragmentShader=shader.fragmentShader.replace('#include <opaque_fragment>',`
      outgoingLight=diffuseColor.rgb*1.42+.05*outgoingLight;
      #include <opaque_fragment>
    `);
  };
  light.customProgramCacheKey=()=>'range-lights';
  return {update,setBlack};
};

// Narrow bloom follows each lens on the truck. Depth testing keeps the glow
// behind occluders and the direction test prevents it shining through the cab.
function rangeLenses(T,{car,clearance,frontLenses}) {
  const brake={value:0};
  const positions=[], colors=[], fields=[], indices=[];
  function lens(path,depth,hex,axis=0,rear=0) {
    const color=new T.Color(hex);
    const start=path[0][axis], end=path[path.length-1][axis];
    const center=(start+end)/2, half=Math.abs(end-start)/2;
    for(let j=0;j<path.length;j++) {
      const p=path[j].slice();
      // Only extend the ends. The other vertices lie on the lens creases.
      if(j===0 || j===path.length-1) p[axis]+=Math.sign(p[axis]-center)*depth;
      const i=positions.length/3;
      for(const v of [-1,1]) {
        positions.push(p[0],p[1]+v*depth,p[2]);
        colors.push(color.r,color.g,color.b);
        fields.push((p[axis]-center)/depth,v,half/depth,rear);
      }
      if(j) indices.push(i-2,i-1,i,i,i-1,i+1);
    }
  }
  for(const {path,radius} of frontLenses) lens(path,radius,0xf5f8fc);
  lens([[-.965,1.257,2.84],[.965,1.257,2.84]],.11,0xff1612,0,1);
  for (const s of [-1,1]) {
    lens([[s*1.096,.683,-2.33],[s*1.096,.683,-2.254]],.079,0xff8a05,2);
    lens([[s*.988,.612,2.558],[s*.988,.612,2.668]],.074,0xff0b05,2,1);
  }
  const g=new T.BufferGeometry();
  g.setAttribute('position',new T.Float32BufferAttribute(positions,3));
  g.setAttribute('tint',new T.Float32BufferAttribute(colors,3));
  g.setAttribute('field',new T.Float32BufferAttribute(fields,4));
  g.setIndex(indices);
  const mat=new T.ShaderMaterial({
    uniforms:{brake},blending:T.AdditiveBlending,transparent:true,
    side:T.DoubleSide,depthWrite:false,forceSinglePass:true,
    vertexShader:`
      attribute vec3 tint;
      attribute vec4 field;
      varying vec3 rgb;
      varying vec4 band;
      varying float facing;
      void main(){
        vec4 mv=modelViewMatrix*vec4(position,1.);
        vec3 dir=abs(position.z)>2.75 ? vec3(0.,0.,sign(position.z)) : vec3(sign(position.x),0.,0.);
        facing=smoothstep(0.,.48,dot(normalMatrix*dir,normalize(-mv.xyz)));
        rgb=tint; band=field; gl_Position=projectionMatrix*mv;
      }`,
    fragmentShader:`
      varying vec3 rgb;
      varying vec4 band;
      varying float facing;
      uniform float brake;
      void main(){
        float d=length(vec2(max(abs(band.x)-band.z,0.),band.y));
        float weight=.35*exp(-4.*d)+.3*exp(-13.*d*d);
        weight*=mix(1.,.71+brake,band.w)*facing;
        gl_FragColor=vec4(rgb,weight);
      }`
  });
  const mesh=new T.Mesh(g,mat);
  mesh.position.y=clearance;
  mesh.name='Lens bloom';
  mesh.renderOrder=5;
  car.add(mesh);
  return brake;
}
