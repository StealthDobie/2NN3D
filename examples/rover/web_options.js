// Let a normal browser tab enable the same optional pass as the native command line.
if (typeof window !== 'undefined') {
    const query = new URLSearchParams(window.location.search);
    if (query.get('multiplayer') === '1') {
        Module['arguments'] = [...(Module['arguments'] || []), '--multiplayer'];
    }
    if (query.get('rewind') === '1') {
        Module['arguments'] = [...(Module['arguments'] || []), '--rewind'];
    }
    if (query.get('camera_motion') === '1') {
        Module['arguments'] = [...(Module['arguments'] || []), '--camera-motion'];
    }
    if (query.get('grayscale') === '1') {
        Module['arguments'] = [...(Module['arguments'] || []), '--grayscale'];
    }
}
