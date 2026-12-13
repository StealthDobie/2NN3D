// Fetch the scene's separate terrain shard before C opens it through stdio.
async function roverStageAssetPack(url, path, maxBytes) {
    const request = await fetch(url, {signal: AbortSignal.timeout(15000)});
    if (!request.ok || !request.body) {
        throw new Error('Asset request failed: ' + request.status);
    }
    const reader = request.body.getReader();
    const bytes = new Uint8Array(maxBytes);
    let used = 0;
    try {
        for (;;) {
            const {done, value} = await reader.read();
            if (done) break;
            if (value.length > bytes.length - used) {
                await reader.cancel();
                throw new Error('Asset exceeds its configured byte budget');
            }
            bytes.set(value, used);
            used += value.length;
        }
    } finally {
        reader.releaseLock();
    }
    if (used === 0) throw new Error('Asset request returned an empty file');
    FS.mkdirTree(path.slice(0, path.lastIndexOf('/')));
    FS.writeFile(path, bytes.subarray(0, used));
}

Module['preRun'] = [...(Module['preRun'] || []), function () {
    const neon = typeof window !== 'undefined' &&
        new URLSearchParams(window.location.search).get('neon') === '1';
    const path = neon ? 'assets/neon/road.pack' : 'assets/textures/terrain.pack';
    const budget = (neon ? 256 : 64) * 1024;
    const dependency = 'rover-terrain-pack';
    addRunDependency(dependency);
    roverStageAssetPack(Module['locateFile'] ? Module['locateFile'](path, scriptDirectory)
                                            : scriptDirectory + path,
                        '/' + path, budget)
        .then(() => removeRunDependency(dependency))
        .catch(error => abort('Cannot open ' + path + '. ' + error.message));
}];
