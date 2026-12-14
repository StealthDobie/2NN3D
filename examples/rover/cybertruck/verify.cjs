// Run with Node and Playwright against the bundled, offline Cybertruck build.
const assert = require('node:assert/strict');
const path = require('node:path');
const {pathToFileURL} = require('node:url');
const {chromium} = require('playwright');

function driveCourses() {
  const {physics, terrain, driver, hero, select, simulate, state, courses, render} = window.rangeTest;
  const results=[];
  if (hero.covers.length!==4 || new Set(hero.covers.map(c=>c.parent)).size!==4) {
    throw Error('Each wheel needs a separate Cyber Wheel cover');
  }
  for (let region=0;region<terrain.sites.length;region++) {
    select(region,true);
    render(driver,0);
    const site=terrain.sites[region];
    const points=terrain.routes.find(line=>line.some(p=>p.x===site.x && p.z===site.z));
    let next=points.findIndex(p=>p.x===site.x && p.z===site.z)+1;
    const end=next+11;
    let maxError=0, minTravel=Infinity, maxTravel=-Infinity, maxGap=0, samples=0;
    for (let i=0;i<120*65 && state().gate<courses[region].length;i++) {
      const {x,z,yaw,speed}=driver;
      while (next<end && z<points[next].z) next++;
      const a=points[next-1], b=points[next];
      const ahead=Math.max(7,speed*.78);
      const t=(z-ahead-a.z)/(b.z-a.z);
      const targetX=a.x+t*(b.x-a.x);
      const error=Math.atan2(targetX-x,ahead)-yaw;
      const turn=Math.min(1,Math.max(-1,error*3.4));
      simulate({turn,throttle:speed<12?.76:.1,brake:speed>14?.35:0});
      if (i%12) continue;
      hero.pose(driver);
      for (const {hub,base} of hero.wheels) {
        const cover=hero.covers.find(c=>c.parent===hub);
        const turn=hub.position.z<0?driver.steer:driver.rearSteer;
        if (!cover?.visible || cover.scale.x!==Math.sign(hub.position.x) ||
            cover.position.length() || cover.rotation.x || cover.rotation.y || cover.rotation.z ||
            Math.abs(hub.rotation.y+turn)>1e-6 || Math.abs(hub.rotation.x*base+driver.spin*.442)>1e-5) {
          throw Error('Misaligned cover at '+hub.name);
        }
        const world=hub.getWorldPosition(new THREE.Vector3());
        const u=Math.floor(world.x),v=Math.floor(world.z);
        const dx=world.x-u,dz=world.z-v;
        const h=(i,j)=>Math.fround(terrain.height(u+i,v+j));
        const reference=dx+dz<=1
          ? (1-dx-dz)*h(0,0)+dx*h(1,0)+dz*h(0,1)
          : (dx+dz-1)*h(1,1)+(1-dx)*h(0,1)+(1-dz)*h(1,0);
        maxError=Math.max(maxError,Math.abs(reference-physics.height(world.x,world.z)));
        maxGap=Math.max(maxGap,Math.abs(world.y-base-reference));
        minTravel=Math.min(minTravel,hub.position.y-base);
        maxTravel=Math.max(maxTravel,hub.position.y-base);
        samples++;
      }
      if (i%360===0) render(driver,1/60);
    }
    results.push({name:site.name, time:state().time, gates:state().gate,
      maxError,maxGap,travelRange:maxTravel-minTravel,samples,spin:driver.spin});
  }
  select(0,false);
  return results;
}

async function check() {
  const browser=await chromium.launch({channel:'chrome',headless:true,
    args:['--enable-webgl','--ignore-gpu-blocklist','--enable-unsafe-swiftshader']});
  try {
    const p=await browser.newPage({viewport:{width:1280,height:720}});
    const errors=[];
    p.on('pageerror',e=>errors.push(e.message));
    p.on('console',m=>{if (m.type()==='error') errors.push(m.text().slice(0,400));});
    p.on('request',r=>{if (/^https?:/.test(r.url())) errors.push(r.url());});
    const url=pathToFileURL(path.resolve(process.argv[2])).href;
    await p.goto(url+'#verify');
    await p.waitForFunction(()=>window.rangeTest && !document.body.classList.contains('loading'));
    const body=await p.evaluate(()=>{
      const {model}=rangeTest.hero;
      const parts=['Panoramic glazing','Cabin','Wheel arch mouldings','Light guides'];
      return [parts.every(name=>model.car.getObjectByName(name)?.isMesh),
              model.glass.transparent,model.glass.opacity<1,
              model.paint.normalMap?.isTexture,model.paint.roughnessMap?.isTexture];
    });
    assert.ok(body.every(Boolean),'Missing cab, glazing or surface maps');
    const steel=await p.evaluate(()=>rangeTest.hero.model.paint.color.getHex());
    await p.click('#paint');
    const satin=await p.evaluate(()=>rangeTest.hero.model.paint.color.getHex());
    assert.notEqual(steel,satin);
    await p.keyboard.press('x');
    assert.equal(await p.evaluate(()=>rangeTest.hero.model.paint.color.getHex()),steel);
    const results=await p.evaluate(driveCourses);
    console.table(results);
    assert.equal(results.length,4);
    for (const r of results) {
      assert.equal(r.gates,6,r.name);
      assert.ok(r.samples>1000 && r.maxError<.0003 && r.maxGap<.005,r.name);
      assert.ok(r.travelRange>.04 && r.spin>900,r.name);
    }
    await p.click('#drive');
    await p.keyboard.down('w');
    await p.waitForFunction(()=>rangeTest.driver.speed>2);
    await p.keyboard.up('w');
    await p.keyboard.press('v');
    await p.waitForFunction(()=>rangeTest.state().view===2);
    await p.keyboard.press('x');
    assert.equal(await p.evaluate(()=>rangeTest.hero.model.paint.color.getHex()),satin);
    await p.keyboard.press('b');
    assert.ok(await p.evaluate(()=>rangeTest.hero.covers.every(c=>!c.visible)));
    for(let j=0;j<3;j++) await p.keyboard.press('c');
    assert.equal(await p.evaluate(()=>rangeTest.state().view),5);
    await p.keyboard.press('f');
    assert.equal(await p.evaluate(()=>rangeTest.driver.mode),'sand');
    await p.keyboard.press('Escape');
    await p.waitForSelector('dialog[open]');
    await p.click('#covers');
    assert.ok(await p.evaluate(()=>rangeTest.hero.covers.every(c=>c.visible)));
    const tick=await p.evaluate(()=>rangeTest.state().ticks);
    await p.waitForTimeout(220);
    assert.equal(await p.evaluate(()=>rangeTest.state().ticks),tick);
    await p.click('#resume');
    await p.keyboard.press('r');
    await p.keyboard.down('s');
    await p.waitForFunction(()=>rangeTest.driver.speed < -1);
    await p.keyboard.up('s');
    await p.keyboard.press('4');
    assert.equal(await p.evaluate(()=>rangeTest.state().region),3);
    assert.equal(await p.evaluate(()=>rangeTest.hero.model.paint.color.getHex()),satin);
    await p.setViewportSize({width:390,height:844});
    await p.click('#pause');
    await p.click('#choose');
    await p.click('#next');
    await p.click('#drive');
    assert.equal(await p.evaluate(()=>rangeTest.state().region),0);
    assert.ok(await p.evaluate(()=>document.querySelector('header').scrollWidth<=innerWidth));
    assert.deepEqual(errors,[]);
    console.log('Offline driving, wheel fit, cameras, rim toggle, reset, reverse, mode, pause and range selection passed.');
  } finally {
    await browser.close();
  }
}
check().catch(error=>{console.error(error);process.exitCode=1;});
