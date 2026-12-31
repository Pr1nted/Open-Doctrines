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
  - odnet.js is embedded (TurboWarp asks once to allow it: it runs
    unsandboxed, because it writes into the emulator's RAM)
  - at the green flag the extension takes the keyboard and starts serving
    the mailbox odget downloads through

The device tree, the emulator and the terminal are the original's.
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
