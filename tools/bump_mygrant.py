#!/usr/bin/env python3
"""Moves the Mygrant pin in CMakeLists.txt to the newest tag of Pr1nted/mygrant.

Dependabot has no ecosystem for a CMake FetchContent tag, so
.github/workflows/bump-mygrant.yml runs this. It prints the new tag when it
changed the file and nothing when the pin was already current or absent. No regex: the
tag line is found with str.find.
"""
import subprocess
import sys

REPO = "https://github.com/Pr1nted/mygrant.git"
KEY = 'set(OD_MYGRANT_REF "'


def version_key(tag):
    parts = []
    for piece in tag.lstrip("v").split("."):
        digits = ""
        for ch in piece:
            if not ch.isdigit():
                break
            digits += ch
        parts.append(int(digits) if digits else 0)
    return parts


def newest_tag():
    out = subprocess.run(["git", "ls-remote", "--tags", "--refs", REPO],
                         capture_output=True, text=True, check=True).stdout
    tags = []
    for line in out.splitlines():
        ref = line.split("\t", 1)[-1]
        name = ref.removeprefix("refs/tags/")
        if name.startswith("v") and name[1:2].isdigit() and "-" not in name:
            tags.append(name)
    return max(tags, key=version_key) if tags else None


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else "CMakeLists.txt"
    text = open(path, encoding="utf-8").read()
    i = text.find(KEY)
    if i < 0:
        return  # Mygrant is not wired into this tree yet: nothing to move
    start = i + len(KEY)
    end = text.find('"', start)
    current = text[start:end]
    latest = newest_tag()
    if latest and version_key(latest) > version_key(current):
        open(path, "w", encoding="utf-8").write(text[:start] + latest + text[end:])
        print(latest)


main()
