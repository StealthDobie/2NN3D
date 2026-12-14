'use strict';

// Generate the same tileable normal and roughness maps for WebGL and the GLB.
// Sample in part space so highlights on the rubber rotate with each tyre.
globalThis.applyRangeSurfaces = function applyRangeSurfaces(T, car) {
  function texture(bytes, size) {
    const map = new T.DataTexture(bytes, size, size);
    map.wrapS = map.wrapT = T.RepeatWrapping;
    map.generateMipmaps = true;
    map.minFilter = T.LinearMipmapLinearFilter;
    map.magFilter = T.LinearFilter;
    map.anisotropy = 4;
    map.needsUpdate = true;
    return map;
  }
  function materialMaps(steel) {
    const size = steel ? 512 : 256;
    const normal = new Uint8Array(size*size*4);
    const orm = new Uint8Array(normal.length);
    let seed = 7113;
    function noise() {
      seed = (Math.imul(seed,1664525)+1013904223) >>> 0;
      return seed/4294967296-.5;
    }
    const heights = Float32Array.from({length:size*size},noise);
    const index = (x,y) => ((y+size)%size)*size + (x+size)%size;
    if (steel) {
      // Stagger the brush marks and feather both ends of each scratch.
      for (let i=0; i<size*18; i++) {
        const x = (noise()+.5)*size|0, y = (noise()+.5)*size|0;
        const length = 12 + (noise()+.5)*78;
        const depth = noise()*.94;
        for (let dx=0; dx<length; dx++) {
          heights[index(x+dx,y)] += depth*Math.sin(Math.PI*dx/length);
        }
      }
    }
    for (let y=0; y<size; y++) {
      for (let x=0; x<size; x++) {
        const p = index(x,y);
        const dx = heights[index(x-1,y)]-heights[index(x+1,y)];
        const dy = heights[index(x,y-1)]-heights[index(x,y+1)];
        const gain = steel ? 3 : 33;
        normal[4*p] = Math.round(128+gain*dx);
        normal[4*p+1] = Math.round(128+gain*dy);
        normal[4*p+2] = normal[4*p+3] = 255;
        orm[4*p] = orm[4*p+2] = orm[4*p+3] = 255;
        orm[4*p+1] = Math.min(255,Math.max(120,217+heights[p]*(steel?31:65)));
      }
    }
    const packed = texture(orm,size);
    return {normalMap:texture(normal,size),roughnessMap:packed,metalnessMap:packed};
  }
  const maps = new Map(), seen = new Set();
  car.traverse(mesh => {
    if (!mesh.isMesh || seen.has(mesh.geometry)) return;
    const mat = mesh.material;
    const steel = mat.name === 'Paint';
    if (!steel && !['All-terrain rubber','Rubber relief'].includes(mat.name)) return;
    seen.add(mesh.geometry);
    if (!maps.has(steel)) maps.set(steel,materialMaps(steel));
    Object.assign(mat,maps.get(steel));
    mat.roughness = steel ? .335 : .965;
    mat.needsUpdate = true;
    const pos = mesh.geometry.attributes.position;
    const uv = new Float32Array(pos.count*2);
    for (let i=0; i<pos.count; i++) {
      const x = pos.getX(i), y = pos.getY(i), z = pos.getZ(i);
      uv[i*2] = steel ? (x+z)/.65 : (z+.61*x)/.23;
      uv[i*2+1] = steel ? (y+.032*z)/.26 : (y-.41*x)/.23;
    }
    mesh.geometry.setAttribute('uv',new T.BufferAttribute(uv,2));
  });
};
