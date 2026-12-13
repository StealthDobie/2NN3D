import assert from 'node:assert/strict';
import {drawingBufferSize, selectWebBuild} from '../src/platform/web_build.mjs';

const base = 'https://example.org/games/flight/';
const config = {fullDir: './', liteDir: 'lite/', maxLiteGiB: 2};

function browser(search = '', deviceMemory) {
    return {
        navigator: {deviceMemory},
        document: {baseURI: base},
        location: {
            href: 'https://example.org/play/' + search,
            reloads: 0,
            reload() { this.reloads++; }
        },
        history: {
            state: {level: 4},
            replaceState(state, title, url) {
                assert.equal(state, this.state);
                this.link = url;
            }
        }
    };
}

// Before any downloads, all four request types must agree on the build.
// The host can mount the game below a different path from the page.
for (const [query, memory, expected] of [
    ['', 2, 'lite/'],
    ['', 0.5, 'lite/'],
    ['', 4, ''],
    ['', undefined, ''],
    ['', 0, ''],
    ['', -1, ''],
    ['', NaN, ''],
    ['?quality=full', 1, ''],
    ['?quality=lite', 8, 'lite/'],
    ['?quality=lite', undefined, 'lite/'],
    ['?quality=other', 1, 'lite/'],
    ['?quality=https://invalid.test/', 8, ''],
    ['#quality=lite', 4, '']
]) {
    const build = selectWebBuild(config, browser(query, memory));
    assert.equal(build.lite, expected === 'lite/');
    for (const file of ['game.js', 'game.wasm', 'game.data', 'textures/cloud.webp?v=2']) {
        assert.equal(build.locateFile(file, 'ignored/'), base + expected + file);
    }
}

const budget = 960 * 540;
assert.deepEqual(drawingBufferSize(1600, 900, 2, budget), {width: 960, height: 540});
assert.deepEqual(drawingBufferSize(900, 1600, 1, budget), {width: 540, height: 960});
assert.deepEqual(drawingBufferSize(240, 135, 2, budget), {width: 480, height: 270});
assert.equal(drawingBufferSize(0, 900, 1, budget), null);
assert.equal(drawingBufferSize(1600, 900, 1, 0), null);
for (const [width, height] of [[1513, 732], [1, 2000000], [2000000, 1]]) {
    const size = drawingBufferSize(width, height, 1.5, budget);
    assert.ok(size.width >= 1 && size.height >= 1 && size.width * size.height <= budget);
}

const custom = {fullDir: 'desktop/', liteDir: 'small/', maxLiteGiB: 4};
assert.equal(selectWebBuild(custom, browser('', 4)).locateFile('game.js'), base + 'small/game.js');
assert.equal(selectWebBuild(custom, browser('', 8)).locateFile('game.js'), base + 'desktop/game.js');
assert.throws(() => selectWebBuild({...config, liteDir: 'lite'}, browser('', 1)), TypeError);

function loseContext(build, trace) {
    const canvas = new EventTarget();
    build.watchContext(canvas, {
        stop: () => trace.push('stop'),
        failed: () => trace.push('failed')
    });
    const loss = new Event('webglcontextlost', {cancelable: true});
    canvas.dispatchEvent(loss);
    assert.ok(loss.defaultPrevented);
    canvas.dispatchEvent(new Event('webglcontextlost'));
}

const page = browser('?quality=full', 1);
const full = selectWebBuild(config, page);
page.location.href += '&lang=en#level=4';
const trace = [];
loseContext(full, trace);
assert.deepEqual(trace, ['stop']);
assert.equal(page.location.reloads, 1);
assert.equal(page.history.link.href, 'https://example.org/play/?quality=lite&lang=en#level=4');

const reloaded = browser(page.history.link.search + page.history.link.hash, 8);
const lite = selectWebBuild(config, reloaded);
loseContext(lite, trace);
assert.deepEqual(trace, ['stop', 'stop', 'failed']);
assert.equal(reloaded.location.reloads, 0);
assert.throws(() => lite.restart('auto'), TypeError);
lite.restart('full');
assert.equal(reloaded.location.reloads, 1);
assert.equal(reloaded.history.link.href, page.location.href);
console.log('Web build selection, package paths, drawing sizes and context recovery passed');
