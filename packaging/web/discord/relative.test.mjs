// Does a relative URL still find the game's own files once Discord's patch is
// installed?
//
// It did not. patchUrlMappings resolves relative URLs against the origin, the
// game lives at /play/, and so inside the Activity every streamed file --
// maps, music, the AI model -- was fetched from /data/... and 404'd. A browser
// opening the same page was fine, and so was every check the deploy runs,
// because those fetch absolute URLs from outside. It was reported from
// Discord as "This world could not be downloaded: data/STDmaps/1939.odmap".
//
// So this runs Discord's SHIPPED patchUrlMappings, then the shell's own
// odKeepRelativeUrls read out of shell.html, in a page whose address is
// /play/, and asks where a relative fetch and a relative XHR actually go.

import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import vm from 'node:vm';

import { patchUrlMappings } from '@discord/embedded-app-sdk';

const SHELL = process.env.OD_SHELL ||
    fileURLToPath(new URL('../../../shell.html', import.meta.url));
const HOST = '1547303703370014830.discordsays.com';
const PAGE = `https://${HOST}/play/?frame_id=f1&instance_id=i1`;
const MAPPINGS = [{ prefix: '/api', target: 'opendoctrines-net.opendoctrines.workers.dev' }];
const MAP = 'data/STDmaps/1939.odmap';

/** The shell's odKeepRelativeUrls, as shipped. */
function shellFix() {
    const html = readFileSync(SHELL, 'utf8');
    const start = html.indexOf('function odKeepRelativeUrls(w) {');
    assert.notEqual(start, -1, 'shell.html no longer defines odKeepRelativeUrls');
    const end = html.indexOf('\n}\n', start);
    assert.notEqual(end, -1, 'could not find the end of odKeepRelativeUrls');
    assert.notEqual(html.indexOf('odKeepRelativeUrls(window)'), -1,
                    'odKeepRelativeUrls is defined but never called');
    const ctx = { URL, Array };
    vm.createContext(ctx);
    vm.runInContext(html.slice(start, end + 2), ctx);
    return ctx.odKeepRelativeUrls;
}

/**
 * A page at /play/ with recording fetch and XHR, then Discord's patch, then
 * (if asked) the shell's. Returns where each request really went.
 */
function page({ withFix }) {
    const sent = [];
    class XHR { open(method, url) { sent.push(String(url)); } }
    globalThis.XMLHttpRequest = XHR;
    globalThis.window = {
        location: { protocol: 'https:', host: HOST, origin: `https://${HOST}` },
        document: { baseURI: PAGE },
        fetch: (url) => { sent.push(String(url)); return Promise.resolve(); },
        XMLHttpRequest: XHR,
    };
    patchUrlMappings(MAPPINGS);
    if (withFix) shellFix()(globalThis.window);
    return {
        fetch: (u) => { globalThis.window.fetch(u); return sent.at(-1); },
        xhr: (u) => { new XHR().open('GET', u, true); return sent.at(-1); },
    };
}

test('a map asked for from /play/ is fetched from /play/', () => {
    const p = page({ withFix: true });
    assert.equal(p.fetch(MAP), `https://${HOST}/play/${MAP}`);
    assert.equal(p.xhr(MAP), `https://${HOST}/play/${MAP}`);
});

test('the account service is still mapped through the proxy', () => {
    const p = page({ withFix: true });
    assert.equal(p.fetch('https://opendoctrines-net.opendoctrines.workers.dev/health'),
                 `https://${HOST}/api/health`);
});

test('absolute and root-relative URLs are left as they were', () => {
    const p = page({ withFix: true });
    assert.equal(p.fetch('https://example.com/x'), 'https://example.com/x');
    assert.equal(p.fetch('/play/OpenDoctrines.wasm'), `https://${HOST}/play/OpenDoctrines.wasm`);
});

test("WITHOUT the shell's fix, Discord's patch sends it to the root", () => {
    // The reason the fix exists. If this starts failing, Discord resolves
    // against the page now and the fix is harmless but no longer needed.
    const p = page({ withFix: false });
    assert.equal(p.fetch(MAP), `https://${HOST}/${MAP}`);
    assert.equal(p.xhr(MAP), `https://${HOST}/${MAP}`);
});
