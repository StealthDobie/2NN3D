// Choose one directory before starting Emscripten or requesting any game assets.
// Each directory holds a matching script, .wasm, optional .data and external textures.
export function selectWebBuild({fullDir, liteDir, maxLiteGiB}, page = window) {
    const requested = new URL(page.location.href).searchParams.get('quality');
    const memory = page.navigator.deviceMemory;
    const limited = Number.isFinite(memory) && memory > 0 &&
        Number.isFinite(maxLiteGiB) && memory <= maxLiteGiB;
    const lite = requested === 'lite' || (requested !== 'full' && limited);
    const directory = lite ? liteDir : fullDir;
    if (typeof directory !== 'string' || !directory.endsWith('/')) {
        throw new TypeError('The selected build directory must end with /');
    }
    const root = new URL(directory, page.document.baseURI);

    // Also works as Module.locateFile. The second argument from Emscripten is
    // the script directory, which may differ from the page's base URL.
    function locateFile(name) {
        return new URL(name, root).href;
    }

    // A game can change its URL or history state after startup. Keep both, even
    // when retrying the same profile with a fragment still in the address.
    function restart(quality) {
        if (quality !== 'full' && quality !== 'lite') {
            throw new TypeError('Expected full or lite');
        }
        const link = new URL(page.location.href);
        link.searchParams.set('quality', quality);
        page.history.replaceState(page.history.state, '', link);
        page.location.reload();
    }

    // Opt in only for games that prefer a restart to restoring their GL objects.
    // A second failure in Lite must wait for the player to retry.
    function watchContext(canvas, {stop, failed}) {
        if (typeof stop !== 'function' || typeof failed !== 'function') {
            throw new TypeError('Supply stop and failed callbacks for context loss');
        }
        canvas.addEventListener('webglcontextlost', event => {
            event.preventDefault();
            try {
                stop();
            } finally {
                if (lite) {
                    failed();
                } else {
                    restart('lite');
                }
            }
        }, {once: true});
    }

    return {lite, locateFile, restart, watchContext};
}

// Fit the 3D drawing buffer to a game-supplied pixel budget without resizing the
// CSS surface or HUD. A hidden canvas has no usable size yet.
export function drawingBufferSize(width, height, pixelRatio, maxPixels) {
    if (!Number.isFinite(width) || !Number.isFinite(height) || width < 1 || height < 1 ||
        !Number.isFinite(pixelRatio) || pixelRatio <= 0 ||
        !Number.isSafeInteger(maxPixels) || maxPixels < 1) {
        return null;
    }
    const scale = Math.min(pixelRatio, Math.sqrt(maxPixels / (width * height)));
    // Extremely narrow surfaces still need one pixel on their short axis.
    const w = Math.min(maxPixels, Math.max(1, Math.floor(width * scale)));
    const h = Math.min(Math.floor(maxPixels / w), Math.max(1, Math.floor(height * scale)));
    return {width: w, height: h};
}
