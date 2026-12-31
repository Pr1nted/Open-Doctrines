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
        ],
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
  }

  Scratch.extensions.register(new OdNet());
})(Scratch);
