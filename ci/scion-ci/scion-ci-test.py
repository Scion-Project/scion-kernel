#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""scion-ci-test.py : the runner's own test. Until 12 Dec 2026 scion-ci, which runs every other test, had none.

  1. workflow.py   check.yml's steps, the rule files, what one step gets (run / skip / left to the other runner; pass /
                   known / fail), and the Mesa cache key
  2. the repository's own check.yml and rule files: step names are unique (a pull request is judged against its baseline
     by step name) and every rule names a step (a renamed step silently stops being linux-only or known)
  3. verdict.py    a run's state and summary: main; a pull request against a baseline; superseded; no steps
  4. run_pages.py  the pages escape what comes from commits and logs
  5. the run loop itself (scion_ci.run_commit) on a throwaway repository with a five-step workflow, as the "full" runner,
     as the mini (leaves linux-only steps to the VPS) and as the VPS's linux-only runner; and the queue (scion_ci.plan)
     with a made-up list of open pull requests; with claims (a fake GitHub in memory): the claim, a take-over after
     sleep, PAUSE, a lost race, and which head a runner (or the standby mini) takes; nothing is posted anywhere
  6. claims.py     two runners of one context: a head's statuses -> final / claimed by whom / free; the laptop's guard
Needs python3 with PyYAML (as the runner does), git and bash. No network."""
import json
import os
import subprocess
import sys
import tempfile

H = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, H)
import run_pages
import verdict
import workflow

fails = 0


def check(what, ok, detail=""):
    global fails
    print(("ok    " if ok else "FAIL  ") + what + ("" if ok else "  " + str(detail)[:600]))
    fails += not ok


WF = """name: check
on: [push]
jobs:
  check:
    runs-on: ubuntu-latest
    steps:
      - uses: actions/checkout@v4
      - name: one
        run: echo one
      - run: |
          echo unnamed first line
          echo second
      - name: with env
        env:
          TOKEN: ${{ secrets.T }}
          PLAIN: x${{ github.sha }}y
          N: 3
        run: echo "$TOKEN"
  other:
    steps:
      - name: other job
        run: "true"
"""

# ---- 1. workflow.py ----
with tempfile.TemporaryDirectory() as t:
    p = os.path.join(t, "wf.yml")
    open(p, "w").write(WF)
    st = workflow.parse_steps(p)
    check("parse_steps: every run: step of every job, in order; a uses: step is not one",
          [s["name"] for s in st] == ["one", "echo unnamed first line", "with env", "other job"] and [s["job"] for s in st] == ["check"] * 3 + ["other"], st)
    check("parse_steps: a step without a name is called by its script's first line, and keeps the whole script",
          st[1]["run"] == "echo unnamed first line\necho second\n")
    check("parse_steps: expressions in env become empty (a step never sees a secret); other values are strings",
          st[2]["env"] == {"TOKEN": "", "PLAIN": "xy", "N": "3"}, st[2]["env"])
    r = os.path.join(t, "rules")
    open(r, "w").write("# comment :: not a rule\n\nalpha step :: because\n  beta::  two :: colons \nno separator\n :: empty\n")
    rules = workflow.read_rules(r)
    check("read_rules: `substring :: reason` lines; comments, blank lines and lines without :: are not rules",
          rules == [("alpha step", "because"), ("beta", "two :: colons"), ("", "empty")], rules)
    check("read_rules: a missing file has no rules", workflow.read_rules(os.path.join(t, "absent")) == [])
    check("known_reason: the first rule whose substring is in the name; an empty substring names nothing",
          workflow.known_reason("the alpha step here", rules) == "because" and workflow.known_reason("gamma", rules) is None)
    lo = [("needs linux", "why")]
    hs = [("no package", "skipped: missing x")]
    mini = workflow.skip_rules(hs, lo, True)
    check("skip_rules: the mini skips its host-skips and every linux-only step, the latter with the VPS as the reason",
          mini == hs + [("needs linux", workflow.LINUX_ONLY_REASON)] and workflow.skip_rules(hs, lo, False) == hs)
    A = workflow.step_action
    check("step_action, full runner: a plain step runs, a host-skip is skipped with its reason",
          A("plain", "full", lo, hs) == ("run", None) and A("has no package", "full", lo, hs) == ("skip", "skipped: missing x"))
    check("step_action, the mini: a linux-only step is skipped and says who runs it", A("it needs linux", "full", lo, mini) == ("skip", workflow.LINUX_ONLY_REASON))
    check("step_action, the linux-only runner: runs the linux-only steps, records nothing for the others",
          A("it needs linux", "linux-only", lo, hs) == ("run", None) and A("plain", "linux-only", lo, hs) == ("omit", None))
    check("step_action, the linux-only runner: a linux-only step it cannot run is still skipped with the reason",
          A("needs linux, no package", "linux-only", lo, hs) == ("skip", "skipped: missing x"))
    R = workflow.step_result
    check("step_result: exit 0 passes even when a rule names the step; non-zero is known with a reason, failed without",
          (R(0, None), R(0, "why"), R(1, "why"), R(1, None), R(-1, None)) == ("pass", "pass", "known", "fail", "fail"))
    w = os.path.join(t, "work")
    os.makedirs(os.path.join(w, "tools/ios27/metal")); os.makedirs(os.path.join(w, "tools/ios27/mesa-ios"))
    pin = os.path.join(w, "tools/ios27/metal/mk-panvk27.sh")
    check("mesa_key: no pin, no key", workflow.mesa_key(w) is None)
    open(pin, "w").write('MESA_SHA256=abc123\nPATCHES="p1\n p2"\n')
    open(os.path.join(w, "tools/ios27/mesa-ios/p1.patch"), "w").write("one")
    k0 = workflow.mesa_key(w)
    open(os.path.join(w, "tools/ios27/mesa-ios/p1.patch"), "w").write("two")
    k1 = workflow.mesa_key(w)
    open(pin, "w").write('MESA_SHA256=abc124\nPATCHES="p1\n p2"\n')
    k2 = workflow.mesa_key(w)
    open(pin, "w").write('MESA_SHA256=abc124\nPATCHES="p1\n p3"\n')
    k3 = workflow.mesa_key(w)
    check("mesa_key: 16 hex digits that change with a patch's bytes, with the pin and with the list of patches", len(k0) == 16 and len({k0, k1, k2, k3}) == 4, (k0, k1, k2, k3))

# ---- 2. the repository's own workflow and rules ----
ROOT = os.path.join(H, "..", "..")
steps = workflow.parse_steps(os.path.join(ROOT, ".github/workflows/check.yml"))
names = [s["name"] for s in steps]
check("check.yml: it has steps (%d)" % len(steps), len(steps) > 50)
check("check.yml: step names are unique (a baseline is compared by name)", len(set(names)) == len(names), sorted(n for n in set(names) if names.count(n) > 1))
for f in ("known-failures", "linux-only", "host-skips"):
    rules = workflow.read_rules(os.path.join(H, f))
    idle = [m for m, _ in rules if not any(m and m in n for n in names)]
    check("%s: every rule names a step of check.yml (%d rules)" % (f, len(rules)), not idle, idle)

# ---- 3. verdict.py ----
def rec(results, **more):
    r = {"steps": [{"n": i, "name": n, "result": res, "secs": 1, "known_reason": kr} for i, (n, res, kr) in enumerate(results, 1)], "secs": 125}
    r.update(more)
    return r


asked = []


def no_baseline(r):
    asked.append(r)        # main, a superseded run and an empty one are judged without one
    return None, None, None, None


m = rec([("a", "pass", None), ("b", "known", "why"), ("c", "skip", None)], ref="main")
verdict.judge(m, [("b", "why")], no_baseline, True)
check("main, nothing failed: success; counts and time in the summary; skips said to be the VPS's on the mini",
      m["state"] == "success" and m["summary"] == "1 passed, 1 known, 0 failed, 1 skipped (linux-only) (2m05s)", m["summary"])
m = rec([("a", "pass", None), ("b", "fail", None), ("c", "fail", None)], ref="main")
verdict.judge(m, [], no_baseline)
check("main, two failed: failure, the first failed step named, no baseline", m["state"] == "failure" and m["summary"].startswith("FAILED: b; 1 passed, 0 known, 2 failed") and "baseline" not in m, m["summary"])
m = rec([("a", "pass", None)], ref="main")
verdict.judge(m, [("a", "was failing")], no_baseline)
check("a known-failure rule whose step now passes is reported stale", m["stale_known"] == ["a"] and m["state"] == "success")
BASE = {"same": "fail", "mine": "pass", "known-there": "known", "skipped-there": "skip"}
pr = rec([("same", "fail", None), ("mine", "fail", None), ("new", "fail", None), ("known-there", "fail", None), ("skipped-there", "fail", None), ("ok", "pass", None)], pr=7, ref="b")
verdict.judge(pr, [], lambda r: ("abc", "run-1", "merge-base", BASE))
check("a pull request: failing where the baseline passes, or in a step the baseline has not, is its own; the rest is not blocking",
      pr["state"] == "failure" and pr["regressions"] == ["mine", "new"] and pr["preexisting"] == ["same", "known-there", "skipped-there"]
      and pr["baseline"] == {"sha": "abc", "run": "run-1", "how": "merge-base"} and pr["counts"]["fail"] == 2 and pr["counts"]["fail-on-main"] == 3
      and pr["summary"] == "FAILED: mine; 1 passed, 0 known, 2 failed, 3 also failing on main (2m05s)", (pr["summary"], pr["regressions"], pr["preexisting"]))
check("the steps that also fail on the baseline are marked fail-on-main", [s["result"] for s in pr["steps"]] == ["fail-on-main", "fail", "fail", "fail-on-main", "fail-on-main", "pass"])
pr = rec([("same", "fail", None), ("ok", "pass", None)], pr=7, ref="b")
verdict.judge(pr, [], lambda r: ("abc", "run-1", "merge-base", BASE))
check("a pull request whose only failure also fails on the baseline: success", pr["state"] == "success" and pr["summary"] == "1 passed, 0 known, 0 failed, 1 also failing on main (2m05s)", pr["summary"])
pr = rec([("same", "fail", None)], pr=None, ref="some-branch")
verdict.judge(pr, [], lambda r: (None, None, None, None))
check("a branch with no baseline at all: every failure is its own", pr["state"] == "failure" and pr["regressions"] == ["same"])
c = rec([("a", "fail", None)], pr=7, ref="b", cancelled=True)
verdict.judge(c, [], no_baseline)
check("a superseded run is an error, not a failure, and says so", c["state"] == "error" and c["summary"] == "superseded: PR head moved after 1 steps (2m05s)")
e = rec([], ref="main")
verdict.judge(e, [], no_baseline)
check("a commit with no steps is an error (it must not read as success)", e["state"] == "error" and e["summary"] == "no check.yml steps found")
check("main, a superseded run and a run without steps never ask for a baseline", not asked, len(asked))
check("fmt_dur", (verdict.fmt_dur(0), verdict.fmt_dur(59.9), verdict.fmt_dur(3725)) == ("0m00s", "0m59s", "62m05s"))

# ---- 4. run_pages.py ----
evil = "<script>alert(1)</script>"
r = rec([(evil, "fail", None)], pr=7, ref="b", id="run-x", sha="f" * 40, title=evil, started="now", state="failure", summary=evil, mesa_key=None)
r["steps"][0]["tail"] = evil
r["baseline"] = {"sha": "a", "run": "run-0", "how": evil}; r["regressions"] = [evil]; r["preexisting"] = []
page = run_pages.run_page(r, "Owner/repo")
check("run page: a title, step name, log tail, summary and baseline note from outside are escaped", "<script>" not in page and page.count("&lt;script&gt;") == 6, page.count("&lt;script&gt;"))
check("run page: links to the commit, the pull request and the step's log", "https://github.com/Owner/repo/commit/" + "f" * 40 in page and "/pull/7'" in page and "steps/01.txt" in page)
check("summary.txt: state, commit, a line per step", run_pages.run_summary(r).splitlines()[1] == "commit " + "f" * 40 and len(run_pages.run_summary(r).splitlines()) == 3)
idx = run_pages.index_page([("run-x", r)], 50)
check("list of runs: escaped, links to the run, says how many are kept", "<script>" not in idx and "runs/run-x/" in idx and "last 50 kept" in idx)

# ---- 5. the run loop on a throwaway repository ----
DRIVER = r'''
import json, os, sys
sys.path.insert(0, sys.argv[1])
import scion_ci as ci
os.makedirs(ci.STATE, exist_ok=True); os.makedirs(ci.CACHE, exist_ok=True); os.makedirs(os.path.join(ci.PUBLISH, "runs"), exist_ok=True)
ci._token = "tok-SECRET-123"
out = {}
for sha, ref in (a.split(":") for a in sys.argv[2:]):
    r = ci.run_commit(sha, ref=ref, post=False)
    out[ref] = r
    out[ref + ":logs"] = {s["n"]: open(os.path.join(ci.PUBLISH, "runs", r["id"], "steps", "%02d.txt" % s["n"])).read() for s in r["steps"]}
    out[ref + ":files"] = sorted(os.listdir(os.path.join(ci.PUBLISH, "runs", r["id"])))
json.dump(out, open(os.path.join(ci.HOME, "out.json"), "w"))
'''
STEPS_MAIN = [("passes", "echo hello"), ("fails on main too", "exit 3"), ("known to fail", "exit 1"), ("needs linux tools", "echo linux"),
              ("prints the token", 'echo "token tok-SECRET-123 and $SECRET_ENV. $STEP_ENV $SCION_CI"')]


# ---- 6. claims.py (two runners of one context) ----
import claims
NOW = 1_800_000_000.0


def st(state, desc, ago):
    import datetime as dt
    return {"state": state, "description": desc, "created_at": dt.datetime.fromtimestamp(NOW - ago, dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")}


mbk = lambda ago, w="main": st("pending", claims.claim_text(w, "macbook"), ago)
mni = lambda ago, w="main": st("pending", claims.claim_text(w, "mini"), ago)
check("classify: no statuses, or only 'queued': free", claims.classify([], NOW) == ("free", None)
      and claims.classify([st("pending", "queued, 2 ahead (scion-ci mini)", 10)], NOW) == ("free", None))
check("classify: a fresh claim names its runner", claims.classify([mbk(30), mbk(200)], NOW) == ("claimed", "macbook"))
check("classify: a 'queued' posted over a claim does not hide it", claims.classify([st("pending", "queued, 0 ahead (scion-ci mini)", 5), mbk(30)], NOW) == ("claimed", "macbook"))
check("classify: a claim not re-posted for CLAIM_TTL is stale: free", claims.classify([mbk(claims.CLAIM_TTL + 1)], NOW) == ("free", None))
check("classify: a released head is free; a claim after the release counts again",
      claims.classify([st("pending", claims.release_text("macbook", "on battery (70%)"), 10), mbk(40)], NOW) == ("free", None)
      and claims.classify([mbk(5), st("pending", claims.release_text("macbook", "paused"), 10), mbk(40)], NOW) == ("claimed", "macbook"))
check("classify: two fresh claims - the runner that claimed first wins, whoever posted last",
      claims.classify([mni(1), mbk(3)], NOW) == ("claimed", "macbook") and claims.classify([mbk(1), mni(3), mbk(400)], NOW) == ("claimed", "macbook"))
check("classify: the take-over - the sleeper's claim is stale, the other's fresh one wins",
      claims.classify([mni(60), mbk(claims.CLAIM_TTL + 100), mbk(claims.CLAIM_TTL + 400)], NOW) == ("claimed", "mini"))
check("classify: success / failure / an error result is final; refusals and 'not tested' are not",
      claims.classify([st("failure", "FAILED: x", 9), mbk(30)], NOW)[0] == "final" and claims.classify([st("error", "FAILED: cancelled", 9)], NOW)[0] == "final"
      and all(claims.classify([st("error", d, 9)], NOW)[0] == "free" for d in ("CI host: host disk low", "not tested: superseded by 1234", "not run on mini: draft")))
check("classify: statuses older than the newest result (an earlier run of the head) are not claims",
      claims.classify([st("pending", "queued", 1), st("success", "ok", 50), mbk(60)], NOW) == ("free", None))
AC = "Now drawing from 'AC Power'\n -InternalBattery-0 (id=1)\t80%; charging; 1:03 remaining present: true\n"
BAT = "Now drawing from 'Battery Power'\n -InternalBattery-0 (id=1)\t97%; discharging; 5:00 remaining present: true\n"
LOW = "Now drawing from 'AC Power'\n -InternalBattery-0 (id=1)\t42%; charging; present: true\n"
check("battery: pmset's power source and charge; a Mac without a battery is on AC at 100%",
      claims.battery(AC) == (True, 80) and claims.battery(BAT) == (False, 97) and claims.battery("Now drawing from 'AC Power'\n") == (True, 100))
check("host_guard: AC and >= 50% runs; on battery, below 50% (even on AC), or paused does not",
      claims.host_guard(AC, 50, True, False)[0] and claims.host_guard(BAT, 50, True, False) == (False, "on battery (97%)")
      and claims.host_guard(LOW, 50, True, False) == (False, "battery 42% < 50%") and claims.host_guard(AC, 50, True, True) == (False, "paused"))
check("host_guard (a broken guard must be seen to fail): battery power is not AC", not claims.host_guard(BAT, 0, True, False)[0])


def wf_text(steps):
    out = "name: check\non: [push]\njobs:\n  check:\n    steps:\n"
    for n, run in steps:
        out += "      - name: %s\n        env:\n          SECRET_ENV: ${{ secrets.X }}\n          STEP_ENV: from-the-step\n        run: |\n          %s\n" % (n, run)
    return out


def g(repo, *a):
    return subprocess.run(["git", "-C", repo] + list(a), check=True, capture_output=True, text=True,
                          env=dict(os.environ, GIT_AUTHOR_NAME="t", GIT_AUTHOR_EMAIL="t@example.org", GIT_COMMITTER_NAME="t",
                                   GIT_COMMITTER_EMAIL="t@example.org", GIT_CONFIG_NOSYSTEM="1", HOME=repo)).stdout.strip()


def runner(t, name, cfg, shas):
    home = os.path.join(t, name)
    os.makedirs(os.path.join(home, "repo"))
    subprocess.run(["git", "clone", "-q", "--bare", os.path.join(t, "src"), os.path.join(home, "repo/scion-kernel.git")], check=True, capture_output=True)
    c = {"name": name, "min_free_gb": 0, "cap_gb": 100, "status_page": False, "publish_dir": os.path.join(home, "pub")}
    c.update(cfg)
    json.dump(c, open(os.path.join(home, "config.json"), "w"))
    open(os.path.join(home, "known-failures"), "w").write("known to fail :: it is known\n")
    open(os.path.join(home, "linux-only"), "w").write("needs linux :: mkfs\n")
    p = subprocess.run([sys.executable, "-c", DRIVER, H] + shas, capture_output=True, text=True, env=dict(os.environ, SCION_CI_HOME=home))
    if p.returncode != 0:
        return None, (p.stdout + p.stderr)[-1500:]
    return json.load(open(os.path.join(home, "out.json"))), p.stdout + p.stderr


with tempfile.TemporaryDirectory() as t:
    src = os.path.join(t, "src")
    os.makedirs(os.path.join(src, ".github/workflows"))
    g(src, "init", "-q", "-b", "main")
    open(os.path.join(src, ".github/workflows/check.yml"), "w").write(wf_text(STEPS_MAIN))
    g(src, "add", "-A"); g(src, "commit", "-q", "-m", "main")
    main_sha = g(src, "rev-parse", "HEAD")
    g(src, "checkout", "-q", "-b", "feature")
    feat = [("passes", "exit 9")] + STEPS_MAIN[1:] + [("a new step", "exit 2")]
    open(os.path.join(src, ".github/workflows/check.yml"), "w").write(wf_text(feat))
    g(src, "add", "-A"); g(src, "commit", "-q", "-m", "feature")
    feat_sha = g(src, "rev-parse", "HEAD")
    g(src, "checkout", "-q", "main")

    out, err = runner(t, "full", {}, [main_sha + ":main", feat_sha + ":feature"])
    check("the run loop runs (full runner, main then a branch)", out is not None, err)
    if out:
        mn, ft = out["main"], out["feature"]
        res = lambda r: [(s["name"], s["result"], s["rc"]) for s in r["steps"]]
        check("main: each step's result and exit status (pass, fail, known, pass, pass)",
              res(mn) == [("passes", "pass", 0), ("fails on main too", "fail", 3), ("known to fail", "known", 1), ("needs linux tools", "pass", 0), ("prints the token", "pass", 0)], res(mn))
        check("main: failure, with the failing step first in the summary", mn["state"] == "failure" and mn["summary"].startswith("FAILED: fails on main too; 3 passed, 1 known, 1 failed"), mn["summary"])
        check("main: the known step carries its reason", mn["steps"][2]["known_reason"] == "it is known")
        log5 = out["main:logs"]["5"]
        check("a step's log: the token is scrubbed, a secret expression is empty, the step's env and SCION_CI=1 are set, the exit status is the last line",
              "tok-SECRET-123" not in log5 and "token *** and . from-the-step 1\n" in log5 and log5.rstrip().splitlines()[-1].startswith("# exit 0 after"), log5)
        check("a run leaves run.json, index.html, summary.txt and steps/", out["main:files"] == ["index.html", "run.json", "steps", "summary.txt"], out["main:files"])
        check("the branch is judged against main's run (its merge-base)", ft["baseline"]["sha"] == main_sha and ft["baseline"]["run"] == mn["id"] and ft["baseline"]["how"] == "merge-base", ft.get("baseline"))
        check("the branch: its own failures are the step it broke and the step it added; main's failure is not blocking",
              ft["regressions"] == ["passes", "a new step"] and ft["preexisting"] == ["fails on main too"] and ft["state"] == "failure", (ft["regressions"], ft["preexisting"]))
        check("the branch: a failing step's log tail is kept for the page, a passing one's is not", ft["steps"][0]["tail"].rstrip().splitlines()[-1].startswith("# exit 9") and ft["steps"][3]["tail"] == "")

    out, err = runner(t, "mini", {"linux_only_skip": True}, [main_sha + ":main"])
    check("the run loop runs (the mini)", out is not None, err)
    if out:
        s4 = out["main"]["steps"][3]
        check("the mini: the linux-only step is skipped, with the VPS runner as the reason, and its log says so",
              s4["result"] == "skip" and s4["skip_reason"] == workflow.LINUX_ONLY_REASON and "SKIPPED on this host" in out["main:logs"]["4"], s4)
        check("the mini: the summary counts it as skipped (linux-only)", "1 skipped (linux-only)" in out["main"]["summary"], out["main"]["summary"])

    out, err = runner(t, "vps", {"role": "linux-only", "context": "scion-ci/check-linux"}, [main_sha + ":main"])
    check("the run loop runs (the linux-only runner)", out is not None, err)
    if out:
        check("the linux-only runner: runs the one linux-only step, keeps its number in check.yml, records nothing else, and passes",
              [(s["n"], s["name"], s["result"]) for s in out["main"]["steps"]] == [(4, "needs linux tools", "pass")] and out["main"]["state"] == "success"
              and out["main"]["context"] == "scion-ci/check-linux", out["main"]["steps"])

    # a PR whose head moves on while a long step runs: that step is stopped within HEAD_CHECK_EVERY, nothing after it runs
    g(src, "checkout", "-q", "-b", "slow")
    open(os.path.join(src, ".github/workflows/check.yml"), "w").write(wf_text([("long", 'echo half > "$MESA_OUT/half-built"; sleep 30 # bifrost-check.sh'), ("after", "echo after")]))
    os.makedirs(os.path.join(src, "tools/ios27/metal"), exist_ok=True); os.makedirs(os.path.join(src, "tools/ios27/mesa-ios"), exist_ok=True)
    open(os.path.join(src, "tools/ios27/metal/mk-panvk27.sh"), "w").write('MESA_SHA256=abc123\nPATCHES="p1"\n')
    open(os.path.join(src, "tools/ios27/mesa-ios/p1.patch"), "w").write("one")
    g(src, "add", "-A"); g(src, "commit", "-q", "-m", "slow")
    slow_sha = g(src, "rev-parse", "HEAD")
    g(src, "checkout", "-q", "main")
    home = os.path.join(t, "moved")
    os.makedirs(os.path.join(home, "repo"))
    subprocess.run(["git", "clone", "-q", "--bare", src, os.path.join(home, "repo/scion-kernel.git")], check=True, capture_output=True)
    json.dump({"name": "moved", "min_free_gb": 0, "cap_gb": 100, "status_page": False, "publish_dir": os.path.join(home, "pub")},
              open(os.path.join(home, "config.json"), "w"))
    MOVED = r'''
import json, os, sys, time
sys.path.insert(0, sys.argv[1])
import scion_ci as ci
os.makedirs(ci.STATE, exist_ok=True); os.makedirs(ci.CACHE, exist_ok=True); os.makedirs(os.path.join(ci.PUBLISH, "runs"), exist_ok=True)
ci.HEAD_CHECK_EVERY = 1
ci.head_still = lambda pr, sha: False
t0 = time.time(); r = ci.run_commit(sys.argv[2], pr=9, post=False)
mo = os.path.join(ci.CACHE, "mesa-" + r["mesa_key"]) if r.get("mesa_key") else None
json.dump(dict(r, took=time.time() - t0, mesa_left=sorted(os.listdir(mo)) if mo and os.path.isdir(mo) else None), open(os.path.join(ci.HOME, "out.json"), "w"))
'''
    p = subprocess.run([sys.executable, "-c", MOVED, H, slow_sha], capture_output=True, text=True, env=dict(os.environ, SCION_CI_HOME=home))
    mv = json.load(open(os.path.join(home, "out.json"))) if p.returncode == 0 else None
    check("a PR head that moves on: its running step is stopped within seconds, the run is cancelled, no later step runs",
          mv is not None and mv["cancelled"] and mv["took"] < 20 and [s["name"] for s in mv["steps"]] == ["long"], mv or (p.stdout + p.stderr)[-800:])
    check("... and the Mesa build it stopped half way is not left for the next run (the cache dir is emptied)",
          mv is not None and mv.get("mesa_key") and mv["mesa_left"] == [], mv and (mv.get("mesa_key"), mv.get("mesa_left")))

    # the queue: what plan() would test next, with GitHub's list of open pull requests made up
    PLAN = r'''
import json, os, sys
sys.path.insert(0, sys.argv[1])
import scion_ci as ci
os.makedirs(ci.STATE, exist_ok=True)
prs = json.loads(sys.argv[2])
ci.open_prs = lambda: prs
if len(sys.argv) > 3:
    ci.save("results.json", json.loads(sys.argv[3]))
json.dump([(q["pr"], q["ref"]) for q in ci.plan()], open(os.path.join(ci.HOME, "plan.json"), "w"))
'''

    def plan(name, prs, res=None, cfg=None, seen=None):
        home = os.path.join(t, name)
        os.makedirs(os.path.join(home, "repo"))
        if seen:
            os.makedirs(os.path.join(home, "state"), exist_ok=True)
            json.dump(seen, open(os.path.join(home, "state", "queue-seen.json"), "w"))
        if cfg:
            json.dump(cfg, open(os.path.join(home, "config.json"), "w"))
        subprocess.run(["git", "clone", "-q", "--bare", src, os.path.join(home, "repo/scion-kernel.git")], check=True, capture_output=True)
        p = subprocess.run([sys.executable, "-c", PLAN, H, json.dumps(prs)] + ([json.dumps(res)] if res else []), capture_output=True, text=True,
                           env=dict(os.environ, SCION_CI_HOME=home))
        return json.load(open(os.path.join(home, "plan.json"))) if p.returncode == 0 else (p.stdout + p.stderr)[-800:]

    def a_pr(n, title, updated, sha, repo="Scion-Project/scion-kernel", draft=False, labels=()):
        return {"number": n, "title": title, "updated_at": updated, "draft": draft, "labels": [{"name": l} for l in labels],
                "head": {"sha": sha, "ref": "b%d" % n, "repo": {"full_name": repo} if repo else None}}

    prs = [a_pr(1, "older", "2026-12-12T10:00:00Z", "1" * 40), a_pr(2, "newest", "2026-12-12T12:00:00Z", "2" * 40),
           a_pr(3, "MERGE TRAIN 4: a batch", "2026-12-12T09:00:00Z", "3" * 40), a_pr(4, "from a fork", "2026-12-12T13:00:00Z", "4" * 40, "someone/fork"),
           a_pr(5, "its repository is gone", "2026-12-12T13:30:00Z", "5" * 40, None), a_pr(6, "already tested", "2026-12-12T14:00:00Z", "6" * 40)]
    q = plan("plan1", prs, {"6" * 40: {"run": "r6", "state": "success", "pr": 6, "ref": "b6", "time": "2026-12-12T14:10:00Z"}})
    check("the queue: main's untested head first, then a merge train, then pull requests oldest first; forks and tested heads are not in it",
          q == [[None, "main"], [3, "b3"], [1, "b1"], [2, "b2"]], q)
    # a head seen long ago waits less than one updated since: #2 was seen first, #1 was pushed again (a new head) later
    seen = {"2" * 40: "2026-12-12T08:00:00Z", "1" * 40: "2026-12-12T11:00:00Z"}
    q = plan("plan1s", prs, {"6" * 40: {"run": "r6", "state": "success", "pr": 6, "ref": "b6", "time": "2026-12-12T14:10:00Z"}}, seen=seen)
    check("the queue: a pull request waiting since an earlier head goes before one updated more recently but seen later",
          q == [[None, "main"], [3, "b3"], [2, "b2"], [1, "b1"]], q)
    q = plan("plan2", prs, {"0" * 40: {"run": "r0", "state": "success", "ref": "main", "time": "2026-12-12T15:00:00Z"}})
    check("the queue: when the newest finished run was a main head, one pull request goes before main's new head",
          q[:2] == [[3, "b3"], [None, "main"]] and len(q) == 5, q)

    dr = prs + [a_pr(7, "a draft", "2026-12-12T14:30:00Z", "7" * 40, draft=True),
                a_pr(8, "a draft labelled ci-mini", "2026-12-12T14:40:00Z", "8" * 40, draft=True, labels=("ci-mini",))]
    q = plan("plan3", dr, None, {"skip_drafts": True})
    check("the mini's queue (skip_drafts): a draft is not run, a draft labelled ci-mini is",
          [7, "b7"] not in q and [8, "b8"] in q, q)
    q = plan("plan4", dr)
    check("the VPS's queue (no skip_drafts): drafts are run", [7, "b7"] in q and [8, "b8"] in q, q)
    # a draft older than the ready ones, and seen first
    q = plan("plan5", prs[:3] + [a_pr(9, "an old draft", "2026-12-12T01:00:00Z", "9" * 40, draft=True)], seen={"9" * 40: "2026-12-12T01:00:00Z"})
    check("the queue: ready pull requests before drafts, however long the draft has waited",
          q == [[None, "main"], [3, "b3"], [1, "b1"], [2, "b2"], [9, "b9"]], q)


    # two runners of one context (claims): a fake GitHub keeps the statuses in memory; nothing leaves the process
    g(src, "checkout", "-q", "-b", "sleepy")
    open(os.path.join(src, ".github/workflows/check.yml"), "w").write(wf_text([("first", "echo first"), ("slow", "sleep 40"), ("after", "echo after")]))
    g(src, "add", "-A"); g(src, "commit", "-q", "-m", "sleepy")
    sleepy = g(src, "rev-parse", "HEAD")
    g(src, "checkout", "-q", "main")
    CLAIMS = r"""
import datetime as dt, json, os, sys, threading, time
sys.path.insert(0, sys.argv[1])
import scion_ci as ci, claims, claimrun
os.makedirs(ci.STATE, exist_ok=True); os.makedirs(ci.CACHE, exist_ok=True); os.makedirs(os.path.join(ci.PUBLISH, "runs"), exist_ok=True)
sha, scenario = sys.argv[2], sys.argv[3]
store = []  # newest first, like GitHub
def stamp(ago=0):
    return (dt.datetime.now(dt.timezone.utc) - dt.timedelta(seconds=ago)).strftime("%Y-%m-%dT%H:%M:%SZ")
def api(method, path, data=None):
    if method == "POST":
        store.insert(0, dict(data, created_at=stamp()))
        return {}
    return list(store)
ci.api = api
claimrun.CLAIM_SETTLE = 0; claimrun.GUARD_EVERY = 1; claimrun.MID_RUN_MIN_FREE = 0; claims.HEARTBEAT = 1
ci.disk_ok = lambda min_free=None: (True, "")
def later(f, after):
    threading.Thread(target=lambda: (time.sleep(after), f()), daemon=True).start()
if scenario == "takeover":  # this host slept: its claim went stale, the other runner claimed the head
    def other():
        for s in store:
            s["created_at"] = stamp(claims.CLAIM_TTL + 60)
        store.insert(0, {"state": "pending", "context": ci.CONTEXT, "description": claims.claim_text("main", "mini"), "created_at": stamp()})
    later(other, 4)
elif scenario == "pause":
    later(lambda: open(os.path.join(ci.HOME, "PAUSE"), "w").close(), 4)
elif scenario == "lowdisk":  # the laptop's disk fills up during the run
    later(lambda: setattr(claimrun, "MID_RUN_MIN_FREE", 1 << 20), 4)
elif scenario == "race":  # the other runner claimed a moment earlier
    store.insert(0, {"state": "pending", "context": ci.CONTEXT, "description": claims.claim_text("main", "mini"), "created_at": stamp(2)})
t0 = time.time()
r = ci.run_commit(sha, ref="main")
json.dump({"rec": r and {k: r[k] for k in ("state", "summary", "cancelled")}, "took": time.time() - t0,
           "posts": [[s["state"], s["description"]] for s in reversed(store)], "results": ci.results(),
           "runs": os.listdir(os.path.join(ci.PUBLISH, "runs"))}, open(os.path.join(ci.HOME, "out.json"), "w"))
"""

    def claim_run(name, scenario, sha, cfg=None):
        home = os.path.join(t, name)
        os.makedirs(os.path.join(home, "repo"))
        subprocess.run(["git", "clone", "-q", "--bare", src, os.path.join(home, "repo/scion-kernel.git")], check=True, capture_output=True)
        c = {"name": "macbook", "claims": True, "min_free_gb": 0, "cap_gb": 100, "status_page": False, "publish_dir": os.path.join(home, "pub")}
        c.update(cfg or {})
        json.dump(c, open(os.path.join(home, "config.json"), "w"))
        p = subprocess.run([sys.executable, "-c", CLAIMS, H, sha, scenario], capture_output=True, text=True, env=dict(os.environ, SCION_CI_HOME=home))
        return json.load(open(os.path.join(home, "out.json"))) if p.returncode == 0 else (p.stdout + p.stderr)[-1200:]

    c = claim_run("cl-plain", "none", main_sha)
    ok = isinstance(c, dict)
    check("claims: a run posts its claim with the runner's name, heartbeats it, and posts the result",
          ok and c["posts"][0] == ["pending", "running check.yml (main) [macbook]"] and c["posts"][-1][0] == "failure"
          and c["results"][main_sha]["state"] == "failure", c)
    c = claim_run("cl-takeover", "takeover", sleepy)
    check("claims: back from sleep with the head taken by the other runner, the run stops within seconds, posts nothing "
          "of its own after that and records no result (the other runner's will stand)",
          isinstance(c, dict) and c["rec"] is None and c["took"] < 20 and c["posts"][-1] == ["pending", "running check.yml (main) [mini]"]
          and sleepy not in c["results"] and c["runs"] == [], c)
    c = claim_run("cl-pause", "pause", sleepy, {"host_guard": {"min_battery_pct": 0}})
    check("claims: PAUSE during a run stops it within seconds and gives the head back (a release status)",
          isinstance(c, dict) and c["rec"] is None and c["took"] < 20 and c["posts"][-1] == ["pending", "released [macbook]: paused"]
          and sleepy not in c["results"], c)
    c = claim_run("cl-lowdisk", "lowdisk", sleepy, {"host_guard": {"min_battery_pct": 0}})
    check("claims: the disk below its floor during a run gives the head back",
          isinstance(c, dict) and c["rec"] is None and c["took"] < 20 and c["posts"][-1][1].startswith("released [macbook]: host disk low"), c)
    c = claim_run("cl-race", "race", sleepy)
    check("claims: two claims a moment apart - the later one backs off before running a step",
          isinstance(c, dict) and c["rec"] is None and c["took"] < 1 and sleepy not in c["results"] and c["runs"] == []
          and not any("step" in d for _, d in c["posts"]) and c["posts"][-1] == ["pending", "released [macbook]: mini has it"], c)

    # which head a runner takes (pick), with the statuses and the host made up
    PICK = r"""
import datetime as dt, json, os, sys, time
sys.path.insert(0, sys.argv[1])
import scion_ci as ci, claims, claimrun
os.makedirs(ci.STATE, exist_ok=True)
case = json.loads(sys.argv[2])
def stamp(ago):
    return (dt.datetime.now(dt.timezone.utc) - dt.timedelta(seconds=ago)).strftime("%Y-%m-%dT%H:%M:%SZ")
calls = []
def api(method, path, data=None):
    sha = path.split("/commits/")[1].split("/")[0]
    calls.append(sha)
    return [dict(s, context=ci.CONTEXT, created_at=stamp(s.pop("ago", 0))) for s in case["statuses"].get(sha, [])]
ci.api = api
ci.disk_ok = lambda min_free=None: (True, "")
claimrun.host_ready = (lambda *a, **k: (True, "")) if case.get("ready", True) else (lambda *a, **k: (False, "on battery (80%)"))
q = [{"sha": s, "pr": n or None, "ref": "b%d" % n if n else "main", "title": "t"} for n, s in enumerate(case["queue"])]
ci.save("first-seen.json", {s: time.time() - a for s, a in case.get("seen", {}).items()})
x = claimrun.pick(ci, q)
json.dump({"pick": x and x["sha"], "calls": calls, "results": ci.results()}, open(os.path.join(ci.HOME, "out.json"), "w"))
"""
    np = [0]

    def pick(cfg, case):
        np[0] += 1
        home = os.path.join(t, "pick%d" % np[0])
        os.makedirs(home)
        json.dump(dict({"name": "mini", "claims": True, "min_free_gb": 0, "status_page": False, "publish_dir": os.path.join(home, "pub")}, **cfg),
                  open(os.path.join(home, "config.json"), "w"))
        p = subprocess.run([sys.executable, "-c", PICK, H, json.dumps(case)], capture_output=True, text=True, env=dict(os.environ, SCION_CI_HOME=home))
        return json.load(open(os.path.join(home, "out.json"))) if p.returncode == 0 else (p.stdout + p.stderr)[-1200:]

    A, B, C = "a" * 40, "b" * 40, "c" * 40
    mb = lambda ago=0: {"state": "pending", "description": "running check.yml (PR #1, step 3/9) [macbook]", "ago": ago}
    queued = {"state": "pending", "description": "queued, 0 ahead (scion-ci mini)", "ago": 30}
    r = pick({"standby": True}, {"queue": [A, B], "statuses": {B: [mb()]}, "seen": {A: 3600}})
    check("standby (the mini): while the other runner holds a fresh claim, it takes nothing, even a head waiting an hour", isinstance(r, dict) and r["pick"] is None, r)
    r = pick({"standby": True}, {"queue": [A], "statuses": {A: [queued]}, "seen": {A: 60}})
    check("standby: a free head that has waited less than the grace is left to the other runner", isinstance(r, dict) and r["pick"] is None, r)
    r = pick({"standby": True}, {"queue": [A, B], "statuses": {A: [queued]}, "seen": {A: 400}})
    check("standby: the other runner away (no fresh claim) and the head waited past the grace: it is taken", isinstance(r, dict) and r["pick"] == A, r)
    r = pick({"standby": True}, {"queue": [A], "statuses": {A: [mb(claims_ttl := 13 * 60)]}, "seen": {A: 900}})
    check("standby: a claim gone stale (the other runner slept or went offline mid-run) is taken over", isinstance(r, dict) and r["pick"] == A, r)
    r = pick({}, {"queue": [A, B, C], "statuses": {A: [{"state": "success", "description": "9 passed (1m)"}, mb(5)], B: [mb()]}})
    check("claims: a head with the other runner's result is recorded as done (no re-run), a held one is skipped, the next free one is taken",
          isinstance(r, dict) and r["pick"] == C and r["results"].get(A, {}).get("foreign") and r["results"][A]["state"] == "success" and B not in r["results"], r)
    r = pick({}, {"queue": [A], "statuses": {A: [{"state": "error", "description": "CI host: host disk low"}]}})
    check("claims: a refusal (error 'CI host: ...') is not a result: the head is free", isinstance(r, dict) and r["pick"] == A, r)
    r = pick({}, {"queue": [A], "statuses": {A: [mb()]}, "ready": False})
    check("claims: a host that is not ready (on battery, paused, low disk) takes nothing and asks GitHub nothing",
          isinstance(r, dict) and r["pick"] is None and r["calls"] == [], r)

# fetch(): a worktree someone left in the mirror, on a branch that moved since, must not stop the fetch
with tempfile.TemporaryDirectory() as t:
    def g(*a):
        return subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@t", *a], check=True, capture_output=True, text=True).stdout.strip()
    src, mirror = os.path.join(t, "src"), os.path.join(t, "repo", "scion-kernel.git")
    g("init", "-q", "-b", "main", src)
    g("-C", src, "commit", "-q", "--allow-empty", "-m", "one")
    g("-C", src, "branch", "topic")
    g("clone", "-q", "--mirror", src, mirror)
    g("-C", mirror, "worktree", "add", "-q", os.path.join(t, "left"), "topic")
    g("-C", src, "commit", "-q", "--allow-empty", "-m", "two")
    g("-C", src, "branch", "-f", "topic", "main")
    json.dump({"name": "t", "publish_dir": os.path.join(t, "pub")}, open(os.path.join(t, "config.json"), "w"))
    p = subprocess.run([sys.executable, "-c", "import sys; sys.path.insert(0, sys.argv[1]); import scion_ci; scion_ci.fetch()", H],
                       capture_output=True, text=True, env=dict(os.environ, SCION_CI_HOME=t))
    want = g("-C", src, "rev-parse", "main")
    got = [g("-C", mirror, "rev-parse", b) for b in ("main", "topic")]
    check("fetch: a worktree left in the mirror on a branch that moved does not stop main and the branch from being fetched",
          p.returncode == 0 and got == [want] * 2, (want, got, p.stderr[-400:]))

# the metal bundle's bridge cache: its digest moves with the bridge's own sources, so a changed descriptor layout rebuilds it
import builds
br_line = [l for l in builds.METAL.splitlines() if l.startswith("d_br=")]
with tempfile.TemporaryDirectory() as g:
    def put(rel, text):
        os.makedirs(os.path.join(g, os.path.dirname(rel)), exist_ok=True)
        open(os.path.join(g, rel), "w").write(text)
        subprocess.run(["git", "-C", g, "add", rel], check=True, capture_output=True)

    def d_br():
        return subprocess.run(["bash", "-c", br_line[0] + '; echo "$d_br"'], cwd=g, capture_output=True, text=True).stdout.strip()
    subprocess.run(["git", "init", "-q", g], check=True)
    for rel in ("tools/ios27/metal/bridge.sh", "tools/ios27/metal2/build-m2v-bridge.sh", "tools/ios27/metal2/bridge/NativeMetalObjects.h",
                "tools/ios27/metal2/bridge/patches/0001.patch", "tools/ios27/metal2/HotMetal2.mm"):
        put(rel, "v1 " + rel)
    d0 = d_br() if len(br_line) == 1 else ""
    put("tools/ios27/metal2/HotMetal2.mm", "v2")
    d1 = d_br() if len(br_line) == 1 else ""
    put("tools/ios27/metal2/bridge/NativeMetalObjects.h", "v2: a field more in NmbPassAttachment")
    d2 = d_br() if len(br_line) == 1 else ""
    put("tools/ios27/metal2/bridge/patches/0001.patch", "v2")
    d3 = d_br() if len(br_line) == 1 else ""
check("metal-bundle: the bridge's cache digest moves with its sources and patches, not with the frontend",
      len(d0) == 16 and d0 == d1 and d2 != d1 and d3 != d2, (br_line, d0, d1, d2, d3))

print("%d failure(s)" % fails)
sys.exit(1 if fails else 0)
