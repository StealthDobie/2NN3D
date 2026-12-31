// Let the browser select the same optional rendering mode as the native game.
if (typeof window !== 'undefined') {
    const mode = new URLSearchParams(window.location.search).get('render');
    if (mode === 'adaptive') {
        Module['arguments'] = [...(Module['arguments'] || []), '--' + mode];
    }
}
