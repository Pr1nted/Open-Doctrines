#!/usr/bin/env python3
"""Make "Open Doctrines on Scratch" from "Linux 6.1.14-rv32ima On Scratch".

    python3 tools/scratch/make_sb3.py <original.sb3> <Image> <out.sb3>

The original is Tacodiva7729's TurboWarp project, on bilman66alt's RISC-V
emulator in Scratch, after cnlohr's mini-rv32ima (scratch.mit.edu/projects/
1201938491, CC BY-SA 2.0). What changes:

  - RISCV.ROM, the kernel and its initramfs, becomes <Image>: the one
    tools/scratch/build_toolchain.sh builds, with odget, od-install and
    od-play in it and the shell on ttyS0 (so Ctrl-C works)
  - the Input sprite's 76 key hats go: tools/scratch/odnet.js sends the whole
    keyboard instead (capitals, Ctrl, Tab, Esc, arrows), and both at once
    would type every key twice
  - the emulator gets RV32F and RV32D: opcodes it does not know go to
    odnet.js, as do fflags/frm/fcsr, mstatus.FS survives its trap entry and
    mret, and the device tree says rv32imafd
  - odnet.js is embedded (TurboWarp asks once to allow it: it runs
    unsandboxed, because it writes into the emulator's RAM)
  - at the green flag the extension takes the keyboard and starts serving
    the mailbox odget downloads through

The rest of the emulator, and the terminal, are the original's.
"""
import json
import base64
import sys
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent


def load_project(zf):
    raw = zf.read("project.json")
    # The original carries a few bytes that are not UTF-8 (inside a font list);
    # surrogateescape keeps them byte for byte on the way back out.
    return json.loads(raw.decode("utf-8", "surrogateescape"))


def list_named(target, name):
    for key, value in target["lists"].items():
        if value[0] == name:
            return value
    raise SystemExit(f"make_sb3: no list {name!r} in {target['name']}")


def remove_script(blocks, top_id):
    """Delete a script and everything under it."""
    stack = [top_id]
    while stack:
        bid = stack.pop()
        b = blocks.pop(bid, None)
        if not isinstance(b, dict):
            continue
        if b.get("next"):
            stack.append(b["next"])
        for value in b.get("inputs", {}).values():
            for item in value[1:]:
                if isinstance(item, str) and item in blocks:
                    stack.append(item)


# The machine's memory map, as the device tree gives it to Linux. The top
# 16 KiB of RAM was already kept from the kernel for the mailbox and the
# device tree itself; the screen goes just below it.
RAM_BASE = 0x80000000
MBOX = 0x83FFC000
FB_W, FB_H = 480, 360                    # the Scratch stage
FB_STRIDE = FB_W * 2                     # r5g6b5
FB_SIZE = FB_STRIDE * FB_H
FB_ADDR = (MBOX - FB_SIZE) & ~0x3FFF     # 0x83FA4000
DTB_ADDR = 0x83FFF000


def fdt_parse(dtb):
    """A flattened device tree as (header bytes, reserve map, root node).
    A node is [name, [(prop, value bytes)], [children]]."""
    be = lambda o: int.from_bytes(dtb[o:o + 4], "big")
    if be(0) != 0xD00DFEED:
        raise SystemExit("make_sb3: the DTB is not a flattened device tree")
    off_struct, off_strings, off_rsv = be(8), be(12), be(16)
    strings = dtb[off_strings:off_strings + be(32)]
    pad = lambda n: (n + 3) & ~3
    o, stack, root = off_struct, [], None
    while True:
        tok = be(o)
        if tok == 1:
            n = dtb.index(b"\0", o + 4)
            node = [dtb[o + 4:n].decode("ascii"), [], []]
            if stack:
                stack[-1][2].append(node)
            else:
                root = node
            stack.append(node)
            o += 4 + pad(n - (o + 4) + 1)
        elif tok == 2:
            stack.pop(); o += 4
        elif tok == 3:
            ln, nameoff = be(o + 4), be(o + 8)
            name = strings[nameoff:strings.index(b"\0", nameoff)].decode("ascii")
            stack[-1][1].append((name, dtb[o + 12:o + 12 + ln]))
            o += 12 + pad(ln)
        elif tok == 4:
            o += 4
        elif tok == 9:
            break
        else:
            raise SystemExit(f"make_sb3: unknown DTB token {tok}")
    rsv = dtb[off_rsv:off_struct] if off_rsv < off_struct else (0).to_bytes(16, "big")
    return dtb[:40], rsv, root


def fdt_build(header, rsv, root):
    strings, offsets, out = bytearray(), {}, bytearray()
    pad = lambda b: b + b"\0" * (-len(b) % 4)
    def walk(node):
        nonlocal out
        out += (1).to_bytes(4, "big") + pad(node[0].encode("ascii") + b"\0")
        for name, value in node[1]:
            if name not in offsets:
                offsets[name] = len(strings)
                strings.extend(name.encode("ascii") + b"\0")
            out += (3).to_bytes(4, "big") + len(value).to_bytes(4, "big") + offsets[name].to_bytes(4, "big")
            out += pad(value)
        for child in node[2]:
            walk(child)
        out += (2).to_bytes(4, "big")
    walk(root)
    out += (9).to_bytes(4, "big")
    h = bytearray(header)
    off_rsv = 40
    off_struct = off_rsv + len(rsv)
    off_strings = off_struct + len(out)
    # Padded to 16 bytes: a loader that puts it at the end of RAM, as
    # mini-rv32ima's does, would otherwise put it at an odd address, and Linux
    # faults reading a device tree that is not 8-byte aligned.
    strings.extend(b"\0" * (-(off_strings + len(strings)) % 16))
    total = off_strings + len(strings)
    for i, v in ((4, total), (8, off_struct), (12, off_strings), (16, off_rsv), (32, len(strings)), (36, len(out))):
        h[i:i + 4] = v.to_bytes(4, "big")
    return bytes(h + rsv + out + strings)


def machine_dtb(dtb):
    """The original device tree, changed for Open Doctrines:
      - riscv,isa is rv32imafd: odnet.js supplies F and D, and Linux turns the
        FPU on only if the device tree says it is there
      - a simple-framebuffer, 480x360 r5g6b5 (the stage), at FB_ADDR; Linux
        makes it /dev/fb0 and odnet.js paints it onto the stage
      - memory ends where the screen starts"""
    header, rsv, root = fdt_parse(dtb)
    u32 = lambda *v: b"".join(x.to_bytes(4, "big") for x in v)
    cpus = memory = 0
    def visit(node):
        nonlocal cpus, memory
        for i, (name, _) in enumerate(node[1]):
            if name == "riscv,isa":
                node[1][i] = (name, b"rv32imafd\0"); cpus += 1
            if name == "device_type" and node[1][i][1] == b"memory\0":
                regs = [j for j, (n, _) in enumerate(node[1]) if n == "reg"]
                node[1][regs[0]] = ("reg", u32(0, RAM_BASE, 0, FB_ADDR - RAM_BASE)); memory += 1
        for child in node[2]:
            visit(child)
    visit(root)
    if not cpus or memory != 1:
        raise SystemExit("make_sb3: the DTB has no riscv,isa or not one memory node")
    root[2] = [c for c in root[2] if not c[0].startswith("framebuffer@")]
    root[2].append([f"framebuffer@{FB_ADDR:x}", [
        ("compatible", b"simple-framebuffer\0"),
        ("reg", u32(0, FB_ADDR, 0, FB_SIZE)),
        ("width", u32(FB_W)), ("height", u32(FB_H)), ("stride", u32(FB_STRIDE)),
        ("format", b"r5g6b5\0"),
    ], []])
    return fdt_build(header, rsv, root)


def proc_body(blocks, proccode):
    """The first statement of a custom block's definition."""
    for b in blocks.values():
        if isinstance(b, dict) and b["opcode"] == "procedures_definition":
            proto = blocks[b["inputs"]["custom_block"][1]]
            if proto["mutation"]["proccode"] == proccode:
                return b["next"]
    raise SystemExit(f"make_sb3: no custom block {proccode!r}")


def script_of(blocks, bid):
    """The custom block (or hat) a block belongs to."""
    while blocks[bid]["parent"]:
        bid = blocks[bid]["parent"]
    b = blocks[bid]
    if b["opcode"] == "procedures_definition":
        return blocks[b["inputs"]["custom_block"][1]]["mutation"]["proccode"]
    return b["opcode"]


def new_block(blocks, bid, opcode, inputs=None, fields=None):
    blocks[bid] = {"opcode": opcode, "next": None, "parent": None, "inputs": inputs or {},
                   "fields": fields or {}, "shadow": False, "topLevel": False}
    return bid


def insert_before(blocks, target, bid):
    parent = blocks[target]["parent"]
    blocks[bid]["parent"] = parent
    blocks[bid]["next"] = target
    blocks[target]["parent"] = bid
    p = blocks[parent]
    if p.get("next") == target:
        p["next"] = bid
    else:
        for value in p.get("inputs", {}).values():
            if value[1] == target:
                value[1] = bid


def insert_after(blocks, target, bid):
    nxt = blocks[target]["next"]
    blocks[bid]["parent"] = target
    blocks[bid]["next"] = nxt
    if nxt:
        blocks[nxt]["parent"] = bid
    blocks[target]["next"] = bid


def arg_reporter(blocks, bid, name, parent):
    new_block(blocks, bid, "argument_reporter_string_number", fields={"VALUE": [name, None]})
    blocks[bid]["parent"] = parent
    return bid


def fix_muldiv(riscv):
    """Replace the M extension with odnet_mulDiv, which gets it right.

    The original multiplies in doubles, so MUL loses its low bits once a
    product passes 2^53 and MULH its sign, and DIV and REM floor where RISC-V
    truncates toward zero. Booting Linux never noticed; inflating a zip and
    64-bit time arithmetic did.
    """
    B = riscv["blocks"]
    var_id = {v[0]: k for k, v in riscv["variables"].items()}
    op = proc_body(B, "OPCODE_OP")
    hits = []
    bid = op
    while bid:
        b = B[bid]
        # funct7 bit 0, ir / 2^25: the M extension
        if b["opcode"] == "control_if_else" and _mentions(B, b["inputs"]["CONDITION"][1], "33554432"):
            hits.append(bid)
        bid = b["next"]
    if len(hits) != 1:
        raise SystemExit(f"make_sb3: expected one M-extension branch in OPCODE_OP, found {len(hits)}")
    branch = B[hits[0]]
    old = branch["inputs"]["SUBSTACK"][1]
    remove_script(B, old)
    var = lambda name: [3, [12, name, var_id[name]], [10, ""]]
    new_block(B, "odMulDiv", "odnet_mulDiv", {"IR": var("__ir"), "A": var("__rs1"), "B": var("__rs2")})
    new_block(B, "odMulSet", "data_setvariableto", {"VALUE": [3, "odMulDiv", [10, ""]]},
              {"VARIABLE": ["__rval", var_id["__rval"]]})
    new_block(B, "odMulStop", "control_stop", {}, {"STOP_OPTION": ["this script", None]})
    B["odMulStop"]["mutation"] = {"tagName": "mutation", "children": [], "hasnext": "false"}
    B["odMulDiv"]["parent"] = "odMulSet"
    B["odMulSet"]["parent"] = hits[0]
    B["odMulSet"]["next"] = "odMulStop"
    B["odMulStop"]["parent"] = "odMulSet"
    branch["inputs"]["SUBSTACK"] = [2, "odMulSet"]


def _mentions(blocks, bid, text):
    """Whether a reporter, or anything inside it, has text as a literal."""
    stack = [bid]
    while stack:
        b = blocks.get(stack.pop())
        if not isinstance(b, dict):
            continue
        for value in b.get("inputs", {}).values():
            for item in value[1:]:
                if isinstance(item, str):
                    stack.append(item)
                elif isinstance(item, list) and len(item) > 1 and str(item[1]) == text:
                    return True
    return False


def add_fpu(riscv):
    """Give the emulator F and D through odnet.js (see "The FPU" there)."""
    B = riscv["blocks"]
    var_id = {v[0]: k for k, v in riscv["variables"].items()}
    is_set = lambda b, name: (isinstance(b, dict) and b["opcode"] == "data_setvariableto"
                              and b["fields"]["VARIABLE"][0] == name)

    # Opcodes executeInstruction does not know: its last statement sets the
    # illegal-instruction trap. It now asks the FPU, which says 3 for what it
    # does not know either.
    last = proc_body(B, "executeInstruction")
    while B[last]["next"]:
        last = B[last]["next"]
    if not (is_set(B[last], "__trap") and B[last]["inputs"]["VALUE"][1] == [10, "3"]):
        raise SystemExit("make_sb3: executeInstruction does not end in the illegal-instruction trap")
    new_block(B, "odFpu", "odnet_fpu",
              {"IR": [3, [12, "__ir", var_id["__ir"]], [4, "0"]]})
    B["odFpu"]["parent"] = last
    B[last]["inputs"]["VALUE"] = [3, "odFpu", [10, "3"]]

    # fflags, frm and fcsr: CSRs the emulator does not know reach
    # handleOtherCSRRead, which ends "set __rval to 0", and handleOtherCSRWrite.
    last = proc_body(B, "handleOtherCSRRead %s")
    while B[last]["next"]:
        last = B[last]["next"]
    if not (is_set(B[last], "__rval") and B[last]["inputs"]["VALUE"][1] == [10, "0"]):
        raise SystemExit("make_sb3: handleOtherCSRRead does not end in __rval = 0")
    new_block(B, "odCsrR", "odnet_fpuCsrRead", {"CSR": [3, "odCsrRArg", [4, "0"]]})
    B["odCsrR"]["parent"] = last
    arg_reporter(B, "odCsrRArg", "csrno", "odCsrR")
    B[last]["inputs"]["VALUE"] = [3, "odCsrR", [10, "0"]]

    first = proc_body(B, "handleOtherCSRWrite %s %s")
    new_block(B, "odCsrW", "odnet_fpuCsrWrite",
              {"CSR": [3, "odCsrWArg", [4, "0"]], "VALUE": [3, "odCsrWVal", [4, "0"]]})
    arg_reporter(B, "odCsrWArg", "csrno", "odCsrW")
    arg_reporter(B, "odCsrWVal", "value", "odCsrW")
    insert_before(B, first, "odCsrW")

    # Reading mstatus: SD (bit 31) is FS dirty, computed as hardware does.
    # Linux tests SD to decide whether to save the FPU registers on a task
    # switch (see fpuMstatus in odnet.js).
    reads = [bid for bid, b in B.items() if is_set(b, "__rval") and script_of(B, bid) == "ZICSR_GET_RVAL"
             and b["inputs"]["VALUE"][1][:2] == [12, "state.mstatus"]]
    if len(reads) != 1:
        raise SystemExit(f"make_sb3: expected one read of mstatus, found {len(reads)}")
    new_block(B, "odMstatus", "odnet_fpuMstatus",
              {"VALUE": [3, [12, "state.mstatus", var_id["state.mstatus"]], [4, "0"]]})
    B["odMstatus"]["parent"] = reads[0]
    B[reads[0]]["inputs"]["VALUE"] = [3, "odMstatus", [10, ""]]

    # mstatus.FS across trap entry ("0.Run Frame": mstatus is set, ORed with
    # the privilege, set again) and mret (OPCODE_ZICSR: set from ___a___).
    entry = [bid for bid, b in B.items() if is_set(b, "state.mstatus")
             and script_of(B, bid) == "0.Run Frame" and B[b["next"]]["opcode"] == "procedures_call"]
    mret = [bid for bid, b in B.items() if is_set(b, "state.mstatus")
            and script_of(B, bid) == "OPCODE_ZICSR" and is_set(B[b["parent"]], "___a___")]
    if len(entry) != 1 or len(mret) != 1:
        raise SystemExit(f"make_sb3: expected one trap entry and one mret, found {len(entry)} and {len(mret)}")
    second = B[B[entry[0]]["next"]]["next"]
    if not is_set(B[second], "state.mstatus"):
        raise SystemExit("make_sb3: the trap entry does not set mstatus twice")
    for n, (first_set, last_set) in enumerate([(entry[0], second), (mret[0], mret[0])]):
        new_block(B, f"odFsSave{n}", "odnet_fpuSaveFS")
        new_block(B, f"odFsBack{n}", "odnet_fpuRestoreFS")
        insert_before(B, first_set, f"odFsSave{n}")
        insert_after(B, last_set, f"odFsBack{n}")


def main():
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    original, image, out = (Path(a) for a in sys.argv[1:])

    with zipfile.ZipFile(original) as zf:
        project = load_project(zf)
        assets = {n: zf.read(n) for n in zf.namelist() if n != "project.json"}

    targets = {t["name"]: t for t in project["targets"]}
    stage = next(t for t in project["targets"] if t.get("isStage"))

    # The kernel. Numbers, not strings: the emulator adds 0 to every byte it
    # copies into RAM, so either works, and numbers are smaller in JSON.
    rom = list_named(stage, "RISCV.ROM")
    rom[1] = list(image.read_bytes())

    # The device tree: F and D, the screen, and memory ending below it.
    dtb = list_named(stage, "RISCV.DTB")
    dtb[1] = list(machine_dtb(bytes(int(b) for b in dtb[1])))
    # The emulator copies it to a fixed place, 0x83FFFB40, which leaves 1216
    # bytes before the end of RAM: the original's last 320, its strings, were
    # dropped (a list item past the end cannot be replaced), and this one is
    # longer still. 0x83FFF000 is in the same reserved top 16 KiB, above the
    # mailbox and the screen's control block, with room for all of it.
    riscv = targets["RISCV"]
    dtb_at = DTB_ADDR - RAM_BASE
    if len(dtb[1]) > RAM_BASE + 0x4000000 - DTB_ADDR:
        raise SystemExit("make_sb3: the DTB does not fit above DTB_ADDR")
    moved = 0
    for k, v in riscv["variables"].items():
        if v[0] == "dtb_ptr":
            v[1] = dtb_at
    for b in riscv["blocks"].values():
        if (isinstance(b, dict) and b["opcode"] == "data_setvariableto"
                and b["fields"]["VARIABLE"][0] == "dtb_ptr"):
            b["inputs"]["VALUE"] = [1, [10, str(dtb_at)]]
            moved += 1
    if moved != 1:
        raise SystemExit(f"make_sb3: expected one place that sets dtb_ptr, found {moved}")
    add_fpu(targets["RISCV"])
    fix_muldiv(targets["RISCV"])

    # The key hats.
    inp = targets["Input"]
    hats = [bid for bid, b in inp["blocks"].items()
            if isinstance(b, dict) and b.get("topLevel") and b["opcode"] == "event_whenkeypressed"]
    for bid in hats:
        remove_script(inp["blocks"], bid)

    # The extension, embedded so the project works from a file.
    src = (HERE / "odnet.js").read_bytes()
    project.setdefault("extensions", [])
    if "odnet" not in project["extensions"]:
        project["extensions"].append("odnet")
    project.setdefault("extensionURLs", {})["odnet"] = (
        "data:application/javascript;base64," + base64.b64encode(src).decode("ascii"))

    # At the green flag: take the keyboard, serve the mailbox.
    blocks = stage["blocks"]
    ids = ["odnetFlag", "odnetKeys", "odnetServe"]
    for i in ids:
        blocks.pop(i, None)
    blocks["odnetFlag"] = {
        "opcode": "event_whenflagclicked", "next": "odnetKeys", "parent": None,
        "inputs": {}, "fields": {}, "shadow": False, "topLevel": True, "x": 600, "y": 0}
    blocks["odnetKeys"] = {
        "opcode": "odnet_keyboardOn", "next": "odnetServe", "parent": "odnetFlag",
        "inputs": {"LIST": [1, [10, "Terminal.inputBuffer"]]}, "fields": {},
        "shadow": False, "topLevel": False}
    blocks["odnetServe"] = {
        "opcode": "odnet_connect", "next": None, "parent": "odnetKeys",
        "inputs": {"LIST": [1, [10, "RAM"]], "SPRITE": [1, [10, "RISCV"]]}, "fields": {},
        "shadow": False, "topLevel": False}

    data = json.dumps(project, separators=(",", ":"), ensure_ascii=False)
    out.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        zf.writestr("project.json", data.encode("utf-8", "surrogateescape"))
        for name, blob in sorted(assets.items()):
            zf.writestr(name, blob)
    print(f"make_sb3: {out} ({out.stat().st_size // 1024} KB): kernel {len(rom[1])} bytes, "
          f"{len(hats)} key hats removed, odnet embedded")


if __name__ == "__main__":
    main()
