// Does a click land where the pointer is, in the web build, at every DPR?
//
//   node tests/web_pointer/probe.mjs [build-web dir]
//
// Serves the built page, opens it in headless Chrome at devicePixelRatio 0.8,
// 1, 1.25, 1.5 and 2, clicks at known CSS positions with real (CDP) mouse input,
// and reads the game's [POINTER] line (OD_POINTER_PROBE, enabled on web by
// ?od_pointer_probe). The click in screen pixels is css * canvas.width /
// cssWidth; the game's interpretation in screen pixels is getMouse() * ui.
// They must agree to within a pixel.
//
// Why: 9b05bd28. Dropping FLAG_WINDOW_HIGHDPI on web made pointerScale() fall
// through to devicePixelRatio, and on a 125%/150% Windows display every click
// landed at 1/dpr of the cursor -- dead menus, wrong country. A Mac at dpr 1
// in the browser pane never showed it. Non-integer DPRs are the point here.

import { createServer } from "node:http";
import { readFile, stat } from "node:fs/promises";
import { join, extname, resolve } from "node:path";
import puppeteer from "puppeteer";

const root = resolve(process.argv[2] || "build-web");
// 0.8 is browser zoom 80% on a 100% display: below 1 the canvas backing is
// clamped to 1 while devicePixelRatio is not, which 1.3.4b got wrong too.
const DPRS = [0.8, 1, 1.25, 1.5, 2];
const VIEW = { width: 1280, height: 720 };
// Away from the centre menu column and the corner icons; a click that hits
// nothing still produces a [POINTER] line, which is all this needs.
const POINTS = [[80, 300], [300, 600], [1000, 400], [200, 150], [900, 650]];
const TOL = 1.5;

// "got=X,Y dpi=D ui=U" out of a [POINTER] line: [whole, X, Y, D, U] as
// strings, from the first "got=" that fits, or null. X and Y are runs of
// [-0-9.], D and U runs of [0-9.].
function pointerFields(line) {
    const run = (at, chars) => { let i = at; while (i < line.length && chars.includes(line[i])) i++; return i; };
    const SIGNED = "-0123456789.", PLAIN = "0123456789.";
    for (let at = line.indexOf("got="); at !== -1; at = line.indexOf("got=", at + 1)) {
        const fields = [];
        let i = at + 4;
        // Each field's characters, and the text that must follow it.
        for (const [chars, sep] of [[SIGNED, ","], [SIGNED, " dpi="], [PLAIN, " ui="], [PLAIN, ""]]) {
            const end = run(i, chars);
            if (end === i) break;
            fields.push(line.slice(i, end));
            i = end;
            if (sep && !line.startsWith(sep, i)) break;
            i += sep.length;
        }
        if (fields.length === 4) return [line.slice(at, i), ...fields];
    }
    return null;
}

const TYPES = { ".html": "text/html", ".js": "text/javascript", ".wasm": "application/wasm",
                ".data": "application/octet-stream", ".png": "image/png", ".json": "application/json" };
const server = createServer(async (req, res) => {
    try {
        let p = decodeURIComponent(new URL(req.url, "http://x").pathname);
        if (p.endsWith("/")) p += "index.html";
        const f = join(root, p);
        if (!f.startsWith(root) || !(await stat(f)).isFile()) throw 0;
        res.writeHead(200, { "Content-Type": TYPES[extname(f)] || "application/octet-stream" });
        res.end(await readFile(f));
    } catch { res.writeHead(404); res.end(); }
});
await new Promise(r => server.listen(0, "127.0.0.1", r));
const url = `http://127.0.0.1:${server.address().port}/index.html?od_pointer_probe=1`;

const browser = await puppeteer.launch({
    headless: true,
    args: ["--use-angle=swiftshader", "--enable-unsafe-swiftshader", "--no-sandbox", "--mute-audio"],
});
const sleep = ms => new Promise(r => setTimeout(r, ms));
let failures = 0, checks = 0;

for (const dpr of DPRS) {
    const page = await browser.newPage();
    await page.setViewport({ ...VIEW, deviceScaleFactor: dpr });
    const lines = [];
    page.on("console", m => { const t = m.text(); if (t.startsWith("[POINTER]")) lines.push(t); });
    page.on("pageerror", e => console.log(`  page error: ${e.message}`));
    await page.goto(url, { waitUntil: "load" });

    const click = async (x, y) => {
        await page.mouse.move(x, y);
        await sleep(150);
        await page.mouse.down();
        await sleep(200);          // span a frame or two: raylib polls once per frame
        await page.mouse.up();
        await sleep(250);
    };
    // Wait for the main loop: keep clicking a harmless spot until it answers.
    const t0 = Date.now();
    while (!lines.length && Date.now() - t0 < 180000) await click(POINTS[0][0], POINTS[0][1]);
    if (!lines.length) {
        console.log(`  FAIL dpr ${dpr}: the game never logged a [POINTER] line (did it load?)`);
        failures++; await page.close(); continue;
    }
    const geo = await page.evaluate(() => {
        const c = document.getElementById("canvas"), r = c.getBoundingClientRect();
        return { w: c.width, h: c.height, cssW: r.width, cssH: r.height, left: r.left, top: r.top };
    });
    for (const [x, y] of POINTS) {
        lines.length = 0;
        // Up to five clicks, each given four seconds to be reported: a screen
        // the previous click opened can hold the main loop. The click at
        // (1000,400) opens one that holds it ~10 s on a CI runner, and three
        // tries of two seconds (about 8 s in all) missed (200,150) after it at
        // dpr 0.8 -- the position was never wrong, the wait was short.
        for (let i = 0; i < 5 && !lines.length; i++) {
            await click(x, y);
            for (const t = Date.now(); !lines.length && Date.now() - t < 4000; ) await sleep(100);
        }
        checks++;
        if (!lines.length) { console.log(`  FAIL dpr ${dpr} (${x},${y}): no [POINTER] line`); failures++; continue; }
        const m = pointerFields(lines[lines.length - 1]);
        const ex = (x - geo.left) * geo.w / geo.cssW, ey = (y - geo.top) * geo.h / geo.cssH;
        const gx = +m[1] * +m[4], gy = +m[2] * +m[4];
        const ok = Math.abs(gx - ex) <= TOL && Math.abs(gy - ey) <= TOL;
        if (!ok) failures++;
        console.log(`  ${ok ? "ok  " : "FAIL"} dpr ${dpr} css (${x},${y}) -> expected screen ` +
                    `(${ex.toFixed(1)},${ey.toFixed(1)}), game (${gx.toFixed(1)},${gy.toFixed(1)})` +
                    `  canvas ${geo.w}x${geo.h}  ${lines[lines.length - 1]}`);
    }
    await page.close();
}

await browser.close();
server.close();
console.log(`${checks} click(s) checked, ${failures} failure(s)`);
process.exit(failures || !checks ? 1 : 0);
