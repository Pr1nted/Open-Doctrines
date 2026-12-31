// Replays gen.c's cases through the FPU in tools/scratch/odnet.js and fails on
// the first result that differs by a bit from the C reference.
"use strict";
const fs = require("fs");
const path = require("path");
globalThis.__odnetTest = {};
globalThis.document = { addEventListener() {} };
globalThis.requestAnimationFrame = () => 0;
const Scratch = { extensions: { unsandboxed: true, register() {} }, vm: {},
                  BlockType: {}, ArgumentType: {}, Cast: {} };
new Function("Scratch", fs.readFileSync(path.join(__dirname, "../../tools/scratch/odnet.js"), "utf8"))(Scratch);
const { fpuExec, fpu, fW } = globalThis.__odnetTest.fpu;
const hex = (h) => Array.from({ length: h.length / 2 }, (_, i) => parseInt(h.substr(2 * i, 2), 16));
const lines = fs.readFileSync(process.argv[2], "utf8").split("\n").filter(Boolean);
let bad = 0;
for (const line of lines) {
  const [inp, out] = line.split(" | ");
  const a = inp.split(" "), b = out.split(" ");
  const ir = parseInt(a[0], 16) >>> 0;
  fpu.frm = Number(a[1]);
  const x = [0]; for (let i = 0; i < 7; i++) x.push(parseInt(a[2 + i], 16) >>> 0);
  for (let i = 0; i < 32; i++) { fW[2 * i] = 0; fW[2 * i + 1] = 0; }
  for (let i = 0; i < 8; i++) { const h = a[9 + i]; fW[2 * i + 1] = parseInt(h.slice(0, 8), 16); fW[2 * i] = parseInt(h.slice(8), 16); }
  const ram = hex(a[17]);
  const trap = fpuExec(ir, (i) => x[i], ram, 0x80000000, 64);
  const got = [String(trap), (!trap && fpu.wroteInt) ? "1" : "0",
               ((trap === 6 || trap === 8 || (!trap && fpu.wroteInt)) ? fpu.rval >>> 0 : 0).toString(16).padStart(8, "0"),
               trap ? "0" : (fpu.dirty ? "1" : "0")];
  for (let i = 0; i < 8; i++) got.push(fW[2 * i + 1].toString(16).padStart(8, "0") + fW[2 * i].toString(16).padStart(8, "0"));
  got.push(ram.map((v) => (v & 255).toString(16).padStart(2, "0")).join(""));
  if (got.join(" ") !== b.join(" ")) {
    if (bad++ < 5) console.log("MISMATCH ir=" + a[0] + "\n  in   " + inp + "\n  want " + out + "\n  got  " + got.join(" "));
  }
}
console.log(bad ? `scratch fpu: ${bad} of ${lines.length} differ` : `scratch fpu: ${lines.length} cases agree`);
process.exit(bad ? 1 : 0);
