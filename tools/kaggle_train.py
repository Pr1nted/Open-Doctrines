#!/usr/bin/env python3
"""Train the AI on Kaggle instead of on this machine, in rounds.

    python3 tools/kaggle_train.py bundle                  # upload the working tree
    python3 tools/kaggle_train.py launch 1 --sessions 4   # round 1: from random weights
    python3 tools/kaggle_train.py status 1
    python3 tools/kaggle_train.py fetch 1                 # download, merge, upload the parent
    python3 tools/kaggle_train.py launch 2 --sessions 4   # round 2: from round 1's merge

A ROUND is N Kaggle CPU sessions (4 cores each) run side by side, each a
tools/train_parallel.py pool of 2 workers training for about 11.5 hours with
the air brain on (OD_AI_AIR=1). Every session of a round starts from the same
parent -- random weights in round 1, the previous round's merge after that --
so their results can be folded into one with --merge-ai, the same merge the
local pool uses between its workers.

THE TREE IS UPLOADED AS IT IS ON DISK, uncommitted changes included: rules
changed this session are the rules the model is trained against. Tracked files
only, minus what a training run never reads (art, docs, music, the existing AI
models). Both datasets are private.

Nothing here touches data/ai/model.bin. A round's merge lands in
build/kaggle/r<N>/model.bin; whether it ships is decided by the bench.
"""
import argparse, json, os, shutil, subprocess, sys, tarfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WORK = os.path.join(ROOT, "build", "kaggle")
SRC_SLUG = "od-train-src"
PARENT_SLUG = "od-train-parent"

# Not read by a training run, and together most of the tree's size.
SKIP_PREFIXES = ("art/", "docs/", "web/", "store/", "press/")


def user():
    out = subprocess.run(["kaggle", "config", "view"], capture_output=True, text=True).stdout
    for line in out.splitlines():
        key, _, val = line.strip().lstrip("- ").partition(":")
        if key.strip() == "username":
            return val.strip()
    sys.exit("kaggle: not signed in (kaggle config view shows no username)")


def kaggle(*args, check=True):
    print("$ kaggle " + " ".join(args), flush=True)
    r = subprocess.run(["kaggle", *args], text=True, capture_output=True)
    print((r.stdout + r.stderr).strip(), flush=True)
    if check and r.returncode != 0:
        sys.exit("kaggle " + args[0] + " failed")
    return r


def dataset_upload(slug, folder, title, message):
    """Create the private dataset, or add a version if it already exists."""
    meta = {"title": title, "id": user() + "/" + slug, "licenses": [{"name": "other"}]}
    with open(os.path.join(folder, "dataset-metadata.json"), "w") as f:
        json.dump(meta, f)
    exists = kaggle("datasets", "status", meta["id"], check=False).returncode == 0
    if exists:
        kaggle("datasets", "version", "-p", folder, "-m", message, "-r", "skip")
    else:
        kaggle("datasets", "create", "-p", folder, "-r", "skip")


def cmd_bundle(_):
    # --others --exclude-standard: new files not yet committed are part of the
    # rules too (a new .cpp in CMakeLists would otherwise fail the remote build).
    files = subprocess.run(["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard"],
                           cwd=ROOT, capture_output=True,
                           check=True).stdout.decode().split("\0")
    keep = [f for f in files if f and not f.startswith(SKIP_PREFIXES) and
            os.path.isfile(os.path.join(ROOT, f))]
    out = os.path.join(WORK, "src")
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    path = os.path.join(out, "od-src.bundle")
    with tarfile.open(path, "w:gz") as tar:
        for f in keep:
            tar.add(os.path.join(ROOT, f), arcname=f)
    head = subprocess.run(["git", "rev-parse", "--short", "HEAD"], cwd=ROOT,
                          capture_output=True, text=True).stdout.strip()
    dirty = subprocess.run(["git", "status", "--porcelain", "--untracked-files=no"], cwd=ROOT,
                           capture_output=True, text=True).stdout.strip()
    note = "tree at %s%s" % (head, " + uncommitted changes" if dirty else "")
    with open(os.path.join(out, "SOURCE.txt"), "w") as f:
        f.write(note + "\n")
    print("%d files, %.1f MB, %s" % (len(keep), os.path.getsize(path) / 1e6, note))
    dataset_upload(SRC_SLUG, out, "OpenDoctrines training source", note)


def kernel_slug(rnd, s):
    return "od-train-r%d-s%d" % (rnd, s)


def cmd_launch(a):
    me = user()
    template = open(os.path.join(ROOT, "tools", "kaggle", "train_kernel.py")).read()
    parent = "" if (a.round <= 1 or a.fresh) else me + "/" + PARENT_SLUG
    for s in range(1, a.sessions + 1):
        slug = kernel_slug(a.round, s)
        d = os.path.join(WORK, "r%d" % a.round, "kernel-s%d" % s)
        os.makedirs(d, exist_ok=True)
        seed = a.round * 1000 + s * 17
        text = (template.replace("__SEED__", str(seed)).replace("__HOURS__", str(a.hours))
                .replace("__WORKERS__", str(a.workers)).replace("__SRC__", me + "/" + SRC_SLUG)
                .replace("__PARENT__", parent))
        with open(os.path.join(d, "train.py"), "w") as f:
            f.write(text)
        meta = {
            "id": me + "/" + slug, "title": slug, "code_file": "train.py",
            "language": "python", "kernel_type": "script", "is_private": True,
            "enable_gpu": False, "enable_tpu": False, "enable_internet": True,
            "dataset_sources": [me + "/" + SRC_SLUG] + ([parent] if parent else []),
            "competition_sources": [], "kernel_sources": [],
        }
        with open(os.path.join(d, "kernel-metadata.json"), "w") as f:
            json.dump(meta, f, indent=1)
        kaggle("kernels", "push", "-p", d)
        print("round %d session %d: seed %d, %s" % (a.round, s, seed,
              "from " + parent if parent else "from random weights"))


def sessions_of(rnd):
    d = os.path.join(WORK, "r%d" % rnd)
    return sorted(int(n[len("kernel-s"):]) for n in os.listdir(d) if n.startswith("kernel-s"))


def cmd_status(a):
    me = user()
    for s in sessions_of(a.round):
        kaggle("kernels", "status", me + "/" + kernel_slug(a.round, s), check=False)


def cmd_fetch(a):
    me = user()
    rdir = os.path.join(WORK, "r%d" % a.round)
    inputs = []
    for s in sessions_of(a.round):
        d = os.path.join(rdir, "out-s%d" % s)
        shutil.rmtree(d, ignore_errors=True)
        os.makedirs(d)
        kaggle("kernels", "output", me + "/" + kernel_slug(a.round, s), "-p", d, check=False)
        code = open(os.path.join(d, "exit-code.txt")).read().strip() \
            if os.path.exists(os.path.join(d, "exit-code.txt")) else "missing"
        model = os.path.join(d, "model.bin")
        print("session %d: exit %s, model %s" % (s, code, "yes" if os.path.exists(model) else "NO"))
        if code == "0" and os.path.exists(model) and (not a.only or a.only == s):
            inputs.append(model)
    if not inputs:
        sys.exit("no session of round %d produced a model" % a.round)
    server = a.binary or os.path.join(ROOT, "build", "OpenDoctrinesServer")
    merged = os.path.join(rdir, "model.bin")
    env = dict(os.environ, OD_AI_AIR="1")
    if len(inputs) == 1:
        shutil.copy(inputs[0], merged)
        if os.path.exists(inputs[0] + ".air"):
            shutil.copy(inputs[0] + ".air", merged + ".air")
    else:
        subprocess.run([server, "--merge-ai", merged, *inputs], env=env, check=True)
    print("merged %d session(s) into %s" % (len(inputs), os.path.relpath(merged, ROOT)))
    up = os.path.join(rdir, "parent")
    shutil.rmtree(up, ignore_errors=True)
    os.makedirs(up)
    for name in ("model.bin", "model.bin.air"):
        if os.path.exists(os.path.join(rdir, name)):
            shutil.copy(os.path.join(rdir, name), up)
    dataset_upload(PARENT_SLUG, up, "OpenDoctrines training parent",
                   "round %d merge of %d sessions" % (a.round, len(inputs)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("bundle")
    p = sub.add_parser("launch")
    p.add_argument("round", type=int)
    p.add_argument("--sessions", type=int, default=4)
    p.add_argument("--hours", type=float, default=11.5)
    p.add_argument("--workers", type=int, default=2)
    p.add_argument("--fresh", action="store_true", help="random weights even after round 1")
    for name in ("status", "fetch"):
        p = sub.add_parser(name)
        p.add_argument("round", type=int)
        if name == "fetch":
            p.add_argument("--binary", default=None, help="OpenDoctrinesServer to merge with")
            p.add_argument("--only", type=int, default=0,
                           help="take this one session's model as the parent instead of merging")
    a = ap.parse_args()
    {"bundle": cmd_bundle, "launch": cmd_launch, "status": cmd_status, "fetch": cmd_fetch}[a.cmd](a)


if __name__ == "__main__":
    main()
