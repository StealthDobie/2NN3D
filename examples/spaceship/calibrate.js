// Opt in to the same frozen startup frame as the native game.
if (typeof window !== 'undefined' &&
    new URLSearchParams(window.location.search).get('calibrate') === '1') {
    Module['arguments'] = [...(Module['arguments'] || []), '--calibrate'];
}
