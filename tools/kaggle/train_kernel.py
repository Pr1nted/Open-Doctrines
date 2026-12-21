# Kaggle script kernel: build the headless server and run one AI training session.
#
# tools/kaggle_train.py fills in the __PLACEHOLDERS__ and pushes this file. The
# kernel reads two datasets: the source bundle (od-src.bundle) and, after the
# first round, the parent model to continue from (model.bin, model.bin.air).
# Without a parent the model starts from random weights.
#
# Everything the session leaves is in /kaggle/working, which Kaggle keeps as the
# kernel's output: the trained model, its air brain, the pool's log and
# exit-code.txt. The kernel exits 0 even when the build fails, so that output
# (and the log that says why) is kept; exit-code.txt carries the real result.
import glob, os, signal, subprocess, sys, time

SEED = int("__SEED__")
HOURS = float("__HOURS__")
WORKERS = int("__WORKERS__")
SRC = "__SRC__"          # dataset slug holding od-src.bundle
PARENT = "__PARENT__"    # dataset slug holding the parent model, "" for a fresh one

OUT = "/kaggle/working"
TREE = "/kaggle/tmp/od"
os.makedirs(OUT, exist_ok=True)
log = open(os.path.join(OUT, "session.log"), "a", buffering=1)


def say(msg):
    line = time.strftime("%H:%M:%S ") + msg
    print(line, flush=True)
    log.write(line + "\n")


def run(cmd, **kw):
    say("$ " + cmd)
    return subprocess.run(cmd, shell=True, stdout=log, stderr=subprocess.STDOUT, **kw).returncode


def find(slug, name):
    if not slug:
        return ""
    for path in sorted(glob.glob("/kaggle/input/**/" + name, recursive=True)):
        if slug.split("/")[-1] in path:
            return path
    return ""


def finish(rc):
    with open(os.path.join(OUT, "exit-code.txt"), "w") as f:
        f.write(str(rc) + "\n")
    say("exit " + str(rc))
    sys.exit(0)


start = time.time()
run("nproc; free -g; df -h /kaggle/working /kaggle/tmp | tail -2")

bundle = find(SRC, "od-src.bundle")
if not bundle:
    say("no od-src.bundle in the inputs")
    finish(2)
os.makedirs(TREE, exist_ok=True)
if run("tar xzf '%s' -C %s" % (bundle, TREE)) != 0:
    finish(3)

# raylib's CMake looks for X11 and ALSA at configure time even though the
# server target links none of it.
run("apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq "
    "libasound2-dev libx11-dev libxrandr-dev libxi-dev libgl1-mesa-dev libglu1-mesa-dev "
    "libxcursor-dev libxinerama-dev libxkbcommon-dev ninja-build")
if run("cmake -S %s -B %s/build -G Ninja -DCMAKE_BUILD_TYPE=Release "
       "-DOD_ENABLE_MODS=OFF -DOD_ENABLE_NET=OFF -DOD_ENABLE_GDTL=OFF" % (TREE, TREE)) != 0:
    finish(4)
if run("cmake --build %s/build --target OpenDoctrinesServer -j%d" % (TREE, os.cpu_count() or 4)) != 0:
    finish(5)

ai = os.path.join(TREE, "data", "ai")
os.makedirs(ai, exist_ok=True)
for stale in glob.glob(os.path.join(ai, "model*")):
    if os.path.isfile(stale):          # data/ai/models/ is a directory
        os.remove(stale)
parent = find(PARENT, "model.bin")
if PARENT and not parent:
    say("parent dataset given but it holds no model.bin")
    finish(6)
if parent:
    run("cp '%s' %s/model.bin" % (parent, ai))
    if os.path.exists(parent + ".air"):
        run("cp '%s.air' %s/model.bin.air" % (parent, ai))
    say("continuing from " + parent)
else:
    say("fresh model: random weights")

# Leave time for the pool to merge and for Kaggle to collect the output.
budget = HOURS * 3600 - (time.time() - start) - 15 * 60
say("training for %.2f h, %d workers, seed %d" % (budget / 3600, WORKERS, SEED))
# OD_MAX_GAMES: odlock.py gates every game process and defaults to 2, a limit
# sized for a desktop. Left at 2, workers 2 and 3 of a 4-worker pool waited for
# a slot all session and trained nothing. One more than the workers leaves room
# for the pool's periodic bench; at ~3 GB a game that is ~15 GB of Kaggle's 31.
env = dict(os.environ, OD_AI_AIR="1", OD_MAX_GAMES=str(WORKERS + 1))
pool = subprocess.Popen(
    [sys.executable, "tools/train_parallel.py", "--workers", str(WORKERS),
     "--binary", os.path.join(TREE, "build", "OpenDoctrinesServer"), "--seed", str(SEED)],
    cwd=TREE, env=env, stdout=log, stderr=subprocess.STDOUT)
try:
    pool.wait(timeout=max(60, budget))
except subprocess.TimeoutExpired:
    say("time is up: asking the pool to stop and merge")
    pool.send_signal(signal.SIGINT)
    try:
        pool.wait(timeout=10 * 60)
    except subprocess.TimeoutExpired:
        say("the pool did not stop; killing it")
        pool.kill()
        pool.wait()

rc = 0
for name in ("model.bin", "model.bin.air"):
    src = os.path.join(ai, name)
    if os.path.exists(src):
        run("cp %s %s/" % (src, OUT))
    else:
        say("no " + name + " was written")
        rc = 7
finish(rc)
