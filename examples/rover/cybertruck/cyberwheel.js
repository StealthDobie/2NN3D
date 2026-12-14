'use strict';

// A seven-panel face over the existing wheel barrel. Measurements use the 432 mm
// tyre as the reference. Local X points outboard on the right-hand wheel.
globalThis.fitCyberWheels = function fitCyberWheels(T, truck) {
  const xyz = [], rgb = [], indices = [];
  const facets = 7, step = 2*Math.PI/facets;
  const origin = .275;
  const colour = new T.Color();
  const recess = 0x101318, wall = 0x1b2026, lip = 0x58606a, bevel = 0x747d87;
  const panel = 0x373c44, face = 0x353b44, hub = 0x30353c;
  function point(angle, x, radius, offset=0) {
    const c=Math.cos(angle), s=Math.sin(angle);
    return [x, radius*c-offset*s, radius*s+offset*c];
  }
  // Split the vertices across folds. Within a face the normals stay continuous.
  function polygon(tint, ...points) {
    const start = xyz.length/3;
    colour.setHex(tint);
    for (const p of points) {
      xyz.push(p[0]*.001,p[1]*.001,p[2]*.001);
      rgb.push(colour.r,colour.g,colour.b);
    }
    for (let i=2; i<points.length; i++) indices.push(start,start+i-1,start+i);
  }
  function band(tint, left, right) {
    for (let k=1; k<left.length; k++) {
      polygon(tint[k-1],left[k-1],right[k-1],right[k],left[k]);
    }
  }
  for (let i=0; i<facets; i++) {
    const a=origin+i*step, b=origin+(i+1)*step;
    // The underlying dish fills the narrow gaps between the upper panels.
    const dish = angle => [[202,0],[202,118],[193,289],[164,300]].map(
      ([x,r])=>point(angle,x,r));
    const A=dish(a), B=dish(b);
    polygon(recess,A[0],A[1],B[1]);
    polygon(recess,A[1],A[2],B[2],B[1]);
    polygon(wall,A[2],A[3],B[3],B[2]);
    // Recessed flat trapezoids between the ribs, with folded outer returns.
    const gap = (r,x,w) => [point(a,x,r,w), point(b,x,r,-w)];
    const sections = [gap(108,201,36),gap(115,207,38),gap(279,193,41),
                      gap(286,188,41),gap(288,163,41)];
    for (let j=1; j<sections.length; j++) {
      const [p,q]=sections[j-1], [u,v]=sections[j];
      polygon([wall,panel,lip,wall][j-1],p,u,v,q);
      for (const [k,l] of [[p,u],[v,q]]) {
        polygon(wall,k,l,[l[0]-9,l[1],l[2]],[k[0]-9,k[1],k[2]]);
      }
    }
    // Each spoke has a broad satin face, two chamfers and a second fold at the bead.
    const spoke = (r,x,w) => [
      point(a,x-22,r,-w-2),point(a,x-5,r,-w),point(a,x,r,-w+5),
      point(a,x,r,w-5),point(a,x-5,r,w),point(a,x-22,r,w+2)
    ];
    const rib = [spoke(100,208,32),spoke(107,217,34),spoke(280,203,37),
                 spoke(284,202,37),spoke(303,190,36),spoke(306,186,36),
                 spoke(307,166,35)];
    const rolls = [wall,face,bevel,0x414852,lip,wall];
    for (let j=1; j<rib.length; j++) {
      band([wall,lip,rolls[j-1],bevel,wall],rib[j-1],rib[j]);
    }
    // Seven-sided boss, double bevel, dark reveal and flush centre plug.
    const rim = [[202,121],[210,116],[215,80],[215,76],[209,71],
                 [208,68],[213,65],[214,60]];
    const tones = [wall,0x404751,lip,wall,recess,lip,0x464c56];
    const ring = angle=>rim.map(([x,r])=>point(angle,x,r));
    const first = ring(a-step/2), last = ring(a+step/2);
    for (let j=1; j<rim.length; j++) {
      polygon(tones[j-1],first[j-1],last[j-1],last[j],first[j]);
    }
    polygon(hub,point(a,214,0),first.at(-1),last.at(-1));
  }
  function finish() {
    const result = new T.BufferGeometry();
    result.setAttribute('position',new T.Float32BufferAttribute(xyz,3));
    result.setAttribute('color',new T.Float32BufferAttribute(rgb,3));
    result.setIndex(indices.slice());
    result.computeVertexNormals();
    xyz.length=rgb.length=indices.length=0;
    return result;
  }
  const geometry = finish();
  // A recessed valve in a gap between spokes. Keep it on the tyre when the
  // cover is removed. A narrow bright collar separates the cap and the stem.
  const valve=origin+4.5*step;
  const cap=(x,r)=>Array.from({length:12},(_,i)=>{
    const a=i*Math.PI/6;
    return point(valve,x,289+r*Math.cos(a),r*Math.sin(a));
  });
  const rings=[[153,10],[165,9,0x121416],[169,5,0x393b3e],[177,5,0x212427],
               [178,6,0x89939a],[184,6,0x32383e],[185,5,0x111419]];
  for(let i=1;i<rings.length;i++) {
    const a=cap(...rings[i-1]), b=cap(...rings[i]);
    for(let k=0;k<12;k++) {
      const j=(k+1)%12;
      polygon(rings[i][2],a[k],a[j],b[j],b[k]);
    }
  }
  polygon(0x687078,...cap(185,5));
  // Extend the alternating shoulder blocks over the sidewall. The grooves
  // face outboard and leave the original rolling circumference untouched.
  for (let i=0; i<40; i++) {
    const angle = i*2*Math.PI/40;
    const block = (x,r,offset,width) => [
      point(angle+offset,x-9,r,-width),point(angle+offset,x,r,-width+3),
      point(angle+offset,x,r,width-3),point(angle+offset,x-9,r,width)
    ];
    const rows = [block(158,i%2?360:347,.058,12),block(164,i%2?369:356,.068,14),
                  block(164,375,.077,16),block(161,378,.07,16),block(164,381,.065,16),
                  block(155,399,.055,19),block(149,406,.05,18)];
    for (let k=1; k<rows.length; k++) {
      const top=[0x373a3e,0x272a2f,0x15181c,0x393c40,0x2b2e32,0x202226][k-1];
      band([0x1c1e20,top,0x34363a],rows[k-1],rows[k]);
    }
    // Directional shoulder cuts follow the stagger of the outer tread.
    const cut=(r,offset,x)=>point(angle+offset,x,r);
    for (const d of [.021,.034]) {
      const p=cut(387,d+ .017,161.6), q=cut(393,d+.036,158);
      const a=cut(387,d+.021,161.6), b=cut(393,d+.040,158);
      polygon(0x121518,p,q,b,a);
    }
    // Narrow radial knurls between the sidewall mould marks and bead.
    if(Math.abs(Math.sin(angle))>.45) for(let k=0;k<7;k++) {
      const a=angle+k*.020;
      const base=point(a,158.4,313), end=point(a+.02,158.4,334);
      const lip=point(a+.024,159,334), foot=point(a+.004,159,313);
      polygon(0x383b3d,base,end,lip,foot);
      polygon(0x121519,foot,lip,point(a+.029,158,334),point(a+.009,158,313));
    }
  }
  const shoulders = finish();
  const coating = new T.MeshStandardMaterial({
    vertexColors:true, roughness:.42, metalness:.36, side:T.DoubleSide
  });
  coating.name = 'Satin graphite';
  return truck.userData.wheels.map(pivot=>{
    const tyre = pivot.children.find(node=>node.material?.name==='All-terrain rubber');
    const blocks = new T.Mesh(shoulders,tyre.material);
    blocks.name = 'Shoulder lugs';
    blocks.scale.x = Math.sign(pivot.position.x);
    pivot.add(blocks);
    const cover = new T.Mesh(geometry,coating);
    cover.name = 'Cyber' + pivot.name;
    cover.scale.x = Math.sign(pivot.position.x);
    pivot.add(cover);
    return cover;
  });
};
