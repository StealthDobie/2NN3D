'use strict';

// Both the standalone model and the game build from these parts, in metres.
// Keep the original track, axle origins, underbody, bed and light controller.
globalThis.buildRangeTruck = function buildRangeTruck(T,live=false) {
  const car = buildCybertruck(0xe1e5e7, true);
  refineWheels(car,28);
  const covers = fitCyberWheels(T,car);
  const original = Object.fromEntries(car.children.filter(n=>n.isMesh).map(n=>[n.material.name,n]));
  for(const [name,node] of Object.entries(original)) node.name='Body '+name;
  for(const hub of car.userData.wheels) {
    for(const mesh of hub.children) if(!mesh.name) mesh.name=mesh.material.name;
  }
  const paint = original.Paint.material;
  const sides = [-1,1];
  const belt = z=>1.041+.039*(z+2.77);
  const peak = z=>1.817+(z+.29)*(z<-.29?.759/2.48:-.511/3.05);
  const sideX = (z,y)=>.997-.335*(y-belt(z));
  const tint = new T.Color();
  function material(name, roughness, metalness) {
    const m = new T.MeshStandardMaterial({vertexColors:true,roughness,metalness,side:T.DoubleSide});
    m.name=name;
    return m;
  }
  const buffers=[];
  function batch(name, mat) {
    const pos=[], rgb=[], indices=[];
    function face(hex,...points) {
      const start=pos.length/3;
      tint.setHex(hex);
      for (const p of points) {
        pos.push(...p);
        rgb.push(tint.r,tint.g,tint.b);
      }
      for (let i=2;i<points.length;i++) indices.push(start,start+i-1,start+i);
    }
    function strip(hex,a,b,loop=false) {
      for(let i=0;i<(loop?a.length:a.length-1);i++) {
        const j=(i+1)%a.length;
        face(hex,a[i],a[j],b[j],b[i]);
      }
    }
    function box(hex,x,y,z,w,h,d) {
      const ring = Y=>[[x-w/2,Y,z-d/2],[x+w/2,Y,z-d/2],[x+w/2,Y,z+d/2],[x-w/2,Y,z+d/2]];
      const a=ring(y-h/2), b=ring(y+h/2);
      strip(hex,b,a,true);
      face(hex,...a);
      face(hex,...b.reverse());
    }
    buffers.push(()=>{
      const g=new T.BufferGeometry();
      g.setAttribute('position',new T.Float32BufferAttribute(pos,3));
      g.setAttribute('color',new T.Float32BufferAttribute(rgb,3));
      g.setIndex(indices);
      g.computeVertexNormals();
      const node=new T.Mesh(g,mat);
      node.name=name;
      car.add(node);
    });
    return {face,strip,box,mat};
  }
  const steel=batch('Folded body panels',paint);
  const trim=batch('Seals and reveals',material('Seals',.61,.115));
  const mould=batch('Wheel arch mouldings',material('Graphite mouldings',.39,.33));
  const bright=batch('Machined edges',material('Anodized aluminium',.275,.72));
  const inside=batch('Cabin',material('Cabin upholstery',.82,.02));
  const windows=batch('Panoramic glazing',material('Laminated glass',.075,.18));
  const blackout=0x080b0f, rubber=0x171b20, alloy=0x727981, face=0x353b43;
  const white=0xffffff;
  const projector=p=>p.y>.545 && p.y<.674 && p.z< -2.79 && p.x>.535;
  const lightBar=p=>p.y>.92 && p.z< -2.675;
  const doorSkin=p=>p.x>.922 && p.y>.30 && p.y<1.265 && p.z>=-1.271 && p.z<=1.221;
  const doorGap=p=>p.x>.94 && p.y>.4 && p.y<belt(p.z)+.01 && p.z>-1.1 && p.z<1.11;

  // Open the opaque shell under the old windows. Select faces by their shape,
  // never by a triangle number, so retessellating the other panels is safe.
  function removeFaces(mesh, match) {
    const g=mesh.geometry, p=g.attributes.position, old=g.index.array, next=[];
    for(let i=0;i<old.length;i+=3) {
      const tri=[old[i],old[i+1],old[i+2]];
      const pts=tri.map(j=>({x:Math.abs(p.getX(j)),y:p.getY(j),z:p.getZ(j)}));
      if(!match(pts)) next.push(...tri);
    }
    g.setIndex(next);
  }
  removeFaces(original.Paint,v=>
    v.every(doorSkin) || v.every(lightBar) ||
    (v.every(p=>p.z< -1.91 && p.y>=1.05) && v.some(p=>p.z< -2.75)) ||
    v.every(p=>p.z< -2.765 && p.y>.57 && p.y<.98) ||
    (v.some(p=>p.y>1.30 && Math.abs(p.y-peak(p.z))<.003 && p.x>.762) && v.some(p=>Math.abs(p.y-belt(p.z))<.003)) ||
    v.every(p=>p.y>1.145 && p.x>.76 && p.z>-1.11 && p.z<1.12));
  removeFaces(original.Glass,v=>v.every(projector) || v.every(lightBar) ||
    v.every(p=>p.y>1.1 && p.z<1.4 && p.x<1.01));
  removeFaces(original.Trim,v=>
    v.every(projector) || v.every(lightBar) || v.every(doorGap) ||
    (v.every(p=>p.y>1.30 && p.z<.8) && v.some(p=>p.x<.001)) ||
    v.every(p=>p.x>.765 && p.x<1.016 && p.y>1.095 && p.z>-2.26 && p.z<1.12) ||
    (v.every(p=>p.y<1.085) && v.some(p=>p.x>1.029)));
  // Replace the old side marker quads without reshuffling live brake colours.
  removeFaces(original.Lamp,v=>v.every(projector) || v.every(lightBar) ||
    v.every(p=>p.x>1.045 && p.y>.76 && p.y<.82));

  // Sloped window frames with an actual opening. The two separate pieces
  // at the roof apex leave a fine line across the laminated glass.
  for (const s of sides) {
    const side=(z,y,h=0)=>[s*(sideX(z,y)+h),y,z];
    const base=(z,h=0,dx=0)=>side(z,belt(z)+.051+h,dx);
    const high=(z,h=0,dx=0)=>side(z,peak(z)-.06+h,dx);
    const low=z=>side(z,belt(z));
    const edge=z=>side(z,peak(z));
    const edgeIn=z=>[s*(sideX(z,peak(z))-.021),peak(z)+.005,z];

    // Cut each gap into the sheet. Shared edges keep the 3.4 mm joint flush
    // through the shoulder, tapering to a fine line below the lower fold.
    const section=(z,top=z,d=0)=>[
      [s*.9305,.314,z+d*.45], [s*.959,.556+.039*(z+d),z+d],
      low(z+d), base(top+d)
    ];
    // The original fenders end in a straight edge. Run the lower fold out
    // precisely on that edge to close the body behind the arch mouldings.
    function fenderJoin(z) {
      const row=section(z);
      const [foot,fold,shoulder]=row;
      const u=(fold[1]-foot[1])/(shoulder[1]-foot[1]);
      fold[0]=foot[0]+u*(shoulder[0]-foot[0]);
      return row;
    }
    let prev=fenderJoin(-1.27);
    for(const [z,top] of [[-1.012,-1.019],[.044,.034],[1.066,1.061]]) {
      const a=section(z,top,-.0017), b=section(z,top,.0017);
      steel.strip(white,prev,a);
      steel.strip(0x949697,a,b);
      prev=b;
    }
    const rear=section(1.085);
    steel.strip(white,prev,rear);
    steel.strip(white,rear.slice(0,3),fenderJoin(1.22));
    steel.face(white,low(-2.25),low(-1.27),base(-1.27),base(-2.25));

    const stations=[-2.25,-1.912,-1.018,-.29,.032,1.085];
    for(let i=1;i<stations.length;i++) {
      const l=stations[i-1], r=stations[i];
      bright.face(alloy,base(l),base(r),base(r,.004,.003),base(l,.004,.003));
      steel.face(white,edge(l),edge(r),edgeIn(r),edgeIn(l));
      steel.face(white,high(l),high(r),edge(r),edge(l));
      trim.face(rubber,high(l),high(r),high(r,-.012,.003),high(l,-.012,.003));
      trim.face(blackout,base(l,.004,.003),base(r,.004,.003),base(r,.019,.004),base(l,.019,.004));
      trim.face(0x353b43,base(l,.017,.005),base(r,.017,.005),base(r,.021,.003),base(l,.021,.003));
    }
    steel.face(white,low(-2.77),low(-2.25),edge(-2.25),edge(-2.77));
    steel.face(white,low(1.085),low(2.76),edge(2.76),edge(1.085));
    steel.face(white,edge(1.085),edge(2.76),edgeIn(2.76),edgeIn(1.085));
    // The original outer and inner roof rails have a narrow rolled return.
    steel.face(white,edge(-2.77),edge(-2.25),edgeIn(-2.25),edgeIn(-2.77));
    const pane=(z0,z1,u0,u1,part,hex,offset=.0025)=>{
      const a=base(z0,.018,offset), b=base(z1,.018,offset);
      const c=high(u1,-.011,offset), d=high(u0,-.011,offset);
      part.face(hex,a,b,c,d);
    };
    pane(-2.25,-2.135,-2.25,-2.135,trim,blackout);
    pane(-2.135,-1.036,-2.135,-.999,windows,0x526372);
    pane(-1.036,-1.017,-.999,-.98,trim,blackout,.005);
    pane(-1.017,-.29,-.98,-.29,windows,0x526372);
    pane(-.29,-.024,-.29,-.064,windows,0x526372);
    pane(-.024,.092,-.064,.052,trim,0x151a20,.004);
    pane(.092,.948,.052,.912,windows,0x2a3b48);
    pane(.948,.961,.912,.925,trim,blackout,.004);
    pane(.961,1.056,.925,1.012,windows,0x2a3b48);
    pane(1.056,1.085,1.012,1.085,trim,blackout,.004);
    for(const [z,u] of [[-1.019,-.982],[.034,-.006],[1.061,1.017]]) {
      trim.face(blackout,base(z-.003,.018,.006),base(z+.003,.018,.006),
                high(u+.003,-.011,.006),high(u-.003,-.011,.006));
    }
    for(const [z,v] of [[.006,.05],[1.051,.085]]) {
      const button=(d,h)=>base(z+d,v+h,.009);
      trim.face(blackout,button(-.015,0),button(.015,0),button(.015,.05),button(-.015,.05));
      bright.face(0x92979c,button(-.005,.018),button(.005,.018),button(.005,.021),button(-.005,.021));
    }
  }
  function roofPanel(a,b,w0,w1,front) {
    const strip=(f,t,part,hex)=>{
      const section=u=>{
        const z=a+(b-a)*u, w=w0+(w1-w0)*u;
        const y=peak(z)+.013;
        return [[-w,y,z],[w,y,z]];
      };
      part.strip(hex,section(f),section(t));
    };
    strip(0,.032,trim,blackout);
    strip(.032,.968,windows,front?0x5f7483:0x263744);
    strip(.968,1,trim,blackout);
    for(const s of sides) {
      const p=(w,z,x,h)=>[s*(w+x),peak(z)+h,z];
      trim.face(blackout,p(w0,a,0,.013),p(w1,b,0,.013),p(w1,b,.023,.008),p(w0,a,.023,.008));
      trim.face(rubber,p(w0,a,.022,.008),p(w1,b,.022,.008),p(w1,b,.027,.003),p(w0,a,.027,.003));
    }
  }
  roofPanel(-1.92,-.29,.806,.676,true);
  roofPanel(-.29,.768,.676,.74,false);
  for(const z of [-1.913,-.29,.766]) {
    const w=z<-.4?.913:z<0?.766:.841;
    trim.box(blackout,0,peak(z)-.012,z,w*2,.044,.024);
  }
  for(const s of sides) {
    // Black ceramic borders along the inside of the roof rail and A pillar.
    const rail=(z,dx,dy)=>[s*(sideX(z,peak(z))+dx),peak(z)+dy,z];
    for(const [a,b] of [[-1.913,-.29],[-.29,.77]]) {
      trim.face(rubber,rail(a,-.104,.001),rail(b,-.104,.001),
                rail(b,-.036,-.072),rail(a,-.036,-.072));
    }
    trim.box(blackout,s*.802,1.33,.993,.074,.481,.067);
  }

  // Dashboard, door cards and a full bench behind the two front seats.
  // Rounded rectangular sections give the upholstery a padded silhouette.
  const lining=0x161b21, leather=0x424a52, piping=0x777d82;
  function cushion(x,z,sections,color) {
    const rings=sections.map(([y,w,d,lean])=>Array.from({length:20},(_,i)=>{
      const a=2*Math.PI*i/20;
      const curve=t=>Math.sign(t)*Math.pow(Math.abs(t),.47);
      return [x+w*curve(Math.cos(a)), y, z+lean+d*curve(Math.sin(a))];
    }));
    for(let k=1;k<rings.length;k++)inside.strip(color,rings[k],rings[k-1],true);
    inside.face(color,...rings.at(-1).reverse());
    inside.face(lining,...rings[0]);
  }
  inside.box(lining,0,.69,-.115,1.84,.18,2.44);
  inside.box(0x1b2022,0,1.122,1.10,1.8,.07,.13);
  inside.face(0x0a0e13,[-.84,1.1,1.069],[.84,1.1,1.069],[.795,1.657,.77],[-.795,1.657,.77]);
  for(const s of sides) {
    inside.box(lining,s*.898,.943,-.172,.08,.439,2.43);
    inside.box(0x3e4954,s*.866,1.076,-.172,.088,.039,2.43);
    inside.box(0x99b5c1,s*.867,1.093,-.172,.086,.006,2.43);
    inside.box(lining,s*.82,1.29,.013,.078,.642,.07);
    const x=s*.461, z=-.253;
    cushion(x,z,[[.762,.226,.24,0],[.834,.252,.263,0],[.862,.214,.23,0]],leather);
    cushion(x,z,[[.828,.218,.091,.164],[1.16,.245,.078,.238],
      [1.329,.209,.069,.271],[1.385,.147,.05,.29]],leather);
    for(const sign of sides) {
      cushion(x+sign*.187,z,[[.841,.04,.08,.141],[1.102,.05,.079,.176],
        [1.288,.04,.069,.225],[1.333,.025,.039,.244]],0x303840);
      bright.box(alloy,x+sign*.062,1.399,z+.29,.012,.092,.012);
    }
    cushion(x,z,[[1.385,.113,.043,.275],[1.412,.133,.065,.271],[1.554,.126,.06,.301],
                [1.584,.091,.04,.307],[1.591,.067,.032,.309]],leather);
    inside.box(piping,x,1.373,z+.235,.26,.005,.009);
  }
  cushion(0,.66,[[.79,.77,.23,0],[.88,.78,.23,0],[.909,.75,.191,0]],leather);
  cushion(0,.66,[[.83,.77,.077,.163],[1.31,.749,.068,.234],[1.35,.72,.057,.24]],0x2c343c);
  for(const x of [-.51,0,.51]) {
    cushion(x,.883,[[1.33,.084,.045,0],[1.355,.135,.073,0],[1.456,.129,.06,0],[1.477,.091,.043,0]],leather);
  }
  inside.box(lining,0,.919,-.348,.284,.309,1.004);
  inside.box(leather,0,1.066,-.109,.294,.065,.569);
  const dash=[[-1.905,1.28],[-1.522,1.22],[-1.128,1.193],[-.978,1.153],[-.978,1.109],[-1.117,.864]];
  for(let k=1;k<dash.length;k++) {
    const row=([z,y])=>[[-.872,y,z],[.872,y,z]];
    inside.strip([0x080b0e,0x20242a,0x353e46,0x757878,lining][k-1],row(dash[k-1]),row(dash[k]));
  }
  inside.box(0xb7d5eb,0,1.148,-.974,1.707,.004,.012);
  inside.box(blackout,0,1.109,-.849,.407,.249,.029);
  inside.box(0x374856,0,1.11,-.831,.39,.226,.011);
  inside.box(lining,-.455,1.085,-.884,.187,.114,.242);
  const hoop=(a,b)=>{
    const radius=.017*Math.cos(b);
    const x=Math.sign(Math.cos(a))*Math.pow(Math.abs(Math.cos(a)),.58)*(.181+radius);
    const y=Math.sign(Math.sin(a))*Math.pow(Math.abs(Math.sin(a)),.58)*(.124+radius);
    return [x-.455,1.13+y,-.716-y*.46+.017*Math.sin(b)];
  };
  const hand=i=>Array.from({length:8},(_,j)=>hoop(i*Math.PI/24,j*Math.PI/4));
  for(let i=0;i<48;i++)inside.strip(lining,hand(i),hand(i+1),true);
  inside.box(lining,-.455,1.12,-.711,.354,.045,.048);
  inside.box(leather,-.455,1.12,-.698,.163,.113,.062);
  inside.box(lining,0,1.642,-.661,.044,.122,.048);
  inside.box(lining,0,1.592,-.651,.259,.079,.037);
  // Housing of the front camera at the high point of the windscreen.
  inside.face(blackout,[-.199,1.823,-.303],[.199,1.823,-.303],[.066,1.75,-.54],[-.066,1.75,-.54]);
  inside.box(lining,0,1.748,-.35,.245,.094,.134);

  const lamps=batch('Light guides',material('Daylight running lights',.16,.08));
  // The hood, diffuser and folded steel meet along the same two creases.
  // At the ends, follow the fender cross section all the way to the bumper.
  function frontRow(x,y,z,endY) {
    const w=endY>belt(-2.77) ? sideX(-2.77,endY) : .931+.066*(endY-.322)/.719;
    return [[-w,endY,-2.77],[-x,y,z],[x,y,z],[w,endY,-2.77]];
  }
  const frontLenses=[];
  function guide(top,bottom,radius) {
    lamps.strip(0xfafcff,top,bottom);
    const path=top.map(([x,y,z],i)=>[x,(y+bottom[i][1])/2,z-.003]);
    frontLenses.push({path,radius});
  }
  const hood=frontRow(.65,1.058-.26*.1/.85,-2.87,peak(-2.77));
  steel.face(white,[-.915,1.318,-1.92],[.915,1.318,-1.92],...hood.slice().reverse());
  const diffuser=frontRow(.65,1.025,-2.871,1.055);
  const shoulder=frontRow(.65,1.014,-2.871,belt(-2.77));
  const lower=frontRow(.65,.984,-2.871,.999);
  const reveal=frontRow(.65,.974,-2.87,.989);
  const lip=frontRow(.683,.653,-2.852,.653);
  const recess=frontRow(.683,.65,-2.835,.65);
  steel.strip(0xe9ebec,hood,diffuser);
  lamps.strip(0xdde2e5,diffuser,shoulder);
  guide(shoulder,lower,.074);
  trim.strip(blackout,lower,reveal);
  steel.strip(white,reveal,lip);
  steel.strip(0xbfc1c3,lip,recess);
  trim.strip(blackout,recess,frontRow(.683,.587,-2.835,.587));

  // Recess the low beams into the shadow line above the bumper. The outer
  // position lamps turn with the corners and the projector cells face ahead.
  for(const s of sides) {
    const light=(x,y,inset=0)=>[s*x,y,-2.839+.233*Math.max(0,x-.683)+inset];
    const row=(a,b,y,d)=>[light(a,y,d),light(b,y,d)];
    const insert=(part,hex,a,b,h,d)=>part.strip(hex,row(a,b,.62+h,d),row(a,b,.62-h,d));
    insert(mould,0x44484b,.406,.672,.023,0);
    insert(trim,0x15181c,.409,.669,.020,-.001);
    for(let i=0;i<9;i++) {
      const x=.416+i*.028;
      insert(bright,0x68747b,x,x+.021,.009,-.002);
      insert(lamps,0x585e63,x+.005,x+.016,.004,-.003);
    }
    insert(mould,0x383b3e,.683,.941,.02,0);
    insert(trim,blackout,.686,.938,.017,-.001);
    guide(row(.691,.93,.63,-.002),row(.691,.93,.61,-.002),.042);
  }
  // Form the flares from bent sections with separate returns, shadow gaps
  // and a narrow chamfer on each side of the broad graphite face.
  for (const s of sides) {
    for (const z of [-1.78,1.73]) {
      const inner=[[-.514,.31],[-.484,.664],[-.279,.912],[.269,.912],[.48,.664],[.513,.31]];
      const outer=[[-.581,.304],[-.552,.701],[-.318,.996],[.308,.996],[.549,.701],[.58,.304]];
      const arch=(u,x)=>inner.map(([dz,y],i)=>{
        const h=y+u*(outer[i][1]-y);
        return [s*(x+.071*(h-.4)),h,z+dz+(outer[i][0]-dz)*u];
      });
      const bands=[
        [0,.58],[0,1.055,blackout],[.035,1.062,0x1b2128],[.088,1.064,0x60646a],
        [.86,1.047,0x4a5057],[.94,1.043,0x858d95],[1,1.036,0x464c52],
        [1,.975,0x23282f],[1,.918,0x10141a]];
      let last=arch(...bands[0]);
      for (const [u,x,c] of bands.slice(1)) {
        const row=arch(u,x);
        mould.strip(c,last,row);
        last=row;
      }
      // Narrow joints where the five production mouldings meet.
      for (let i=1;i<5;i++) {
        const left=arch(.035,1.065)[i], right=arch(.943,1.047)[i];
        const lip=([x,y,d])=>[x,y-.002,d+.003];
        trim.face(blackout,left,right,lip(right),lip(left));
      }
      const front=z<0, pos=z+(front?-.512:.509);
      const lamp=(y,d,dx)=>[s*(1.083+dx+(y-.68)*.071),y,pos+d];
      function marker(h,w,dx,part,hex) {
        const y=front?.683:.671;
        const l=front?-w:w, r=-l;
        part.face(hex,lamp(y-h,l,dx),lamp(y-h,r,dx),
                  lamp(y+h,r,dx),lamp(y+h,l,dx));
      }
      if (front) {
        marker(.023,.049,.002,trim,blackout);
        marker(.016,.042,.003,lamps,0xff8a0a);
        marker(.006,.039,.005,lamps,0xffce38);
      }
      // A small splash shield tapers behind the shoulder.
      const flap=(x,y,d)=>[s*x,y,z+d];
      trim.face(rubber,flap(.821,.418,.532),flap(1.043,.418,.532),
                flap(1.015,.204,.57),flap(.823,.228,.57));
    }
    const sill=(x,y,d)=>[s*x,y,d];
    const profile=[[.947,.413],[1.002,.411],[1.023,.397],[1.032,.321],[1.028,.311],
                   [1.027,.28],[1.008,.247],[.975,.243]];
    for (let i=1;i<profile.length;i++) {
      const row=([x,y])=>[sill(x,y,-1.219),sill(x,y,1.172)];
      mould.strip([0x12151b,0x45494d,0x22262a,0x0f1317,0x181e22,0x282e34,0x0b0e12][i-1],
                  row(profile[i-1]),row(profile[i]));
    }
    bright.strip(0x838a92,[sill(1.032,.307,-1.211),sill(1.032,.307,1.169)],
                          [sill(1.032,.311,-1.211),sill(1.032,.311,1.169)]);
    // Contrasting caps above the black mirror pedestals.
    const p=(x,y,z)=>[s*x,y,z];
    const peakA=p(1.222,1.38,-.941), peakB=p(1.037,1.406,-.901);
    const noseA=p(1.19,1.29,-1.14),noseB=p(1.054,1.297,-1.125);
    mould.face(0x4a4f56,peakA,peakB,noseB,noseA);
    mould.face(0x333941,noseA,peakA,p(1.227,1.265,-.942),p(1.193,1.263,-1.141));
    trim.face(rubber,noseA,noseB,p(1.046,1.253,-1.123),p(1.187,1.254,-1.137));
    // Small side-facing rear reflector above the bumper.
    trim.box(blackout,.967*s,.611,2.613,.014,.05,.159);
    lamps.box(0xe60c19,.977*s,.612,2.613,.01,.021,.121);
    // Sill seal.
    trim.face(blackout,p(.958,.403,-1.153),p(.958,.403,1.109),
              p(.958,.414,1.109),p(.958,.414,-1.153));
    mould.face(0x282d31,p(.953,.4,-1.175),p(.953,.4,1.15),
               p(.981,.41,1.15),p(.981,.41,-1.175));
    // Fender camera and its small recessed lens.
    mould.box(0x1a2026,s*1.088,.799,-1.371,.016,.033,.068);
    trim.box(0x090b10,s*1.098,.8,-1.364,.008,.023,.044);
    bright.box(0x283746,s*1.103,.8,-1.359,.003,.012,.011);
  }
  // Closely spaced dark fins and a small front camera in the air intake.
  for(let k=-22;k<=22;k++) {
    trim.box(0x1d2228,k*.021,.434,-2.907,.003,.166,.01);
  }
  trim.box(blackout,0,.537,-2.909,.078,.044,.015);
  bright.box(0x4d5156,0,.537,-2.92,.039,.031,.008);
  trim.box(0x0e171f,0,.537,-2.926,.028,.023,.008);
  // Slim shading lip and removable center cover at the rear.
  mould.box(0x181c21,0,.363,2.879,.61,.018,.026);
  trim.box(blackout,0,.294,2.841,.194,.086,.068);
  mould.box(0x292e32,0,.294,2.881,.18,.078,.017);
  for(const s of sides)bright.box(0x54585e,s*.073,.294,2.892,.009,.01,.006);
  if(live) finishTrailTruck(car);
  for(const complete of buffers) complete();
  // Raise only the sprung body. Hub origins stay at the rolling radius.
  const clearance=.036;
  for(const mesh of car.children) if(mesh.isMesh) mesh.geometry.translate(0,clearance,0);
  windows.mat.transparent=true;
  windows.mat.opacity=.76;
  windows.mat.depthWrite=false;
  lamps.mat.emissive.setHex(0x1b1d22);
  function setFinish(black) {
    paint.color.setHex(black?0x23262c:0xb8bbbd);
    paint.roughness=black?.46:.375;
    paint.metalness=black?.18:.89;
  }
  setFinish(false);
  return {car,covers,paint,glass:windows.mat,light:lamps.mat,frontLenses,clearance,setFinish};
};
