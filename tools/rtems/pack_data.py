#!/usr/bin/env python3
"""Pack the game's data for an RTEMS image: a ustar archive of data/, without
what a server never opens (audio, the app icon) and without a developer's own
saves and training scratch.

    tools/rtems/pack_data.py <data dir> <out.tar>

ustar, not GNU or pax: RTEMS's tar loader reads ustar headers and nothing else.
Names over 100 characters go in ustar's 155-character prefix field."""
import os
import sys
import tarfile

SKIP_DIRS = {"audio", "Icon", "saves"}
SKIP_SUFFIXES = (".odsv.tmp", ".DS_Store")
SKIP_NAMES = {"model.local.bin"}


def keep(rel):
    parts = rel.split(os.sep)
    if parts[0] in SKIP_DIRS:
        return False
    name = parts[-1]
    if name in SKIP_NAMES or name.endswith(SKIP_SUFFIXES):
        return False
    # Worker models from a training run: model.w<N>.bin.
    if name.startswith("model.w") and name.endswith(".bin"):
        return False
    return True


def main():
    data, out = sys.argv[1], sys.argv[2]
    count = 0
    with tarfile.open(out, "w", format=tarfile.USTAR_FORMAT) as t:
        for root, dirs, files in os.walk(data):
            dirs.sort()
            for f in sorted(files):
                full = os.path.join(root, f)
                rel = os.path.relpath(full, data)
                if not keep(rel):
                    continue
                info = t.gettarinfo(full, "data/" + rel.replace(os.sep, "/"))
                info.uid = info.gid = 0
                info.uname = info.gname = ""
                info.mtime = 0
                with open(full, "rb") as fh:
                    t.addfile(info, fh)
                count += 1
    print(f"pack_data: {count} files -> {out} ({os.path.getsize(out) // (1024 * 1024)} MiB)")


if __name__ == "__main__":
    main()
