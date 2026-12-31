// Replays muldiv.c's cases through mulDiv in tools/scratch/odnet.js.
"use strict";
const fs = require("fs");
const path = require("path");
globalThis.__odnetTest = {};
globalThis.document = { addEventListener() {} };
globalThis.requestAnimationFrame = () => 0;
const Scratch = { extensions: { unsandboxed: true, register() {} }, vm: {},
                  BlockType: {}, ArgumentType: {}, Cast: {} };
new Function("Scratch", fs.readFileSync(path.join(__dirname, "../../tools/scratch/odnet.js"), "utf8"))(Scratch);
const { mulDiv } = globalThis.__odnetTest;
const names = ["mul", "mulh", "mulhsu", "mulhu", "div", "divu", "rem", "remu"];
const lines = fs.readFileSync(process.argv[2], "utf8").split("\n").filter(Boolean);
let bad = 0;
for (const line of lines) {
  const [ir, a, b, want] = line.split(" ").map((h) => parseInt(h, 16) >>> 0);
  const got = mulDiv(ir, a, b);
  if (got !== want && bad++ < 5)
    console.log(`MISMATCH ${names[(ir >>> 12) & 7]} ${line}: got ${got.toString(16).padStart(8, "0")}`);
}
console.log(bad ? `scratch muldiv: ${bad} of ${lines.length} differ` : `scratch muldiv: ${lines.length} cases agree`);
process.exit(bad ? 1 : 0);
