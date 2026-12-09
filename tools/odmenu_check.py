#!/usr/bin/env python3
"""Check the menu themes against the tutorial.

    python3 tools/odmenu_check.py            # report
    python3 tools/odmenu_check.py --check    # exit 1 on an error (run_all.sh)

The tutorial points at named UI targets ("point=main.multiplayer"), never at
positions, so it works under any theme (docs/design/odmenu-plan.md). That only
holds while a theme keeps the ids: one that HIDES or REMOVES an element the
tutorial points at still loads and still plays -- the tutorial's pointer just
has nothing to point at.

So, for every theme in data/menus/ (built in) and data/themes/ (the player's):
  - ERROR  it does not read: bad JSON, no name, a base that is not installed,
           bases that go round in a circle;
  - WARN   it hides or removes an element whose id some tutorial step points at,
           where Classic -- the base of every theme -- provides that element.

Ids the game draws itself (the sidebar's tab.army, the corner's menu.style)
are offered by code under every theme and are not this tool's business.

Inheritance is folded here the way src/menu/MenuJson.cpp folds it: objects
key by key, "elements"/"children" by id, "remove": true deletes. The parse
itself (templates, styles, anchors) is the game's job and MenuModelTest's.
"""
import argparse
import glob
import json
import os
import sys
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIRS = [os.path.join(ROOT, "data", "menus"), os.path.join(ROOT, "data", "themes")]


def read_theme(path):
    """theme.json with its screens folded in under "screens"."""
    files = {}
    if os.path.isdir(path):
        for f in glob.glob(os.path.join(path, "**", "*.json"), recursive=True):
            files[os.path.relpath(f, path).replace(os.sep, "/")] = open(f, encoding="utf-8").read()
    else:
        with zipfile.ZipFile(path) as z:
            for n in z.namelist():
                if n.endswith(".json"):
                    files[n] = z.read(n).decode("utf-8")
    if "theme.json" not in files:
        raise ValueError("no theme.json")
    doc = json.loads(files["theme.json"])
    screens = doc.get("screens", {}) if isinstance(doc.get("screens"), dict) else {}
    for name, text in files.items():
        sid = name[len("screens/"):-len(".json")]
        if (name.startswith("screens/") and name.endswith(".json")
                and len(name) > len("screens/.json") and "\n" not in sid):
            screens[sid] = json.loads(text)
    doc["screens"] = screens
    return doc


def merge_list(base, child):
    out = [dict(b) if isinstance(b, dict) else b for b in base]
    def index(i):
        for k, e in enumerate(out):
            if isinstance(e, dict) and e.get("id") == i:
                return k
        return -1
    for c in child:
        if not isinstance(c, dict):
            out.append(c)
            continue
        at = index(c.get("id", "")) if c.get("id") else -1
        if c.get("remove"):
            if at >= 0:
                out.pop(at)
            continue
        if at >= 0:
            m = merge(out[at], c)
            m.pop("after", None)
            m.pop("before", None)
            out[at] = m
            continue
        n = {k: v for k, v in c.items() if k not in ("after", "before")}
        pos = len(out)
        if c.get("after") and index(c["after"]) >= 0:
            pos = index(c["after"]) + 1
        elif c.get("before") and index(c["before"]) >= 0:
            pos = index(c["before"])
        out.insert(pos, n)
    return out


def merge(base, child):
    if not isinstance(base, dict) or not isinstance(child, dict):
        return child
    out = dict(base)
    for k, v in child.items():
        if k in out and isinstance(out[k], dict) and isinstance(v, dict):
            out[k] = merge(out[k], v)
        elif k in ("elements", "children") and isinstance(out.get(k), list) and isinstance(v, list):
            out[k] = merge_list(out[k], v)
        else:
            out[k] = v
    return out


def ids_of(doc):
    """screen/id -> hidden?, for every element in every screen."""
    out = {}
    def walk(sid, els):
        for e in els or []:
            if isinstance(e, dict) and e.get("id"):
                out[e["id"]] = bool(e.get("hidden"))
                walk(sid, e.get("children"))
    for sid, s in (doc.get("screens") or {}).items():
        walk(sid, s.get("elements") if isinstance(s, dict) else None)
    return out


POINT_CHARS = frozenset("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.:-")


def tutorial_targets():
    targets = set()
    for f in glob.glob(os.path.join(ROOT, "data", "dialog", "en", "*.oddlg")):
        text = open(f, encoding="utf-8").read()
        i = text.find("point=")
        while i >= 0:
            j = k = i + len("point=")
            if i == 0 or not (text[i - 1].isalnum() or text[i - 1] == "_"):
                while k < len(text) and text[k] in POINT_CHARS:
                    k += 1
            if k > j:
                targets.add(text[j:k])
            i = text.find("point=", max(k, i + 1))
    return targets


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()

    themes, errors, warnings = {}, [], []
    for d in DIRS:
        for p in sorted(glob.glob(os.path.join(d, "*.odmenu"))):
            try:
                doc = read_theme(p)
            except Exception as e:  # noqa: BLE001 -- any unreadable theme is one error
                errors.append(f"{os.path.relpath(p, ROOT)}: {e}")
                continue
            name = doc.get("name")
            if not name:
                errors.append(f"{os.path.relpath(p, ROOT)}: no name")
                continue
            themes[name.lower()] = doc

    def resolved(name, seen=()):
        doc = themes.get(name.lower())
        if doc is None:
            raise ValueError(f'no installed theme called "{name}"')
        if name.lower() in seen:
            raise ValueError(f'its bases go round in a circle at "{name}"')
        base = doc.get("base") or ""
        return merge(resolved(base, seen + (name.lower(),)), doc) if base else doc

    if "classic" not in themes:
        errors.append("data/menus/Classic.odmenu is missing: every theme builds on it")
    classic_ids = ids_of(themes.get("classic", {}))
    targets = tutorial_targets()
    themed_targets = {t for t in targets if t in classic_ids}

    for key, doc in sorted(themes.items()):
        try:
            full = resolved(doc["name"])
        except ValueError as e:
            errors.append(f'theme "{doc["name"]}": {e}')
            continue
        ids = ids_of(full)
        for t in sorted(themed_targets):
            if t not in ids:
                warnings.append(f'theme "{doc["name"]}" removes "{t}", which the tutorial points at')
            elif ids[t]:
                warnings.append(f'theme "{doc["name"]}" hides "{t}", which the tutorial points at')

    for w in warnings:
        print(f"WARN  {w}")
    for e in errors:
        print(f"FAIL  {e}")
    print(f"{'ok' if not errors else 'FAILED'}    {len(themes)} theme(s); {len(targets)} tutorial target(s), "
          f"{len(themed_targets)} of them drawn by a theme; {len(warnings)} warning(s)")
    return 1 if errors and args.check else 0


if __name__ == "__main__":
    sys.exit(main())
