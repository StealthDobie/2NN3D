'use strict';

// Mirror Z so nn3d's 00–11 diagonal follows Orbit Rush's 01–10 terrain triangles.
// The nearest clipmap is sampled at integer metres. Refresh the small physics tile
// before the next wheel can reach an edge, even after a teleport.
function createRangePhysics(engine, terrain) {
  const handle = engine._range_create();
  if (!handle) throw Error('Cannot initialize the nn3d terrain');
  const side = engine._range_grid(handle);
  const spacing = engine._range_spacing(handle);
  const half = (side - 1) / 2;
  const offset = engine._range_samples(handle) / 4;
  let cx = Infinity, cz = Infinity;
  function height(x, z) {
    if (Math.max(Math.abs(x - cx), Math.abs(z - cz)) > half * spacing - 1) {
      cx = Math.round(x / spacing) * spacing;
      cz = Math.round(z / spacing) * spacing;
      const grid = engine.HEAPF32;
      for (let j = 0; j < side; j++) {
        for (let i = 0; i < side; i++) {
          grid[offset + j * side + i] = terrain.height(cx + (i-half)*spacing, cz - (j-half)*spacing);
        }
      }
    }
    return engine._range_height(handle, x - cx, cz - z);
  }
  return {
    height, limit: terrain.limit,
    sample(x, z) {
      const soil = terrain.sample(x, z);
      soil.height = height(x, z);
      return soil;
    },
    advance: dt => engine._range_advance(handle, dt),
    alpha: () => engine._range_alpha(handle),
    dispose: () => engine._range_destroy(handle)
  };
}

// Copy the decoded CPU buffers before the next WebAssembly allocation.
function rangeMesh(engine, name) {
  const [height, encoded] = trailAssets[name];
  const bytes = Uint8Array.from(atob(encoded), ch => ch.charCodeAt(0));
  const ptr = engine._malloc(bytes.length);
  if (!ptr) throw Error('Cannot allocate ' + name);
  engine.HEAPU8.set(bytes, ptr);
  const prop = engine._range_prop_create(ptr, bytes.length);
  engine._free(ptr);
  if (!prop) throw Error('nn3d could not decode ' + name);
  try {
    const [,v,n,i,m,p,w,h] = engine.HEAPU32.subarray(prop/4, prop/4 + 8);
    const vertices = new THREE.InterleavedBuffer(engine.HEAPF32.slice(v/4, v/4 + n*12), 12);
    const geo = new THREE.BufferGeometry();
    for (const [key, size, begin] of [['position',3,0],['normal',3,3],['uv',2,6]]) {
      geo.setAttribute(key, new THREE.InterleavedBufferAttribute(vertices, size, begin));
    }
    geo.setIndex(new THREE.BufferAttribute(engine.HEAPU32.slice(i/4, i/4+m), 1));
    geo.computeBoundingBox();
    const scale = height / (geo.boundingBox.max.y - geo.boundingBox.min.y);
    geo.scale(scale, scale, scale);
    const map = new THREE.DataTexture(engine.HEAPU8.slice(p, p+w*h*4), w, h);
    map.colorSpace = THREE.SRGBColorSpace;
    map.needsUpdate = true;
    const material = new THREE.MeshStandardMaterial({map, roughness:.89, side:THREE.DoubleSide});
    return new THREE.Mesh(geo, material);
  } finally {
    engine._range_prop_destroy(prop);
  }
}

function placeTrailProps(models, scene, terrain, gates, region) {
  const obstacles = [];
  function place(name, x, z, angle, scale, radius) {
    const mesh = models[name].clone();
    mesh.position.set(x, terrain.height(x,z) - .06, z);
    mesh.scale.setScalar(scale);
    mesh.rotation.y = angle;
    mesh.name = '420NN ' + name;
    scene.add(mesh);
    obstacles.push({x,z,radius:radius*scale});
    return mesh;
  }
  for (const [idx, gate] of gates.entries()) {
    const side = idx%2 ? -1 : 1;
    place('trail', gate.x + side*6.2, gate.z, side*.4, 1.1, .12);
    for (let k=0; k<4; k++) {
      const x = gate.x - side*(10 + k*2.83);
      const z = gate.z + Math.sin(idx*7+k*3.8)*4;
      if (terrain.sample(x,z).trail > 0) continue;
      place('talus', x, z, idx+k, .55 + .28*(k%3), .79);
      if (region !== 0 && k%2) place('fir', x + 2, z - 2, idx*2+k, .68+k*.18, .18);
    }
  }
  return obstacles;
}
