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

    getStatus() { return status; }
    getFetched() { return fetched; }
  }

  Scratch.extensions.register(new OdNet());
})(Scratch);
