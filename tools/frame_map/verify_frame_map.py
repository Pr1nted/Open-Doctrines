#!/usr/bin/env python3
"""Check a --simulate log against the .expected.json written by
make_frame_map.py --probes N: every [FRAMEMAP] line must show the right frame
for its turn, the right number of BLK provinces and the right probe owners.

    python3 tools/frame_map/verify_frame_map.py run.log map.expected.json
"""
import json
import sys

log = open(sys.argv[1]).read()
e = json.load(open(sys.argv[2]))
ok = bad = 0


def framemap_lines(text):
    """(frame, turn, flipped, blk, probes) for every
    "frame N turn N flipped N blk N[ probes X]", probes "" when absent."""
    out, i = [], text.find("frame ")
    while i >= 0:
        nums, j = [], i
        for word in ("frame ", " turn ", " flipped ", " blk "):
            if not text.startswith(word, j):
                break
            a = j = j + len(word)
            while j < len(text) and text[j].isdecimal():
                j += 1
            if j == a:
                break
            nums.append(text[a:j])
        if len(nums) == 4:
            probes = ""
            if text.startswith(" probes ", j):
                a = k = j + len(" probes ")
                while k < len(text) and not text[k].isspace():
                    k += 1
                if k > a:
                    probes, j = text[a:k], k
            out.append((*nums, probes))
            i = text.find("frame ", j)
        else:
            i = text.find("frame ", i + 1)
    return out


for m in framemap_lines(log):
    f, t, b, pr = int(m[0]), int(m[1]), int(m[3]), m[4]
    want_pr = "".join(e["probe_owners"][f]) if e["probes"] else ""
    good = b == e["blk"][f] and pr == want_pr and t % e["frames"] == f
    ok += good
    bad += not good
    if not good:
        print(f"MISMATCH frame {f} turn {t}: blk {b} want {e['blk'][f]}  probes {pr} want {want_pr}")
errs = [l for l in log.splitlines() if "[SCRIPT]" in l and "rror" in l]
print(f"{ok} frame(s) match, {bad} mismatch(es), {len(errs)} script error line(s)")
sys.exit(1 if bad or errs or not ok else 0)
