// Export the same articulated Orbit Rush model as the local browser demo.
// The glTF files carry the geometry and standard materials, not the live reflection shaders.
import fs from 'node:fs/promises';
import path from 'node:path';
import { pathToFileURL } from 'node:url';
import { createRequire } from 'node:module';
import './surface.js';
import './cyberwheel.js';
import './coachwork.js';

const [orbit,three,out] = process.argv.slice(2);
const moduleAt = name => import(pathToFileURL(path.resolve(three,name)).href);
const {GLTFExporter} = await moduleAt('examples/jsm/exporters/GLTFExporter.js');
globalThis.THREE = await moduleAt('build/three.module.js');
globalThis.window = globalThis;
const {createCanvas, ImageData} = createRequire(import.meta.url)('@napi-rs/canvas');
globalThis.ImageData = ImageData;
globalThis.document = {createElement: tag => {
  if (tag!=='canvas') throw Error('Unexpected element '+tag);
  return createCanvas(1,1);
}};
globalThis.FileReader = class {
  async readAsArrayBuffer(blob) {
    this.result = await blob.arrayBuffer();
    this.onloadend?.();
  }
};
for (const file of ['expeditionTruck','truckBodyDetail','truckWheels','truckFinish','wheelFinish']) {
  await import(pathToFileURL(path.resolve(orbit,file+'.js')).href);
}
const {car:truck,setFinish} = buildRangeTruck(THREE);
const hubs = truck.userData.wheels;
if (hubs.length!==4) throw Error('Expected four wheel pivots');
truck.traverse(obj=>{
  obj.userData={};
  if (!obj.isMesh) return;
  // Expand the model's compact signed-byte normals for the engine's float accessor path.
  const n=obj.geometry.getAttribute('normal');
  if (n && n.normalized) {
    const normals=new Float32Array(n.count*3);
    for (let i=0;i<n.count;i++) {
      new THREE.Vector3().fromBufferAttribute(n,i).normalize().toArray(normals,i*3);
    }
    obj.geometry.setAttribute('normal',new THREE.BufferAttribute(normals,3));
  }
});
async function exportPair(dir) {
  const wheel=hubs.find(h=>h.position.x>0 && h.position.z<0).clone();
  wheel.position.set(0,0,0);
  await fs.mkdir(dir,{recursive:true});
  for (const [file,object] of [['Cybertruck',truck],['CyberWheel',wheel],['Cybertruck-Satin',truck]]) {
    setFinish(file==='Cybertruck-Satin');
    object.userData.itemId=file.toLowerCase();
    const data=await new GLTFExporter().parseAsync(object,{binary:true,trs:true});
    const dest=path.join(dir,file+'.glb');
    await fs.writeFile(dest,new Uint8Array(data));
    console.log(dest,data.byteLength);
  }
}
// The 420NN3D palette baker writes its own UVs. Keep that input separate.
await exportPair(path.join(out,'palette-input'));
applyRangeSurfaces(THREE,truck);
await exportPair(out);
