// Open Doctrines network extension for TurboWarp (unsandboxed).
//
// Scratch has no way to fetch a binary file: the gallery's Fetch extension
// returns text, and a sandboxed extension can only hand a project values one
// reporter call at a time, far too slow for megabytes. This one fetches over
// HTTPS and writes the bytes straight into a list, one item per byte, where
// the project (the RISC-V machine in "Linux on Scratch") reads them.
//
// The browser still applies CORS. GitHub release downloads are refused (their
// file host sends no Access-Control-Allow-Origin); raw.githubusercontent.com,
// jsDelivr and the project's own worker are allowed.
(function (Scratch) {
  "use strict";
  if (!Scratch.extensions.unsandboxed) {
    throw new Error("odnet must run unsandboxed: it writes into the project's lists");
  }
  const vm = Scratch.vm;

  let status = "idle";
  let fetched = 0;

  function findList(name, target) {
    const own = target && target.lookupVariableByNameAndType(name, "list");
    if (own) return own;
    const stage = vm.runtime.getTargetForStage();
    return stage.lookupVariableByNameAndType(name, "list");
  }

  async function fetchBytes(url) {
    if (!(await Scratch.canFetch(url))) throw new Error("not allowed to fetch " + url);
    const r = await Scratch.fetch(url);
    if (!r.ok) throw new Error("HTTP " + r.status);
    const total = Number(r.headers.get("content-length")) || 0;
    const reader = r.body.getReader();
    const parts = [];
    let n = 0;
    for (;;) {
      const c = await reader.read();
      if (c.done) break;
      parts.push(c.value);
      n += c.value.length;
      status = total ? "downloading " + Math.floor((n * 100) / total) + "%" : "downloading " + n;
    }
    const out = new Uint8Array(n);
    let o = 0;
    for (const p of parts) { out.set(p, o); o += p.length; }
    return out;
  }

  // ── The keyboard ──
  //
  // Scratch's key hats see one key at a time with no modifiers: no capitals,
  // no Ctrl-C, and Tab moves the browser's focus instead of reaching the
  // project. While this is on, every keydown is turned into the bytes a VT100
  // terminal sends and appended to a list (the terminal's input buffer), and
  // the keys a terminal needs are kept from the browser. The project's own key
  // hats must be off meanwhile, or each key arrives twice.
  let keyList = null;
  const enc = new TextEncoder();
  const CSI = (s) => [27, 91].concat(Array.from(s, (c) => c.charCodeAt(0)));
  const SPECIAL = {
    Enter: [10], Backspace: [0x7f], Tab: [9], Escape: [27],
    ArrowUp: CSI("A"), ArrowDown: CSI("B"), ArrowRight: CSI("C"), ArrowLeft: CSI("D"),
    Home: CSI("H"), End: CSI("F"), Insert: CSI("2~"), Delete: CSI("3~"),
    PageUp: CSI("5~"), PageDown: CSI("6~"),
  };

  function bytesFor(e) {
    if (e.metaKey) return null;                       // leave Cmd shortcuts to the browser
    if (e.key === "Tab" && e.shiftKey) return CSI("Z");
    if (SPECIAL[e.key]) return (e.altKey ? [27] : []).concat(SPECIAL[e.key]);
    if (e.key.length !== 1 && !(e.key.length === 2 && e.key.codePointAt(0) > 0xffff)) return null;
    if (e.ctrlKey && !e.altKey) {
      const c = e.key.toUpperCase().charCodeAt(0);
      if (c >= 64 && c <= 95) return [c & 0x1f];      // Ctrl-@ .. Ctrl-_, Ctrl-C is 3
      if (e.key === " ") return [0];
      if (e.key === "?") return [0x7f];
      return null;
    }
    const b = Array.from(enc.encode(e.key));
    return e.altKey ? [27].concat(b) : b;
  }

  function onKeyDown(e) {
    if (!keyList) return;
    const t = e.target;
    if (t && (t.isContentEditable || t.tagName === "INPUT" || t.tagName === "TEXTAREA" || t.tagName === "SELECT")) return;
    const b = bytesFor(e);
    if (!b) return;
    e.preventDefault();
    e.stopPropagation();
    for (const x of b) keyList.value.push(x);
    keyList._monitorUpToDate = false;
  }
  document.addEventListener("keydown", onKeyDown, true);

  // ── The mailbox ──
  //
  // How a program inside the emulated Linux downloads a file (tools/scratch/
  // odget.c has the other half). The machine has no MMU, so a program's
  // addresses are physical, and its RAM is a list here, one byte per item, item
  // N being address 0x80000000 + N. The mailbox is at 0x83FFC000, in the top of
  // RAM the device tree keeps from the kernel.
  const MBOX = 0x3ffc000;
  const RAM_BASE = 0x80000000;
  const M = { magic: 0, state: 4, seq: 8, size: 12, buffer: 16, received: 20,
              offset: 24, capacity: 28, length: 32, url: 64, message: 1088 };
  const MAGIC = 0x424d444f;
  const ST = { IDLE: 0, REQUEST: 1, SIZED: 2, BUFFER: 3, CHUNK: 5, FAILED: 8 };
  // A file goes over in pieces the size of odget's buffer: with no MMU a
  // buffer the size of the file would be one contiguous block of the
  // machine's memory, the one the game itself needs when it starts.

  let ramList = null;
  let serving = false;
  let job = null;                 // { seq, bytes, written } or { seq, pending: true }

  const rd8 = (r, o) => Number(r[o]) & 255;
  const rd32 = (r, o) => (rd8(r, o) | (rd8(r, o + 1) << 8) | (rd8(r, o + 2) << 16) | (rd8(r, o + 3) << 24)) >>> 0;
  function wr32(r, o, v) { for (let i = 0; i < 4; i++) r[o + i] = (v >>> (8 * i)) & 255; }
  function rdStr(r, o, max) {
    const b = [];
    for (let i = 0; i < max; i++) { const c = rd8(r, o + i); if (!c) break; b.push(c); }
    return new TextDecoder().decode(Uint8Array.from(b));
  }
  function wrStr(r, o, max, text) {
    const b = new TextEncoder().encode(text).slice(0, max - 1);
    for (let i = 0; i < b.length; i++) r[o + i] = b[i];
    r[o + b.length] = 0;
  }
  function fail(r, seq, text) {
    wrStr(r, MBOX + M.message, 1024, text);
    wr32(r, MBOX + M.state, ST.FAILED);
    job = null;
    status = "error: " + text;
  }

  function serveTick() {
    if (!serving || !ramList) return;
    const r = ramList.value;
    if (r.length < MBOX + 4096 || rd32(r, MBOX + M.magic) !== MAGIC) return;
    const state = rd32(r, MBOX + M.state);
    const seq = rd32(r, MBOX + M.seq);
    if (state === ST.REQUEST && (!job || job.seq !== seq)) {
      const url = rdStr(r, MBOX + M.url, 1024);
      job = { seq, pending: true };
      fetchBytes(url).then((bytes) => {
        if (!job || job.seq !== seq) return;
        job = { seq, bytes, written: 0 };
        wr32(r, MBOX + M.size, bytes.length);
        wr32(r, MBOX + M.received, 0);
        wr32(r, MBOX + M.state, ST.SIZED);
        status = "sizing " + bytes.length;
      }, (e) => fail(r, seq, String(e && e.message ? e.message : e) + " (" + url + ")"));
    } else if (state === ST.BUFFER && job && job.seq === seq && job.bytes) {
      const { bytes } = job;
      const base = rd32(r, MBOX + M.buffer) - RAM_BASE;
      const cap = rd32(r, MBOX + M.capacity);
      const off = rd32(r, MBOX + M.offset);
      const len = Math.min(cap, bytes.length - off);
      if (off > bytes.length || len <= 0) { fail(r, seq, "bad offset " + off); return; }
      if (base < 0 || base + len > MBOX) { fail(r, seq, "buffer outside RAM"); return; }
      for (let i = 0; i < len; i++) r[base + i] = bytes[off + i];
      wr32(r, MBOX + M.length, len);
      wr32(r, MBOX + M.received, off + len);
      wr32(r, MBOX + M.state, ST.CHUNK);
      status = "sent " + (off + len) + " of " + bytes.length;
      if (off + len === bytes.length) {
        fetched = bytes.length;
        status = "done";
        job = { seq, finished: true };
      }
    }
  }
  setInterval(serveTick, 50);

  // ── The screen ──
  //
  // make_sb3.py puts a simple-framebuffer in the device tree: 480x360 (a
  // stage's own size; it is scaled to fill a larger one), r5g6b5, two bytes a pixel, at FB below the mailbox. Linux makes it
  // /dev/fb0. A program says when there is something to look at through a
  // control block in the mailbox page (tools/scratch/odfb.c is the C side):
  //   +0 magic "ODFB"   +4 frame counter, bumped after each frame
  //   +8 show (1) or hand the stage back to the terminal (0)
  // Each animation frame, if the counter moved, the framebuffer is converted
  // and drawn over the stage as a layer of its own, above the terminal.
  const FB = 0x3fa4000, FB_W = 480, FB_H = 360;
  const SCR = MBOX + 0x900, SCR_MAGIC = 0x4246444f;
  const screen = { canvas: null, ctx: null, img: null, skin: -1, drawable: -1, seq: -1, shown: false, forced: null };

  // The whole stage, whatever its size (TurboWarp lets a project set its own;
  // "Linux on Scratch" is 960x720).
  function screenScale() {
    const w = vm.runtime.stageWidth || 480, h = vm.runtime.stageHeight || 360;
    return [(100 * w) / FB_W, (100 * h) / FB_H];
  }

  function screenSetup() {
    const r = vm.renderer;
    if (!r || screen.drawable >= 0) return !!r;
    screen.canvas = document.createElement("canvas");
    screen.canvas.width = FB_W;
    screen.canvas.height = FB_H;
    screen.ctx = screen.canvas.getContext("2d");
    screen.img = screen.ctx.createImageData(FB_W, FB_H);
    screen.skin = r.createBitmapSkin(screen.canvas, 1, [FB_W / 2, FB_H / 2]);
    screen.drawable = r.createDrawable("sprite");
    r.updateDrawableSkinId(screen.drawable, screen.skin);
    r.updateDrawableProperties(screen.drawable, { position: [0, 0], scale: screenScale(), visible: false });
    return true;
  }

  function screenPaint(ram) {
    const d = screen.img.data;
    for (let i = 0, o = FB, p = 0; i < FB_W * FB_H; i++, o += 2, p += 4) {
      const v = (ram[o] & 255) | ((ram[o + 1] & 255) << 8);
      const r5 = v >>> 11, g6 = (v >>> 5) & 63, b5 = v & 31;
      d[p] = (r5 << 3) | (r5 >>> 2);
      d[p + 1] = (g6 << 2) | (g6 >>> 4);
      d[p + 2] = (b5 << 3) | (b5 >>> 2);
      d[p + 3] = 255;
    }
    screen.ctx.putImageData(screen.img, 0, 0);
    vm.renderer.updateBitmapSkin(screen.skin, screen.canvas, 1, [FB_W / 2, FB_H / 2]);
  }

  function screenTick() {
    requestAnimationFrame(screenTick);
    if (!ramList || !screenSetup()) return;
    const r = ramList.value;
    if (r.length < FB + FB_W * FB_H * 2) return;
    const live = rd32(r, SCR) === SCR_MAGIC;
    const want = screen.forced !== null ? screen.forced : live && rd32(r, SCR + 8) === 1;
    const seq = live ? rd32(r, SCR + 4) : 0;
    if (want && (seq !== screen.seq || !screen.shown)) {
      screenPaint(r);
      screen.seq = seq;
    }
    if (want !== screen.shown) {
      screen.shown = want;
      vm.renderer.updateDrawableProperties(screen.drawable, { visible: want, scale: screenScale() });
      if (want) vm.renderer.setDrawableOrder(screen.drawable, Infinity, "sprite", false);
    }
    if (want) vm.runtime.requestRedraw();
  }
  requestAnimationFrame(screenTick);

  // ── The M extension ──
  //
  // Operands arrive as the unsigned 32-bit values in REG. Products are built
  // from 16-bit halves, so nothing passes 2^53 on the way.
  function mulhu(a, b) {
    const a0 = a & 0xffff, a1 = a >>> 16, b0 = b & 0xffff, b1 = b >>> 16;
    const lo = a0 * b0, m1 = a1 * b0, m2 = a0 * b1;
    const carry = ((lo >>> 16) + (m1 & 0xffff) + (m2 & 0xffff)) >>> 16;
    return (a1 * b1 + (m1 >>> 16) + (m2 >>> 16) + carry) >>> 0;
  }
  function mulDiv(ir, a, b) {
    a >>>= 0; b >>>= 0;
    const sa = a | 0, sb = b | 0;
    switch (Math.floor(ir / 4096) % 8) {
      case 0: return Math.imul(a, b) >>> 0;
      case 1: return (mulhu(a, b) - (sa < 0 ? b : 0) - (sb < 0 ? a : 0)) >>> 0;
      case 2: return (mulhu(a, b) - (sa < 0 ? b : 0)) >>> 0;
      case 3: return mulhu(a, b);
      case 4:
        if (b === 0) return 0xffffffff;
        if (sa === -0x80000000 && sb === -1) return a;
        return Math.trunc(sa / sb) >>> 0;
      case 5: return b === 0 ? 0xffffffff : Math.floor(a / b);
      case 6:
        if (b === 0) return a;
        if (sa === -0x80000000 && sb === -1) return 0;
        return (sa % sb) >>> 0;
      default: return b === 0 ? a : a % b;
    }
  }

  // ── The FPU ──
  //
  // RV32F and RV32D for the emulator, which has neither. Without them every
  // float operation in a program is a libgcc routine of 50 to 100 integer
  // instructions, each of them several Scratch blocks; the game is mostly
  // floats. A Scratch number is already a double, so here an FP instruction
  // is one call. make_sb3.py routes the opcodes the emulator does not know to
  // fpu(), fflags/frm/fcsr to the CSR blocks, and keeps mstatus.FS (which
  // Linux reads to decide whether to save these registers on a task switch)
  // across the emulator's trap entry and mret, which rebuild mstatus.
  //
  // Simplifications, the same as the C reference it is tested against: the
  // arithmetic rounds to nearest even whatever the rounding mode says, the
  // fused multiply-adds round twice, NaN results are canonical, and fflags is
  // a register nothing sets. Conversions to integer honour every mode.
  const fbuf = new ArrayBuffer(256);
  const fD = new Float64Array(fbuf);          // f[i] as a double
  const fW = new Uint32Array(fbuf);           // f[i] is fW[2i] (low), fW[2i+1] (high)
  const cbuf = new ArrayBuffer(8);
  const cF = new Float32Array(cbuf);
  const cW = new Uint32Array(cbuf);
  const fpu = { frm: 0, fflags: 0, rval: 0, wroteInt: false, dirty: false };

  function getS(i) {                          // a single, NaN-boxed in a 64-bit register
    if (fW[2 * i + 1] !== 0xffffffff) return NaN;
    cW[0] = fW[2 * i];
    return cF[0];
  }
  function setS(i, v) {
    if (v !== v) fW[2 * i] = 0x7fc00000;
    else { cF[0] = v; fW[2 * i] = cW[0]; }
    fW[2 * i + 1] = 0xffffffff;
  }
  function setD(i, v) {
    if (v !== v) { fW[2 * i] = 0; fW[2 * i + 1] = 0x7ff80000; } else fD[i] = v;
  }
  const sbits = (i) => (fW[2 * i + 1] !== 0xffffffff ? 0x7fc00000 : fW[2 * i]);

  function roundRm(x, rm) {
    switch (rm) {
      case 1: return Math.trunc(x);
      case 2: return Math.floor(x);
      case 3: return Math.ceil(x);
      case 4: return x < 0 ? -Math.floor(-x + 0.5) : Math.floor(x + 0.5);
      default: {
        let r = Math.floor(x);
        const d = x - r;
        if (d > 0.5 || (d === 0.5 && r % 2 !== 0)) r += 1;
        return r;
      }
    }
  }
  function toInt(x, rm, uns) {
    if (x !== x) return uns ? 0xffffffff : 0x7fffffff;
    const r = roundRm(x, rm);
    if (uns) return r <= 0 ? 0 : r >= 4294967295 ? 0xffffffff : r;
    if (r >= 2147483647) return 0x7fffffff;
    if (r <= -2147483648) return 0x80000000;
    return r >>> 0;
  }
  function fclass(dbl, i) {
    let sign, e, mzero, quiet, eall;
    if (dbl) {
      const hi = fW[2 * i + 1], lo = fW[2 * i];
      sign = hi >>> 31; e = (hi >>> 20) & 0x7ff; eall = e === 0x7ff;
      mzero = (hi & 0xfffff) === 0 && lo === 0; quiet = (hi >>> 19) & 1;
    } else {
      const w = sbits(i);
      sign = w >>> 31; e = (w >>> 23) & 0xff; eall = e === 0xff;
      mzero = (w & 0x7fffff) === 0; quiet = (w >>> 22) & 1;
    }
    if (eall) return mzero ? (sign ? 1 : 1 << 7) : (quiet ? 1 << 9 : 1 << 8);
    if (e === 0) return mzero ? (sign ? 1 << 3 : 1 << 4) : (sign ? 1 << 2 : 1 << 5);
    return sign ? 1 << 1 : 1 << 6;
  }
  const rdw = (r, o) => ((r[o] & 255) | ((r[o + 1] & 255) << 8) | ((r[o + 2] & 255) << 16) | ((r[o + 3] & 255) << 24)) >>> 0;
  function wrw(r, o, v) { r[o] = v & 255; r[o + 1] = (v >>> 8) & 255; r[o + 2] = (v >>> 16) & 255; r[o + 3] = v >>> 24; }

  // One instruction. x(i) reads integer register i; ram is the RAM list's
  // array. Returns 0 or the emulator's trap code (3 illegal instruction, 6
  // load fault, 8 store fault, with the address in fpu.rval). fpu.wroteInt
  // says whether fpu.rval goes to integer register rd.
  function fpuExec(ir, x, ram, ramBase, ramSize) {
    const op = ir & 0x7f, rd = (ir >>> 7) & 31, f3 = (ir >>> 12) & 7;
    const r1 = (ir >>> 15) & 31, r2 = (ir >>> 20) & 31, f7 = ir >>> 25;
    fpu.wroteInt = false;
    fpu.dirty = false;
    if (op === 0x07 || op === 0x27) {
      const imm = op === 0x07 ? (ir >> 20) : (((ir >> 25) << 5) | rd);
      const n = f3 === 2 ? 4 : f3 === 3 ? 8 : 0;
      if (!n) return 3;
      const a = (x(r1) + imm - ramBase) >>> 0;
      if (a > ramSize - n) { fpu.rval = (a + ramBase) >>> 0; return op === 0x07 ? 6 : 8; }
      if (op === 0x07) {
        fW[2 * rd] = rdw(ram, a);
        fW[2 * rd + 1] = n === 4 ? 0xffffffff : rdw(ram, a + 4);
        fpu.dirty = true;
      } else {
        wrw(ram, a, fW[2 * r2]);
        if (n === 8) wrw(ram, a + 4, fW[2 * r2 + 1]);
      }
      return 0;
    }
    if (op === 0x43 || op === 0x47 || op === 0x4b || op === 0x4f) {
      const fmt = f7 & 3, r3 = ir >>> 27;
      if (fmt > 1) return 3;
      const a = fmt ? fD[r1] : getS(r1), b = fmt ? fD[r2] : getS(r2), c = fmt ? fD[r3] : getS(r3);
      const p = a * b;
      const r = op === 0x43 ? p + c : op === 0x47 ? p - c : op === 0x4b ? -p + c : -p - c;
      if (fmt) setD(rd, r); else setS(rd, r);
      fpu.dirty = true;
      return 0;
    }
    if (op !== 0x53 || (f7 & 2)) return 3;
    const dbl = f7 & 1;
    const a = dbl ? fD[r1] : getS(r1), b = dbl ? fD[r2] : getS(r2);
    const rm = f3 === 7 ? fpu.frm & 7 : f3;
    let r;
    switch (f7 >>> 2) {
      case 0x00: r = a + b; break;
      case 0x01: r = a - b; break;
      case 0x02: r = a * b; break;
      case 0x03: r = a / b; break;
      case 0x0b: if (r2) return 3; r = Math.sqrt(a); break;
      case 0x04: {                              // sign injection, on the bits
        if (f3 > 2) return 3;
        if (dbl) {
          const hi1 = fW[2 * r1 + 1], lo1 = fW[2 * r1];
          let s = fW[2 * r2 + 1] & 0x80000000;
          if (f3 === 1) s ^= 0x80000000; else if (f3 === 2) s ^= hi1 & 0x80000000;
          fW[2 * rd] = lo1;
          fW[2 * rd + 1] = ((hi1 & 0x7fffffff) | s) >>> 0;
        } else {
          const x1 = sbits(r1);
          let s = sbits(r2) & 0x80000000;
          if (f3 === 1) s ^= 0x80000000; else if (f3 === 2) s ^= x1 & 0x80000000;
          fW[2 * rd] = ((x1 & 0x7fffffff) | s) >>> 0;
          fW[2 * rd + 1] = 0xffffffff;
        }
        fpu.dirty = true;
        return 0;
      }
      case 0x05:                                // min, max; -0 is below +0
        if (f3 > 1) return 3;
        if (a !== a && b !== b) r = NaN;
        else if (a !== a) r = b;
        else if (b !== b) r = a;
        else if (a === b) r = (f3 === 0) === (a === 0 ? 1 / a < 0 : a < 0) ? a : b;
        else r = (f3 === 0) === (a < b) ? a : b;
        break;
      case 0x08:                                // between formats
        if (dbl && r2 === 0) { setD(rd, getS(r1)); fpu.dirty = true; return 0; }
        if (!dbl && r2 === 1) { setS(rd, fD[r1]); fpu.dirty = true; return 0; }
        return 3;
      case 0x14:                                // compare
        if (f3 === 2) fpu.rval = a === b ? 1 : 0;
        else if (f3 === 1) fpu.rval = a < b ? 1 : 0;
        else if (f3 === 0) fpu.rval = a <= b ? 1 : 0;
        else return 3;
        fpu.wroteInt = true;
        return 0;
      case 0x18:                                // fcvt.w[u].fmt
        if (r2 > 1) return 3;
        fpu.rval = toInt(a, rm, r2);
        fpu.wroteInt = true;
        return 0;
      case 0x1a: {                              // fcvt.fmt.w[u]
        if (r2 > 1) return 3;
        const v = r2 ? x(r1) : x(r1) | 0;
        if (dbl) setD(rd, v); else setS(rd, v);
        fpu.dirty = true;
        return 0;
      }
      case 0x1c:                                // fmv.x.w, fclass
        if (f3 === 0 && !dbl && r2 === 0) { fpu.rval = fW[2 * r1]; fpu.wroteInt = true; return 0; }
        if (f3 === 1 && r2 === 0) { fpu.rval = fclass(dbl, r1); fpu.wroteInt = true; return 0; }
        return 3;
      case 0x1e:                                // fmv.w.x
        if (f3 || dbl || r2) return 3;
        fW[2 * rd] = x(r1);
        fW[2 * rd + 1] = 0xffffffff;
        fpu.dirty = true;
        return 0;
      default: return 3;
    }
    if (dbl) setD(rd, r); else setS(rd, r);
    fpu.dirty = true;
    return 0;
  }

  // The emulator's own variables and lists, found once per sprite.
  let machine = null;
  function machineOf(target) {
    if (machine && machine.target === target) return machine;
    const v = (n) => {
      const found = target.lookupVariableByNameAndType(n, "");
      if (!found) throw new Error("odnet: the FPU needs the variable " + n);
      return found;
    };
    const l = (n) => {
      const found = target.lookupVariableByNameAndType(n, "list");
      if (!found) throw new Error("odnet: the FPU needs the list " + n);
      return found;
    };
    machine = { target, reg: l("REG"), ram: l("RAM"), rval: v("__rval"), rdid: v("__rdid"),
                mstatus: v("state.mstatus"), base: v("&RV32_RAM_IMAGE_OFFSET"), size: v("&RAM_AMT"), fs: 0 };
    return machine;
  }

  class OdNet {
    getInfo() {
      return {
        id: "odnet",
        name: "OD Network",
        color1: "#3a6b5a",
        blocks: [
          {
            opcode: "fetchToList",
            blockType: Scratch.BlockType.COMMAND,
            text: "fetch [URL] into list [LIST]",
            arguments: {
              URL: { type: Scratch.ArgumentType.STRING,
                     defaultValue: "https://raw.githubusercontent.com/Pr1nted/Open-Doctrines/main/VERSION" },
              LIST: { type: Scratch.ArgumentType.STRING, defaultValue: "download" },
            },
          },
          {
            opcode: "keyboardOn",
            blockType: Scratch.BlockType.COMMAND,
            text: "send the keyboard to list [LIST]",
            arguments: { LIST: { type: Scratch.ArgumentType.STRING, defaultValue: "Terminal.inputBuffer" } },
          },
          { opcode: "keyboardOff", blockType: Scratch.BlockType.COMMAND, text: "stop sending the keyboard" },
          {
            opcode: "connect",
            blockType: Scratch.BlockType.COMMAND,
            text: "serve downloads to the Linux machine: RAM list [LIST] of sprite [SPRITE]",
            arguments: {
              LIST: { type: Scratch.ArgumentType.STRING, defaultValue: "RAM" },
              SPRITE: { type: Scratch.ArgumentType.STRING, defaultValue: "RISCV" },
            },
          },
          { opcode: "getStatus", blockType: Scratch.BlockType.REPORTER, text: "fetch status" },
          { opcode: "getFetched", blockType: Scratch.BlockType.REPORTER, text: "fetched bytes" },
          {
            opcode: "fpu",
            blockType: Scratch.BlockType.REPORTER,
            text: "trap from FPU instruction [IR]",
            arguments: { IR: { type: Scratch.ArgumentType.NUMBER, defaultValue: 0 } },
          },
          {
            opcode: "fpuCsrRead",
            blockType: Scratch.BlockType.REPORTER,
            text: "FPU CSR [CSR]",
            arguments: { CSR: { type: Scratch.ArgumentType.NUMBER, defaultValue: 3 } },
          },
          {
            opcode: "fpuCsrWrite",
            blockType: Scratch.BlockType.COMMAND,
            text: "set FPU CSR [CSR] to [VALUE]",
            arguments: { CSR: { type: Scratch.ArgumentType.NUMBER, defaultValue: 3 },
                         VALUE: { type: Scratch.ArgumentType.NUMBER, defaultValue: 0 } },
          },
          {
            opcode: "screenMode",
            blockType: Scratch.BlockType.COMMAND,
            text: "screen: [MODE]",
            arguments: { MODE: { type: Scratch.ArgumentType.STRING, menu: "screenModes", defaultValue: "as the program says" } },
          },
          {
            opcode: "fpuMstatus",
            blockType: Scratch.BlockType.REPORTER,
            text: "mstatus [VALUE] as read",
            arguments: { VALUE: { type: Scratch.ArgumentType.NUMBER, defaultValue: 0 } },
          },
          {
            opcode: "mulDiv",
            blockType: Scratch.BlockType.REPORTER,
            text: "M extension [IR] of [A] and [B]",
            arguments: {
              IR: { type: Scratch.ArgumentType.NUMBER, defaultValue: 0 },
              A: { type: Scratch.ArgumentType.NUMBER, defaultValue: 0 },
              B: { type: Scratch.ArgumentType.NUMBER, defaultValue: 0 },
            },
          },
          { opcode: "fpuSaveFS", blockType: Scratch.BlockType.COMMAND, text: "remember mstatus.FS" },
          { opcode: "fpuRestoreFS", blockType: Scratch.BlockType.COMMAND, text: "put back mstatus.FS" },
        ],
        menus: {
          screenModes: { acceptReporters: false, items: ["as the program says", "always", "never"] },
        },
      };
    }

    async fetchToList(args, util) {
      const list = findList(Scratch.Cast.toString(args.LIST), util && util.target);
      if (!list) { status = "error: no list named " + args.LIST; return; }
      status = "starting";
      fetched = 0;
      try {
        const bytes = await fetchBytes(Scratch.Cast.toString(args.URL));
        list.value = Array.from(bytes);
        list._monitorUpToDate = false;
        fetched = bytes.length;
        status = "done";
      } catch (e) {
        status = "error: " + (e && e.message ? e.message : e);
      }
    }

    keyboardOn(args, util) {
      keyList = findList(Scratch.Cast.toString(args.LIST), util && util.target) || null;
    }
    keyboardOff() { keyList = null; }

    connect(args) {
      const t = vm.runtime.getSpriteTargetByName(Scratch.Cast.toString(args.SPRITE));
      ramList = t ? t.lookupVariableByNameAndType(Scratch.Cast.toString(args.LIST), "list") : null;
      serving = !!ramList;
      status = serving ? "serving the Linux machine" : "error: no list " + args.LIST + " in " + args.SPRITE;
    }

    getStatus() { return status; }
    getFetched() { return fetched; }

    fpu(args, util) {
      const m = machineOf(util.target);
      const reg = m.reg.value;
      const trap = fpuExec(Number(args.IR) >>> 0, (i) => Number(reg[i]) >>> 0, m.ram.value,
                           Number(m.base.value), Number(m.size.value));
      if (trap === 0) {
        if (fpu.wroteInt) m.rval.value = fpu.rval; else m.rdid.value = 0;
        if (fpu.dirty) {
          const ms = Number(m.mstatus.value);
          if (Math.floor(ms / 8192) % 4 !== 3) m.mstatus.value = ms + (3 - Math.floor(ms / 8192) % 4) * 8192;
        }
      } else if (trap === 6 || trap === 8) {
        m.rval.value = fpu.rval;
      }
      if (trap === 0 && (Number(args.IR) & 0x7f) === 0x27) m.ram._monitorUpToDate = false;
      return trap;
    }
    fpuCsrRead(args) {
      const c = Number(args.CSR);
      return c === 1 ? fpu.fflags : c === 2 ? fpu.frm : c === 3 ? fpu.fflags | (fpu.frm << 5) : 0;
    }
    fpuCsrWrite(args) {
      const c = Number(args.CSR), v = Number(args.VALUE) >>> 0;
      if (c === 1) fpu.fflags = v & 31;
      else if (c === 2) fpu.frm = v & 7;
      else if (c === 3) { fpu.fflags = v & 31; fpu.frm = (v >>> 5) & 7; }
    }
    screenMode(args) {
      const m = Scratch.Cast.toString(args.MODE);
      screen.forced = m === "always" ? true : m === "never" ? false : null;
    }
    // MUL, MULH, MULHSU, MULHU, DIV, DIVU, REM, REMU, exactly. The project's
    // own blocks multiplied in doubles (MUL lost its low bits past 2^53) and
    // floored signed division where RISC-V truncates.
    mulDiv(args) {
      return mulDiv(Number(args.IR), Number(args.A), Number(args.B));
    }

    // mstatus as an instruction reads it: SD (bit 31) says FS is dirty. On
    // hardware it is computed, and Linux tests it, not FS, when it decides
    // whether to save a task's FPU registers on a switch; with SD never set
    // it never saved them, and two programs using floats corrupted each other.
    fpuMstatus(args) {
      const ms = Number(args.VALUE) % 0x80000000;
      return Math.floor(ms / 8192) % 4 === 3 ? ms + 0x80000000 : ms;
    }
    fpuSaveFS(args, util) {
      const m = machineOf(util.target);
      m.fs = Math.floor(Number(m.mstatus.value) / 8192) % 4;
    }
    fpuRestoreFS(args, util) {
      const m = machineOf(util.target);
      const ms = Number(m.mstatus.value);
      m.mstatus.value = ms - (Math.floor(ms / 8192) % 4) * 8192 + m.fs * 8192;
    }
  }

  // For tests/scratch_fpu_test.js: the same function the blocks call.
  if (typeof globalThis !== "undefined" && globalThis.__odnetTest) {
    globalThis.__odnetTest.mulDiv = mulDiv;
    globalThis.__odnetTest.fpu = { fpuExec, fpu, fW, fD };
  }

  Scratch.extensions.register(new OdNet());
})(Scratch);
