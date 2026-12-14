'use strict';

const $ = id => document.getElementById(id);
const T = THREE;
const modes = ['auto','sand','rock','snow','baja','locked'];
const descriptions = ['Sandstone and loose sand', 'Meadow tracks and dirt',
                      'Rock shelves and steep grades', 'Packed snow and ice'];
const views = ['Chase','Wide chase','Front left wheel','Front quarter','Rear axle','Side profile'];
const clamp = T.MathUtils.clamp;
const fmt = s => {
  const hundredths=Math.round(s*100);
  return Math.floor(hundredths/6000) + ':' + ((hundredths%6000)/100).toFixed(2).padStart(5, '0');
};
const held = new Set();
const keys = ['ArrowUp','ArrowLeft','ArrowDown','ArrowRight','KeyW','KeyA','KeyS','KeyD','Space'];

function truck(scene,physics) {
  const model = buildRangeTruck(T,true);
  const {car,covers} = model;
  applyRangeSurfaces(T,car);
  const root = new T.Group(), fleet = new T.Group();
  root.add(car);
  fleet.add(root);
  scene.add(fleet);
  const wheels = car.userData.wheels.map(w => ({
    hub:w, base:w.position.y, slot:(w.position.z<0 ? 0:2) + Number(w.position.x>0)
  })).sort((a,b) => a.slot-b.slot);
  if (wheels.length !== 4) throw Error('Expected four wheel pivots');
  const center = new T.Vector3();
  // Orbit Rush simulates a nominal 442 mm rolling radius. Its visible tread is 432 mm.
  const rollingRadius=.442;
  function pose(d) {
    root.position.set(d.x, d.y, d.z);
    root.rotation.set(d.pitch, -d.yaw, d.roll, 'YXZ');
    car.position.y = d.lift;
    car.userData.updateLights(d);
    car.updateWorldMatrix(true,false);
    for (const {hub,base,slot} of wheels) {
      hub.position.y = base + d.travel[slot];
      // The rendered hubs sit slightly inboard of the solver's nominal axle spacing.
      // Resolve at each authored pivot after pitch, roll and interpolation. Keep the
      // mechanical travel stops so a wheel can still leave the ground over a crest.
      for (let pass=0;pass<2;pass++) {
        center.copy(hub.position).applyMatrix4(car.matrixWorld);
        const gap = physics.height(center.x,center.z) + base - center.y;
        hub.position.y = clamp(hub.position.y + gap, base-.255, base+.18);
      }
      hub.rotation.set(-d.spin * rollingRadius/base, -(slot<2 ? d.steer : d.rearSteer), 0, 'YXZ');
    }
    root.updateMatrixWorld(true);
  }
  return {car,root,pose,wheels,covers,model};
}

function route(terrain, site) {
  const line = terrain.routes.find(points => points.some(p => p.x === site.x && p.z === site.z));
  const start = line.findIndex(p => p.x === site.x && p.z === site.z);
  return [2,4,6,8,10,12].map(i => line[start+i]);
}

function markers(scene, terrain, gates) {
  const post = new T.CylinderGeometry(.085,.11,2.45,12);
  const band = new T.CylinderGeometry(.102,.102,.26,12);
  const dark = new T.MeshStandardMaterial({color:0x212426});
  return gates.map(({x,z}) => {
    const lit = new T.MeshBasicMaterial({color:0xffa21b});
    for (const side of [-1,1]) {
      const px=x+side*4.9, h=terrain.height(px,z);
      const pole = new T.Mesh(post,dark);
      pole.position.set(px,h+1.18,z);
      scene.add(pole);
      for (const y of [1.21,1.66,2.11]) {
        const stripe = new T.Mesh(band,lit);
        stripe.position.set(px,h+y,z);
        scene.add(stripe);
      }
    }
    return lit;
  });
}

function obstacles(scenery, props) {
  return {collide(x,z,r,vx,vz) {
    const hit = scenery.collide(x,z,r,vx,vz);
    if (hit) return hit;
    for (const p of props) {
      const dx=x-p.x, dz=z-p.z, reach=p.radius+r;
      if (dx*dx+dz*dz >= reach*reach) continue;
      const dist=Math.hypot(dx,dz);
      if (!dist) return {x:x+reach,z};
      return {x:p.x+dx*reach/dist, z:p.z+dz*reach/dist};
    }
    return null;
  }};
}

function motorSound() {
  let context, gain, motor, overtones;
  function toggle() {
    if (!context) {
      context = new AudioContext();
      gain = context.createGain();
      gain.gain.value = 0;
      gain.connect(context.destination);
      motor = context.createOscillator();
      overtones = context.createOscillator();
      const mix = context.createGain();
      mix.gain.value = .24;
      motor.type = 'triangle';
      motor.connect(gain);
      overtones.connect(mix).connect(gain);
      motor.start();
      overtones.start();
    }
    const on = $('sound').ariaPressed !== 'true';
    $('sound').ariaPressed = String(on);
    $('sound').textContent = on ? 'Sound on' : 'Sound off';
    if (on) context.resume();
    else context.suspend();
  }
  function update(speed,pedal) {
    if (!context) return;
    const t=context.currentTime;
    motor.frequency.setTargetAtTime(50+speed*4.8,t,.055);
    overtones.frequency.setTargetAtTime(119+speed*14,t,.045);
    gain.gain.setTargetAtTime(Math.min(speed/8,1)*.027+pedal*.028,t,.08);
  }
  return {toggle,update};
}

async function start() {
  const engine = await RangeEngine();
  const canvas = $('screen');
  const renderer = new T.WebGLRenderer({canvas,antialias:true,powerPreference:'high-performance'});
  const scene = new T.Scene();
  const camera = new T.PerspectiveCamera(50,innerWidth/innerHeight,.055,24000);
  const terrain = RangeTerrain, physics = createRangePhysics(engine, terrain);
  const sky = createRangeSky(scene,renderer,terrain);
  const ground = terrain.build(scene,renderer), scenery = createRangeScenery(scene,terrain);
  const courses = terrain.sites.map(site=>route(terrain,site));
  const models = Object.fromEntries(Object.keys(trailAssets).map(k => [k, rangeMesh(engine, k)]));
  const props = courses.flatMap((gates,i)=>placeTrailProps(models,scene,terrain,gates,i));
  const posts = courses.map(gates=>markers(scene,terrain,gates));
  const driver = new TruckDrive(physics,obstacles(scenery,props));
  const display = truckPresentation(driver);
  const hero = truck(scene,physics);
  const finish = rangeLighting(T,scene,renderer,hero.model);
  const probe = createPaintProbe(scene,renderer), shadow = createSunShadows(scene,renderer);
  const sound = motorSound();
  const menu = $('menu');
  const reduced = matchMedia('(prefers-reduced-motion: reduce)').matches;
  let region=0, view=0, running=false, stamp=0, last=0, time=0, gate=0, moving=false;
  let yaw=0, ride=0, orbit=0, tilt=0, zoom=1, pointer=null, previous=0;
  let seconds=0, notice=0, best=null, ticks=0;
  const live = location.search.includes('verify') || location.hash === '#verify';
  const progress = courses[0].map(()=> $('progress').appendChild(document.createElement('i')));
  const gauges = ['FL','FR','RL','RR'].map(name=>{
    const block = document.createElement('div');
    block.innerHTML = '<label>'+name+'<span></span></label><meter min="-255" max="180"></meter>';
    $('wheels').appendChild(block);
    return [block.querySelector('span'),block.querySelector('meter')];
  });
  const choices = terrain.sites.map((site,i)=>{
    const b=document.createElement('button');
    b.title=site.name;
    b.setAttribute('aria-label',site.name);
    b.onclick=()=>select(i);
    $('regions').appendChild(b);
    return b;
  });
  function resize() {
    camera.aspect=innerWidth/innerHeight;
    const ratio=running||matchMedia('(pointer:coarse)').matches ? devicePixelRatio : Math.max(devicePixelRatio,1.55);
    renderer.setPixelRatio(Math.min(ratio,1.85,Math.sqrt(3900000/(innerWidth*innerHeight))));
    renderer.setSize(innerWidth,innerHeight,false);
  }
  function message(text,duration=1.7) {
    $('status').textContent=text;
    notice=seconds+duration;
  }
  function viewMode(i) {
    view=i%views.length;
    orbit=tilt=0;
    zoom=1;
    message(views[view]);
  }
  function select(i,go=false) {
    region=(i+terrain.sites.length)%terrain.sites.length;
    const site=terrain.sites[region];
    choices.forEach((b,j)=>b.setAttribute('aria-pressed',String(region===j)));
    $('number').textContent='0'+(region+1);
    $('location').textContent=site.name;
    $('place').textContent=site.name.toUpperCase();
    $('detail').textContent=descriptions[region]+'　/　6 gates';
    driver.reset(site);
    display.snapshot();
    sky.reset();
    gate=time=orbit=tilt=view=ticks=0;
    zoom=1;
    moving=false;
    yaw=site.yaw;
    ride=driver.y;
    last=0;
    stamp=seconds;
    if (running!==go) {
      running=go;
      resize();
    }
    document.body.classList.toggle('run',go);
    message('');
    best=null;
    try { best=Number(localStorage.getItem('nn3d.range.v1.'+region)) || null; } catch {}
    for (const row of posts) for (const material of row) material.color.setHex(0xffa21b);
    for (const segment of progress) segment.className='';
  }
  function clear() {
    held.clear();
    pointer=null;
    last=0;
    sound.update(0,0);
  }
  function pause() {
    clear();
    if (menu.open) return menu.close();
    $('resume').textContent=running?'Resume':'Back';
    menu.showModal();
  }
  function toggleCovers() {
    const on=!hero.covers[0].visible;
    for (const cover of hero.covers) cover.visible=on;
    $('covers').ariaPressed=String(on);
    $('covers').textContent=on?'Cyber Wheels':'Exposed rims';
    message($('covers').textContent);
  }
  function togglePaint() {
    const button=$('paint');
    const black=button.ariaPressed!=='true';
    finish.setBlack(black);
    button.ariaPressed=String(black);
    button.querySelector('span').textContent=black?'Satin black':'Steel';
  }
  function action(e) {
    if (e.repeat || menu.open) return;
    const key=e.code;
    if (key==='Escape' || key==='KeyH') {
      e.preventDefault();
      return pause();
    }
    if (key==='KeyM') return sound.toggle();
    if (key==='KeyB') return toggleCovers();
    if (key==='KeyX') return togglePaint();
    if (/^Digit[1-4]$/.test(key)) return select(+key.slice(-1)-1,running);
    if (!running && (key==='ArrowLeft'||key==='ArrowRight')) {
      e.preventDefault();
      return select(region+(key==='ArrowLeft'?-1:1));
    }
    if (!running && (key==='Enter'||key==='KeyW'||key==='ArrowUp')) {
      e.preventDefault();
      select(region,true);
    }
    if (!running) return;
    if (keys.includes(key)) {
      held.add(key);
      e.preventDefault();
    }
    if (key==='KeyC') viewMode(view+1);
    if (key==='KeyV') viewMode(view===2?0:2);
    if (key==='KeyF') {
      driver.setMode(modes[(modes.indexOf(driver.mode)+1)%modes.length]);
      message(driver.mode.toUpperCase()+' mode');
    }
    if (key==='KeyT') $('telemetry').classList.toggle('hide');
    if (key==='KeyR') select(region,true);
  }
  $('drive').onclick=()=>select(region,true);
  $('prev').onclick=()=>select(region-1);
  $('next').onclick=()=>select(region+1);
  $('pause').onclick=$('help').onclick=$('resume').onclick=pause;
  $('choose').onclick=()=>{menu.close();select(region);};
  $('cam').onclick=()=>viewMode(view+1);
  $('sound').onclick=sound.toggle;
  $('covers').onclick=toggleCovers;
  $('paint').onclick=togglePaint;
  menu.onclose=clear;
  addEventListener('resize',resize);
  addEventListener('keydown',action);
  addEventListener('keyup',e=>held.delete(e.code));
  addEventListener('blur',clear);
  document.addEventListener('visibilitychange',()=>{
    clear();
    if (document.hidden && running && !menu.open) pause();
  });
  for (const b of document.querySelectorAll('[data-key]')) {
    b.onpointerdown=e=>{b.setPointerCapture(e.pointerId);held.add(b.dataset.key);};
    b.onlostpointercapture=()=>held.delete(b.dataset.key);
  }
  canvas.onpointerdown=e=>{
    canvas.setPointerCapture(e.pointerId);
    pointer=[e.clientX,e.clientY];
  };
  canvas.onpointermove=e=>{
    if (!pointer) return;
    orbit-=(e.clientX-pointer[0])*.008;
    tilt=clamp(tilt+(e.clientY-pointer[1])*.005,-.24,1.1);
    pointer=[e.clientX,e.clientY];
  };
  canvas.onlostpointercapture=()=>{pointer=null;};
  canvas.onwheel=e=>{zoom=clamp(zoom*Math.exp(e.deltaY*.001),.52,2.3);};
  function controls() {
    const pad=navigator.getGamepads?.()[0];
    const down=(...codes)=>Number(codes.some(k=>held.has(k)));
    const turn=down('KeyD','ArrowRight')-down('KeyA','ArrowLeft');
    const axis=pad?.axes[0] || 0;
    return {
      throttle:Math.max(down('KeyW','ArrowUp'),pad?.buttons[7]?.value||0),
      brake:Math.max(down('KeyS','ArrowDown'),pad?.buttons[6]?.value||0),
      turn:turn||(Math.abs(axis)>.1?axis:0),digital:!!turn,
      handbrake:held.has('Space')||!!pad?.buttons[0]?.pressed
    };
  }
  function simulate(input) {
    display.snapshot();
    const fromZ=driver.z, fromX=driver.x;
    driver.step(1/120,input);
    ticks++;
    const target=courses[region][gate];
    if (!target) return;
    moving ||= Math.abs(driver.speed)>.05;
    if (moving) time+=1/120;
    if (fromZ<=target.z || driver.z>target.z) return;
    const crossing=fromX+(driver.x-fromX)*(fromZ-target.z)/(fromZ-driver.z);
    if (Math.abs(crossing-target.x)>4.9) {
      message('Missed gate · turn back or press R');
      return;
    }
    progress[gate].className='hit';
    posts[region][gate].color.setHex(0x81edb5);
    gate++;
    if (gate===courses[region].length) {
      message('Run complete · '+fmt(time)+' · R to retry',5);
      if (!best || time<best) {
        best=time;
        try { localStorage.setItem('nn3d.range.v1.'+region,String(time)); } catch {}
      }
    }
  }
  function cameraPose(d,dt) {
    const aspect=camera.aspect;
    const speed=Math.min(1,Math.abs(d.speed)/50);
    if (camera.view?.enabled) camera.clearViewOffset();
    yaw+=(d.yaw-yaw)*(1-Math.exp(-dt*12));
    ride+=(d.y-ride)*(1-Math.exp(-dt*18));
    if (running && moving && !pointer) {
      orbit*=Math.exp(-dt*2.8);
      tilt*=Math.exp(-dt*2.8);
    }
    const target=new T.Vector3(d.x,d.y+.93,d.z);
    if (!running || view===3) {
      const wave=reduced || running ? 0 : .14*Math.sin((seconds-stamp)*.24);
      const angle=orbit+d.yaw+wave+.775;
      const r=Math.max(10.2,12.4/aspect)*zoom;
      camera.position.set(d.x-Math.cos(angle)*r,d.y+1.12+r*(.018+tilt),
                          d.z-Math.sin(angle)*r);
      camera.fov=running?36:28.5;
      if (!running) {
        const wide=aspect>1.15;
        camera.setViewOffset(innerWidth,innerHeight,wide?-innerWidth*.074:0,
                             innerHeight*(wide?.094:.12),innerWidth,innerHeight);
      }
    } else if (view===5) {
      const distance=Math.max(7,9.6/aspect)*zoom;
      const angle=orbit-d.yaw;
      camera.position.set(d.x-Math.cos(angle)*distance, d.y+1.02+distance*tilt,
                          d.z+Math.sin(angle)*distance);
      camera.fov=40;
    } else if (view===2 || view===4) {
      const hub=hero.wheels[view===2?0:3].hub;
      hub.getWorldPosition(target);
      const sign=view===2?-1:1;
      const offset=new T.Vector3(sign*1.51*zoom,.16+tilt,.33*zoom);
      offset.applyAxisAngle(new T.Vector3(0,1,0),orbit-d.yaw);
      camera.position.copy(target).add(offset);
      camera.fov=57;
    } else {
      const angle=yaw+orbit, radius=(view===1?13:7.85)+speed*1.35;
      const dist=radius*zoom*(aspect<1?1.35:1);
      camera.position.set(d.x-Math.sin(angle)*dist,
        ride+(view===1?5.2:2.95)+speed*.55+dist*(tilt-.7*Math.sin(d.pitch)),
        d.z+Math.cos(angle)*dist);
      const lead=5.6*zoom;
      target.set(d.x+Math.sin(angle)*lead,ride+.91,d.z-Math.cos(angle)*lead);
      target.y+=clamp(terrain.height(target.x,target.z)-d.y,-2,2)*.53;
      camera.fov=55+speed*7;
    }
    camera.position.y=Math.max(camera.position.y,terrain.height(camera.position.x,camera.position.z)+.32);
    camera.lookAt(target);
    camera.updateProjectionMatrix();
    camera.updateMatrixWorld();
  }
  function render(d,dt) {
    hero.pose(d);
    ground.update(d.x,d.z,d.yaw,d.braking);
    scenery.update(d.x,d.z);
    cameraPose(d,dt);
    sky.update(camera,d,dt);
    probe.update(camera,hero.car,dt,false);
    shadow.update(camera,hero.root,dt,false);
    finish.update(d);
    renderer.render(scene,camera);
  }
  function instruments(d) {
    const target=courses[region][gate];
    const distance=target?Math.round(Math.hypot(target.x-d.x,target.z-d.z)):0;
    let direction='';
    if (target) {
      const a=Math.atan2(target.x-d.x,d.z-target.z)-d.yaw;
      const signed=Math.atan2(Math.sin(a),Math.cos(a));
      direction=Math.abs(signed)<.11?'↑':Math.abs(signed)>2.3?'↶':signed<0?'↖':'↗';
    }
    $('gate').textContent=target?('Gate '+(gate+1)+' / 6　'+direction+' '+distance+' m'):'Free drive';
    $('timer').innerHTML=fmt(time)+(best?'<small>BEST '+fmt(best)+'</small>':'');
    $('speed').textContent=Math.round(Math.abs(d.speed)*3.6);
    $('gear').textContent=d.reverse?'R':Math.abs(d.speed)<.01?'P':'D';
    $('surface').textContent=(d.trail>.7?'trail':d.surface).toUpperCase();
    $('mode').textContent=driver.mode.toUpperCase();
    $('angles').textContent='Pitch '+(d.pitch*180/Math.PI).toFixed(1)+'°　Roll '+(d.roll*180/Math.PI).toFixed(1)+'°';
    gauges.forEach(([label,meter],i)=>{
      const {hub,base}=hero.wheels[i];
      const mm=Math.round((hub.position.y-base)*1000);
      label.textContent=mm;
      meter.value=mm;
    });
  }
  function frame(now) {
    if (menu.open || document.hidden) {
      last=0;
      requestAnimationFrame(frame);
      return;
    }
    const dt=last?Math.min((now-last)*.001,.13):0;
    last=now;
    seconds+=dt;
    const input=controls();
    if (running) {
      const steps=physics.advance(dt);
      for (let i=0;i<steps;i++) simulate(input);
      sound.update(Math.abs(driver.speed),driver.reverse?input.brake:input.throttle);
    }
    const d=display.sample(physics.alpha());
    render(d,dt);
    if (running && now-previous>55) {
      instruments(d);
      previous=now;
    }
    if (seconds>=notice && $('status').textContent) $('status').textContent='';
    document.body.classList.remove('loading');
    requestAnimationFrame(frame);
  }
  resize();
  select(0);
  if (live) window.rangeTest={
    driver,physics,hero,scene,terrain,courses,select,simulate,display,render,finish,camera,
    state:()=>({view,region,ticks,gate,time,running,seconds})
  };
  addEventListener('pagehide',e=>{if(!e.persisted)physics.dispose();});
  frame(performance.now());
}
start().catch(error=>{
  $('status').textContent='Could not start · '+error.message;
  console.error(error);
});
