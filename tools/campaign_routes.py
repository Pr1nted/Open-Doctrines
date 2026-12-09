#!/usr/bin/env python3
"""Walk every choice of a campaign and report what no route reaches.

A campaign is a tree of questions, and walking it by hand -- one
OD_DIALOG_PICK sequence at a time -- stops scaling at about a dozen of them.
Every route through thirty two-way questions is a billion runs. This walks
far fewer: enough that EVERY OPTION OF EVERY QUESTION is taken at least once,
the way branch coverage asks that every branch of a program runs, not every
path through it.

    python3 tools/campaign_routes.py paraguay1864
    python3 tools/campaign_routes.py ukraine2021 --turns 110 --max-runs 80
    python3 tools/campaign_routes.py carthage149bc --route hostages=refuse

How. The first run takes the first option everywhere. Every question it was
asked, and every option it did not take, becomes a new route: the same
answers up to that question, the other option there, the first option after
it. Each new run is read the same way, until every option has been taken or
--max-runs is spent. A question is named by its dialogue and its place in it
("macedon#0"), not by when it is asked, so a question asked in month 4 on one
route and month 9 on another is still one question.

It needs the game built with the OD_SCRIPT_COVER logging ([ASK], [SHOW],
[COVER]) and runs every game through tools/odlock.py, so --jobs above the
lock's slots only queues.

What it reports:
  * every route: the answers, the ending, the month, the meters
  * options never taken    -- the walk ran out of runs, or the question is
                              only asked on a route it could not reach
  * dialogues never shown  -- written, packaged, and unreachable
  * labels never passed    -- script that never runs
  * endings never reached  -- a win or lose nobody can get
  * routes with no ending  -- the campaign ran out of turns first
  * a run that did not follow its answers -- the walk assumes the same
    answers give the same questions; if they do not, it says so

The JSON beside the report (--json) is the same, for a test to read.
OD_ROUTES_KEEP=1 keeps each run's sandbox and full log, to read afterwards.
"""

import argparse
import concurrent.futures as cf
import json
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GAME_MAC = os.path.join(ROOT, "cmake-build-debug", "OpenDoctrines.app", "Contents", "MacOS", "OpenDoctrines")
GAME_OTHER = os.path.join(ROOT, "cmake-build-debug", "OpenDoctrines")

# ── reading tagged log lines ────────────────────────────────────────
# A line is described as a sequence of parts: a str is literal text, a
# tuple of str is "one of these" (captured), and a field reader below takes
# the longest run of its characters (captured, except SPACE). fields()
# returns [whole match, captured...] -- so m[1] is the first field -- or None.

def _run(ok, least=1):
    def read(s, j):
        k = j
        while k < len(s) and ok(s[k]):
            k += 1
        return k if k - j >= least else -1
    return read


INT = _run(str.isdecimal)                                   # 12
NUM = _run(lambda c: c in "0123456789.")                    # 1.25
WORD = _run(lambda c: c.isalnum() or c == "_")              # consumer
TOKEN = _run(lambda c: not c.isspace())                     # any non-space run
TOKEN0 = _run(lambda c: not c.isspace(), 0)                 # ... possibly empty
SPACE = _run(str.isspace)                                   # not captured


def SIGNED(s, j):                                           # -3, 12
    if s.startswith("-", j) and s[j + 1:j + 2].isdecimal():
        j += 1
    return INT(s, j)


def fields(line, parts, j=0):
    """Match parts at line[j:]; [whole, captured...] or None."""
    start, got = j, [None]
    for part in parts:
        if isinstance(part, str):
            if not line.startswith(part, j):
                return None
            j += len(part)
        elif isinstance(part, tuple):
            for alt in part:
                if line.startswith(alt, j):
                    got.append(alt)
                    j += len(alt)
                    break
            else:
                return None
        else:
            k = part(line, j)
            if k < 0:
                return None
            if part is not SPACE:
                got.append(line[j:k])
            j = k
    got[0] = line[start:j]
    return got


def find_fields(text, parts):
    """fields() at the first place in text it matches; parts[0] must be str."""
    i = text.find(parts[0])
    while i >= 0:
        m = fields(text, parts, i)
        if m:
            return m
        i = text.find(parts[0], i + 1)
    return None


ASK = ("[ASK] n=", INT, " turn=", SIGNED, " dialog=", TOKEN, " options=", TOKEN0, " chose=", TOKEN)
SHOW = ("[SHOW] dialog=", TOKEN, " turn=", SIGNED)
COVER = ("[COVER] ", TOKEN, " ", TOKEN, " ", SIGNED)
ENDED = ("[ENDING] ", ("win", "lose"), " turn=", SIGNED)
TAGS = ("[ENDING]", "[ASK]", "[SHOW]", "[COVER]")


def end_text(line):
    """What follows "[SCRIPT] campaign WON: " (or LOST), to the end of the
    line, or None."""
    head = "[SCRIPT] campaign "
    i = line.find(head)
    while i >= 0:
        j = i + len(head)
        for verdict in ("WON: ", "LOST: "):
            if line.startswith(verdict, j):
                k = j + len(verdict)
                nl = line.find("\n", k)
                if nl < 0 or nl == len(line) - 1:
                    return line[k:len(line) if nl < 0 else nl]
        i = line.find(head, i + 1)
    return None


def ending_line(line):
    """(win|lose, text) from a script's `win "text"` line, or None."""
    j = SPACE(line, 0)
    m = fields(line, (("win", "lose"), SPACE, '"'), 0 if j < 0 else j)
    if not m:
        return None
    start = (0 if j < 0 else j) + len(m[0])
    nl = line.find("\n", start)
    q = line.rfind('"', start, len(line) if nl < 0 else nl)
    while q >= 0:
        if not line[q + 1:].strip():
            return m[1], line[start:q]
        q = line.rfind('"', start, q)
    return None


def label_line(line):
    """The name in a script's `label NAME` line, or None."""
    j = SPACE(line, 0)
    m = fields(line, ("label", SPACE, TOKEN), 0 if j < 0 else j)
    return m[1] if m else None


def tagged_pieces(line):
    """Each [ENDING]/[ASK]/[SHOW]/[COVER] in line with the text after it up
    to the next "["."""
    pieces = []
    i = line.find("[")
    while i >= 0:
        tag = next((t for t in TAGS if line.startswith(t, i)), None)
        if tag is None:
            i = line.find("[", i + 1)
            continue
        end = line.find("[", i + len(tag))
        if end < 0:
            end = len(line)
        pieces.append(line[i:end])
        i = line.find("[", end) if end < len(line) else -1
    return pieces


def game_binary(explicit):
    for p in (explicit, GAME_MAC, GAME_OTHER):
        if p and os.path.exists(p):
            return p
    sys.exit("campaign_routes: no game binary; build it, or pass --binary")


def read_map(odmap):
    """The dialogues, labels and endings the archive carries."""
    z = zipfile.ZipFile(odmap)
    dialogs, labels, endings = set(), set(), []
    for n in z.namelist():
        if n.startswith("dialog/en/") and n.endswith(".oddlg"):
            dialogs.add(os.path.basename(n)[:-6])
        if n.startswith("scripts/") and not n.endswith("/"):
            script = os.path.basename(n).rsplit(".", 1)[0]
            for line in z.read(n).decode("utf-8", "replace").splitlines():
                m = label_line(line)
                if m:
                    labels.add((script, m))
                m = ending_line(line)
                if m:
                    endings.append(m)
    return dialogs, labels, endings


def sandbox(odmap, where):
    """A data dir whose saves are its own: links to everything else."""
    data = os.path.join(where, "data")
    os.makedirs(os.path.join(data, "saves"))
    os.makedirs(os.path.join(data, "STDmaps"))
    for name in os.listdir(os.path.join(ROOT, "data")):
        if name in ("saves", "STDmaps"):
            continue
        if name == "config.json":
            # In English whatever the player plays in: the endings are
            # matched against the script's own words.
            with open(os.path.join(ROOT, "data", name)) as fh:
                cfg = json.load(fh)
            cfg["language"] = "en"
            with open(os.path.join(data, name), "w") as fh:
                json.dump(cfg, fh)
            continue
        os.symlink(os.path.join(ROOT, "data", name), os.path.join(data, name))
    dst = os.path.join(data, "STDmaps", os.path.basename(odmap))
    shutil.copy(odmap, dst)
    return data, dst


def run(binary, odmap, turns, picks, workroot, index):
    where = os.path.join(workroot, f"run{index:03d}")
    data, mapcopy = sandbox(odmap, where)
    env = dict(os.environ, OD_DIALOG_PICK=",".join(picks), OD_SCRIPT_COVER="1",
               OD_DATA_DIR=data + "/")
    cmd = [sys.executable, os.path.join(ROOT, "tools", "odlock.py"), "--",
           binary, "--simulate", mapcopy, str(turns), "Sim"]
    p = subprocess.run(cmd, cwd=where, env=env, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, text=True, errors="replace")
    log = p.stdout
    asks, shown, covered, errors = [], [], set(), []
    seen_in = {}
    ended = None
    endtext = None
    printed = []          # the script's own `print`s: its account of the run
    for line in log.splitlines():
        # stdout and stderr share the pipe, unbuffered against each other: a
        # [TAG] line can land in the middle of a printf's. Take the tagged
        # lines out wherever they are, then read what is left.
        for tagged in tagged_pieces(line):
            m = find_fields(tagged, ENDED)
            if m:
                ended = (m[1], int(m[2]))
            if tagged.startswith("[ENDING]"):
                line = line.replace(tagged, "")
        m = find_fields(line, ASK)
        if m:
            d = m[3]
            k = seen_in.get(d, 0)
            seen_in[d] = k + 1
            asks.append({"q": f"{d}#{k}", "turn": int(m[2]),
                         "options": [o for o in m[4].split("|") if o],
                         "chose": m[5]})
            continue
        m = find_fields(line, SHOW)
        if m:
            shown.append(m[1])
            # A dialogue shown again restarts its question count: "#0" is
            # its first question each time it is shown.
            seen_in[m[1]] = 0
            continue
        m = end_text(line)
        if m is not None:
            endtext = m.strip()
            continue
        m = find_fields(line, COVER)
        if m:
            covered.add((m[1], m[2]))
            continue
        if "[SCRIPT]" in line and "rror" in line:
            errors.append(line.strip())
        elif "[SCRIPT]" in line and "Resuming" not in line:
            printed.append(line.strip())
    outcome = {"result": None, "text": None, "turns": None, "meters": {}}
    save = os.path.join(data, "saves", "Sim.odsv")
    try:
        z = zipfile.ZipFile(save)
        st = json.loads(z.read("state.json"))
        c = st.get("campaign", {})
        outcome["result"] = {1: "win", -1: "lose"}.get(c.get("outcome"))
        outcome["text"] = c.get("outcomeText") or None
        outcome["meters"] = {m["key"]: round(m["value"], 1) for m in c.get("meters", [])}
    except Exception as e:                       # no save: the run died
        errors.append(f"no save ({e}); exit {p.returncode}; last line: "
                      + (log.strip().splitlines() or ["(none)"])[-1])
    if ended:
        outcome["result"], outcome["turns"] = ended
    if endtext:
        outcome["text"] = endtext
    if os.environ.get("OD_ROUTES_KEEP"):
        with open(os.path.join(where, "sim.log"), "w") as fh:
            fh.write(log)
        print(f"  kept {where}", file=sys.stderr)
    else:
        shutil.rmtree(where, ignore_errors=True)
    return {"picks": picks, "asks": asks, "shown": shown, "covered": sorted(covered),
            "outcome": outcome, "errors": errors[:5], "exit": p.returncode,
            "log": printed[-400:]}


def parse_route(spec):
    """'hostages=refuse,arms' -> answers in order; the q= part is a reminder."""
    return [part.split("=", 1)[-1] for part in spec.split(",") if part]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("campaign", help="campaign id, e.g. paraguay1864")
    ap.add_argument("--turns", type=int, default=72)
    ap.add_argument("--max-runs", type=int, default=60)
    ap.add_argument("--jobs", type=int, default=2)
    ap.add_argument("--route", help="run just this answer sequence (a,b,c)")
    ap.add_argument("--binary")
    ap.add_argument("--json", help="write the full result here")
    a = ap.parse_args()

    odmap = os.path.join(ROOT, "data", "STDmaps", f"campaign_{a.campaign}.odmap")
    if not os.path.exists(odmap):
        sys.exit(f"campaign_routes: no {odmap}; run tools/generate_scenario.py {a.campaign}")
    binary = game_binary(a.binary)
    dialogs, labels, endings = read_map(odmap)
    workroot = tempfile.mkdtemp(prefix=f"routes_{a.campaign}_")

    runs, queued, options_seen, taken = [], set(), {}, set()
    pending = [parse_route(a.route)] if a.route else [[]]
    queued.add(tuple(pending[0]))
    index = 0
    with cf.ThreadPoolExecutor(max_workers=a.jobs) as pool:
        live = {}
        while pending or live:
            while pending and len(live) < a.jobs and index < a.max_runs:
                picks = pending.pop(0)
                live[pool.submit(run, binary, odmap, a.turns, picks, workroot, index)] = picks
                index += 1
            if not live:
                break
            done, _ = cf.wait(live, return_when=cf.FIRST_COMPLETED)
            for f in done:
                live.pop(f)
                r = f.result()
                runs.append(r)
                o = r["outcome"]
                print(f"  run {len(runs):3d}: {','.join(a_['chose'] for a_ in r['asks']) or '(no questions)'}"
                      f"  -> {o['result'] or 'NO ENDING'} @ {o['turns']}", file=sys.stderr, flush=True)
                # Did the run follow the answers it was given? A route can
                # end before its last answer is needed (a loss), which is fine;
                # a different answer where one was given is not.
                r["diverged"] = any(i < len(r["picks"]) and q["chose"] != r["picks"][i]
                                    for i, q in enumerate(r["asks"]))
                for i, q in enumerate(r["asks"]):
                    options_seen.setdefault(q["q"], set()).update(q["options"])
                    taken.add((q["q"], q["chose"]))
                if a.route:
                    continue
                for i, q in enumerate(r["asks"]):
                    prefix = [x["chose"] for x in r["asks"][:i]]
                    for opt in q["options"]:
                        if (q["q"], opt) in taken:
                            continue
                        route = tuple(prefix + [opt])
                        if route in queued:
                            continue
                        # One route per untaken option: the first found is
                        # the shortest way to it. Claimed now, so the next
                        # run does not queue it again; the report counts
                        # only what really ran.
                        queued.add(route)
                        taken.add((q["q"], opt))
                        pending.append(list(route))
    # `taken` was claimed optimistically; recompute from what really ran.
    really = set()
    shown, covered = set(), set()
    for r in runs:
        for q in r["asks"]:
            really.add((q["q"], q["chose"]))
        shown.update(r["shown"])
        covered.update(tuple(c) for c in r["covered"])
    untaken = sorted((q, o) for q, opts in options_seen.items() for o in opts if (q, o) not in really)
    texts = [r["outcome"]["text"] or "" for r in runs]
    unreached_endings = [(k, t) for k, t in endings
                         if not any(t.split("{")[0][:25] in x for x in texts)]
    report = {
        "campaign": a.campaign, "turns": a.turns, "runs": runs,
        "options_untaken": untaken,
        "dialogs_unshown": sorted(dialogs - shown),
        "labels_unpassed": sorted(f"{s}:{l}" for s, l in labels - covered),
        "endings_unreached": unreached_endings,
        "no_ending": [r["picks"] for r in runs if not r["outcome"]["result"]],
        "diverged": [r["picks"] for r in runs if r.get("diverged")],
        "out_of_runs": bool(pending),
    }
    if not os.environ.get("OD_ROUTES_KEEP"):
        shutil.rmtree(workroot, ignore_errors=True)
    if a.json:
        with open(a.json, "w") as fh:
            json.dump(report, fh, indent=1)

    # ── The report ──
    print(f"# {a.campaign}: {len(runs)} routes, {a.turns} turns each\n")
    print("| answers | ending | month | meters |")
    print("|---|---|---|---|")
    for r in sorted(runs, key=lambda r: (r["outcome"]["result"] or "zz", r["outcome"]["turns"] or 0)):
        o = r["outcome"]
        ans = " ".join(f"{q['q'].split('#')[0]}={q['chose']}" for q in r["asks"]
                       if len(q["options"]) > 1)
        met = " ".join(f"{k} {v:g}" for k, v in o["meters"].items())
        print(f"| {ans or '-'} | {o['result'] or '**none**'} | {o['turns']} | {met} |")
    wins = sum(1 for r in runs if r["outcome"]["result"] == "win")
    print(f"\n{wins} win, {sum(1 for r in runs if r['outcome']['result'] == 'lose')} lose, "
          f"{len(report['no_ending'])} no ending.\n")

    def section(title, items, fmt=str):
        print(f"## {title}: {len(items)}")
        for it in items:
            print(f"- {fmt(it)}")
        print()
    section("Options never taken", untaken, lambda x: f"{x[0]} -> {x[1]}")
    section("Dialogues never shown", report["dialogs_unshown"])
    section("Labels never passed", report["labels_unpassed"])
    section("Endings never reached", unreached_endings, lambda x: f"{x[0]}: {x[1][:90]}")
    section("Runs that did not follow their answers", report["diverged"], lambda x: ",".join(x))
    errs = [(r["picks"], e) for r in runs for e in r["errors"]]
    section("Script errors", errs, lambda x: f"{','.join(x[0])}: {x[1][:160]}")
    if report["out_of_runs"]:
        print(f"**Stopped at --max-runs {a.max_runs}** with routes still queued; raise it to finish.")
    return 1 if (untaken or report["no_ending"] or errs or report["diverged"]) else 0


if __name__ == "__main__":
    sys.exit(main())
