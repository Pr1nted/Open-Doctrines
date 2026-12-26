#!/usr/bin/env python3
"""
Copy the project's policy documents into data/docs/, where the game reads them.

The main menu's "Pledges & Information" screen shows the README, the code of
conduct, the licence, the security policy, the accessibility statement, the CLA
and the AI pledge. They live at the top of the repository, where GitHub and
every reader of the source expect them; the game can only open what is under
data/, which is what ships. So data/docs/ holds byte-for-byte copies, and this
keeps them that way.

    python3 tools/sync_docs.py          write the copies
    python3 tools/sync_docs.py --check  exit 1 if any copy has drifted

--check runs in tests/run_all.sh, so editing a document without re-running
this fails the suite instead of shipping last month's licence.

The list below is also the order the screen shows them in; keep it in step
with DOCS in src/Game_Docs.cpp.
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "data", "docs")
DOCS = [
    "README.md",
    "CODE_OF_CONDUCT.md",
    "LICENSE",
    "SECURITY.md",
    "ACCESSIBILITY.md",
    "CLA.md",
    "AI-PLEDGE.md",
    "CENSOR.md",
]


def main():
    check = "--check" in sys.argv[1:]
    drift = []
    for name in DOCS:
        src = os.path.join(ROOT, name)
        dst = os.path.join(OUT, name)
        with open(src, "rb") as f:
            want = f.read()
        have = None
        if os.path.exists(dst):
            with open(dst, "rb") as f:
                have = f.read()
        if have == want:
            continue
        if check:
            drift.append(name)
            continue
        os.makedirs(OUT, exist_ok=True)
        with open(dst, "wb") as f:
            f.write(want)
        print(f"wrote data/docs/{name}")
    extra = sorted(set(os.listdir(OUT)) - set(DOCS)) if os.path.isdir(OUT) else []
    if check:
        if drift or extra:
            for name in drift:
                print(f"data/docs/{name} differs from {name}")
            for name in extra:
                print(f"data/docs/{name} is not one of the documents")
            print("run: python3 tools/sync_docs.py")
            return 1
        print(f"ok    {len(DOCS)} documents, data/docs matches")
        return 0
    for name in extra:
        os.remove(os.path.join(OUT, name))
        print(f"removed data/docs/{name}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
