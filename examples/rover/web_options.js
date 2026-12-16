// Let a normal browser tab select the same drawing options as the native command line.
if (typeof window !== 'undefined') {
    const query = new URLSearchParams(window.location.search);
    const args = [...(Module['arguments'] || [])];
    if (query.get('multiplayer') === '1') args.push('--multiplayer');
    if (query.get('rewind') === '1') args.push('--rewind');
    if (query.get('camera_motion') === '1') args.push('--camera-motion');
    if (query.get('grayscale') === '1') args.push('--grayscale');
    for (const name of ['visuals', 'baked-light', 'realtime-gi', 'ray-reflections']) {
        if (query.get(name) === '1') args.push('--' + name);
    }
    const environment = query.get('environment');
    if (['sunset', 'mist', 'overcast'].includes(environment)) {
        args.push('--environment=' + environment);
    }
    if (query.get('meter') === '1') args.push('--meter');
    const preset = query.get('lod');
    if (preset === 'lean' || preset === 'full') args.push('--lod=' + preset);
    if (query.get('lod-run') === '1') args.push('--lod-run');
    if (query.has('lod-frame')) args.push('--lod-frame=' + query.get('lod-frame').slice(0, 4));
    const quality = query.get('quality');
    if (['auto120', 'auto60', 'low', 'high'].includes(quality)) args.push('--quality=' + quality);
    const reflections = query.get('reflections');
    if (reflections === '') args.push('--reflections');
    if (['performance', 'quality', 'ultra'].includes(reflections)) {
        args.push('--reflections=' + reflections);
    }
    Module['arguments'] = args;
}
