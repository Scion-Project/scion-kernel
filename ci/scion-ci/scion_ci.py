#!/usr/bin/env python3
"""scion-ci: a small self-hosted CI for Scion-Project/scion-kernel that does not depend on GitHub Actions.

It reads .github/workflows/check.yml from the commit under test and runs every `run:` step of job `check`, in
order, in one reused git worktree, with a per-step timeout, a captured log and a pass/fail/known/skip result.
Results go to GitHub as commit statuses (context "scion-ci/check") and to a basic-auth web area.

  scion_ci.py poll [--once]          the poller: every 2 minutes test main's newest head, then open PRs
  scion_ci.py run SHA [--pr N] [--no-post] [--ref NAME]
                                      test one commit now (manual rerun)
  scion_ci.py page                   regenerate the status page
  scion_ci.py rotate                 apply log rotation now

Layout (all under ~/scion-ci unless overridden by SCION_CI_HOME):
  repo/scion-kernel.git   the one bare, blob-less mirror (branches + refs/pull/*/head)
  work/scion-kernel       the one worktree, reset with `git clean -xffd` before every run
  cache/mesa-<key>        the pinned Mesa build (key = digest of the pin and its patches), built once
  home/                   the HOME steps see (no credentials in it)
  state/                  results (JSON), lock, poller log
  known-failures          steps known to fail on main, each with its reason
Published: ~/private/scion-ci/ (served at /private/scion-ci/ behind the site's basic auth).
"""
import argparse
import datetime as dt
import fcntl
import gzip
import json
import os
import threading
import re
import shutil
import signal
import subprocess
import sys
import time
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # the runner's own files, wherever it is started from
import announce
import claimrun
import claims
import diskuse
import run_pages
import verdict
from run_pages import CSS  # builds.py and status_page.py take it from this module
from verdict import fmt_dur
from workflow import known_reason, mesa_key, parse_steps, read_rules, skip_rules, step_action, step_result

ME = sys.modules[__name__]  # handed to the modules that work on this one (announce, claimrun, builds)
OWNER_REPO = "Scion-Project/scion-kernel"
GH_USER = "claudiusthebot"
HOME = os.environ.get("SCION_CI_HOME", os.path.expanduser("~/scion-ci"))


def _config():
    """~/scion-ci/config.json: what differs between the runners (the Mac mini: every step that works on macOS;
    the VPS: the Linux-only steps, the status page and the published logs)."""
    c = {
        "name": "vps",
        "context": "scion-ci/check",
        "role": "full",            # full: every step except those in `linux-only` when linux_only_skip; linux-only: only those
        "linux_only_skip": False,  # true on the mini: steps in `linux-only` are skipped there (the VPS runs them)
        "min_free_gb": 1.5, "cap_gb": 1.5,
        "build_min_free_gb": None,  # the build jobs' floor (the mini: a kernel build needs ~6 GiB); None = min_free_gb
        "token_file": None,        # else `gh auth token --user claudiusthebot`
        "path_prefix": [], "path_suffix": [],
        "publish_dir": "~/private/scion-ci",
        "publish_rsync": None,     # "user@host:" + ssh key: runs are pushed there after each run
        "publish_ssh_key": None,
        "status_page": True,
        "builds": False,           # the mini: build jobs on main pushes
        "keep_runs": 50,
        "skip_drafts": False,      # the mini (a ~50 min serial check): draft PRs are not run unless labelled DRAFT_LABEL
        "claims": False,           # several runners share this context: who runs a head is claimed (claims.py)
        "standby": False,          # with claims: run a head only when the other runner is not busy and has left it
        "announce": True,          # post "queued" statuses (with two runners of one context, one of them does)
        "poll_every": 120,
        "jobs": 4,                 # MAKEFLAGS -jN for the steps
        "host_guard": None,        # {"min_battery_pct": 50, "ac_only": true}: a laptop runs on AC power only
        "caffeinate": False,       # keep the Mac from idle sleep while a run is in progress (on AC power only)
    }
    try:
        with open(os.path.join(HOME, "config.json")) as f:
            c.update(json.load(f))
    except OSError:
        pass
    return c


CFG = _config()
CONTEXT = CFG["context"]
MIRROR = os.path.join(HOME, "repo/scion-kernel.git")
WORK = os.path.join(HOME, "work/scion-kernel")
CACHE = os.path.join(HOME, "cache")
STEP_HOME = os.path.join(HOME, "home")
STATE = os.path.join(HOME, "state")
KNOWN = os.path.join(HOME, "known-failures")
HOST_SKIPS = os.path.join(HOME, "host-skips")     # steps this host cannot run (missing package...), same format
LINUX_ONLY = os.path.join(HOME, "linux-only")     # steps that need Linux: run by the VPS runner only, same format
PUBLISH = os.path.expanduser(CFG["publish_dir"])
PUBLIC_URL = "https://claudiusthebot.duckdns.org/private/scion-ci"
NOTES_STATUS = os.path.expanduser("~/.talon/workspace/notes/scion/STATUS.md")
PHONE_RESULTS = os.path.expanduser("~/.talon/workspace/notes/scion/phone-results.yml")

MIN_FREE = int(CFG["min_free_gb"] * 1024**3)   # a check run is refused below this much free disk
BUILD_MIN_FREE = int((CFG["build_min_free_gb"] or CFG["min_free_gb"]) * 1024**3)  # a build job is refused below this
CAP_TOTAL = int(CFG["cap_gb"] * 1024**3)       # hard cap on ~/scion-ci + published logs
KEEP_RUNS = CFG["keep_runs"]                    # runs kept (older ones deleted)
KEEP_PLAIN = 10                         # newest runs keep plain-text step logs; older ones are gzipped
POLL_EVERY = CFG["poll_every"]
WAIT_SLICE = 5                          # a running step is looked at this often (abort by the claim watcher)
HEAD_CHECK_EVERY = 60                   # seconds between checks that a PR's head is still the one being run
DRAFT_LABEL = "ci-mini"                 # a draft PR with this label is run even where skip_drafts is set
STEP_TIMEOUT = 20 * 60
STEP_TIMEOUT_LONG = 75 * 60             # steps that may build the pinned Mesa
LONG_STEPS = ("mali-metal-test.sh", "mali-metal-tables-test.sh", "bifrost-check.sh", "pvr-nir-test.sh", "pvr-driver-test.sh")


def log(*a):
    print(dt.datetime.now().strftime("%H:%M:%S"), *a, flush=True)


def sh(*cmd, cwd=None, check=True, env=None):
    if env is None and cmd[0] == "git":
        # other agents share this account; a stray ~/.gitconfig must not break the mirror
        env = dict(os.environ, GIT_CONFIG_GLOBAL="/dev/null", GIT_TERMINAL_PROMPT="0")
    r = subprocess.run(cmd, cwd=cwd, env=env, text=True, capture_output=True)
    if check and r.returncode:
        raise RuntimeError(f"{' '.join(cmd)}: {r.stderr.strip()[-500:]}")
    return r.stdout.strip()


def git(*a, check=True):
    return sh("git", "-C", MIRROR, *a, check=check)


# ---------------------------------------------------------------- GitHub
_token = None


def token():
    global _token
    if _token is None:
        if CFG["token_file"]:
            _token = open(os.path.expanduser(CFG["token_file"])).read().strip()
        else:
            _token = sh("gh", "auth", "token", "--user", GH_USER)
    return _token


def api(method, path, data=None):
    req = urllib.request.Request("https://api.github.com" + path, method=method,
                                 data=json.dumps(data).encode() if data is not None else None)
    req.add_header("Authorization", "Bearer " + token())
    req.add_header("Accept", "application/vnd.github+json")
    with urllib.request.urlopen(req, timeout=30) as r:
        body = r.read()
        return json.loads(body) if body else None


def post_status(sha, state, desc, url=None, context=None):
    try:
        api("POST", f"/repos/{OWNER_REPO}/statuses/{sha}",
            {"state": state, "context": context or CONTEXT, "description": desc[:140], "target_url": url})
    except Exception as e:  # a status that cannot be posted must not stop the CI
        log("status post failed:", sha[:8], e)


def open_prs():
    out = []
    page = 1
    while True:
        prs = api("GET", f"/repos/{OWNER_REPO}/pulls?state=open&per_page=100&page={page}")
        out += prs
        if len(prs) < 100:
            return out
        page += 1


# ---------------------------------------------------------------- scrubbing
SECRET_RES = [re.compile(p) for p in (
    r"gh[pousr]_[A-Za-z0-9]{20,}", r"github_pat_[A-Za-z0-9_]{20,}",
    r"x-access-token:[^@\s]+@", r"(?i)(authorization:\s*)(bearer|token|basic)\s+\S+",
    r"\$2[aby]\$\d\d\$[./A-Za-z0-9]{53}")]


def scrub(text):
    for r in SECRET_RES:
        text = r.sub("***", text)
    if _token:
        text = text.replace(_token, "***")
    return text


# ---------------------------------------------------------------- disk (the arithmetic is in diskuse.py)
def disk_report():
    return diskuse.report(HOME, PUBLISH)


def disk_ok(min_free=None):
    """(ok, why). min_free: the floor for this job (default MIN_FREE, a check run's; the builds pass BUILD_MIN_FREE)."""
    return diskuse.ok(MIN_FREE if min_free is None else min_free, CAP_TOTAL, *disk_report())


# ---------------------------------------------------------------- state
def load(name, default):
    p = os.path.join(STATE, name)
    try:
        with open(p) as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


def save(name, obj):
    p = os.path.join(STATE, name)
    with open(p + ".tmp", "w") as f:
        json.dump(obj, f, indent=1, sort_keys=True)
    os.replace(p + ".tmp", p)


def results():
    """sha -> {run, state, summary, ...}; one entry per tested (or superseded) SHA."""
    return load("results.json", {})


STATE_LOCK = threading.RLock()  # results.json and the plan: the run loop and the announcer thread share them


def record(sha, entry):
    with STATE_LOCK:
        r = results()
        r[sha] = entry
        # keep the index bounded: SHAs whose run has been rotated away and old superseded marks go
        if len(r) > 400:
            for k in sorted(r, key=lambda k: r[k].get("time", ""))[:len(r) - 400]:
                del r[k]
        save("results.json", r)


# ---------------------------------------------------------------- known failures
def known_failures(path=None):
    """The rules of known-failures, or of another file of the same format (workflow.read_rules)."""
    return read_rules(path or KNOWN)


def step_env(tmp, mesa_out):
    shim = os.path.join(HOME, "shim")
    env = {
        "PATH": ":".join([shim] + [os.path.expanduser(p) for p in CFG["path_prefix"]]
                         + ["/usr/local/sbin", "/usr/local/bin", "/usr/sbin", "/usr/bin", "/sbin", "/bin"]
                         + CFG["path_suffix"]),
        "HOME": STEP_HOME,
        "PYTHONUSERBASE": os.path.expanduser("~/.local"),  # VPS: numpy lives in the runner user's site-packages
        "LANG": "C.UTF-8", "LC_ALL": "C.UTF-8",
        "TMPDIR": tmp, "CI": "true", "SCION_CI": "1",
        "GIT_TERMINAL_PROMPT": "0", "GIT_CONFIG_NOSYSTEM": "1",
        "MAKEFLAGS": "-j%d" % CFG["jobs"],
    }
    if mesa_out:
        env["MESA_OUT"] = mesa_out
        env["AIR_MESA_BUILD"] = os.path.join(mesa_out, "build")
        env["AIR_MESA_SRC"] = os.path.join(mesa_out, "mesa-26.2.6")
    return env


def prepare(sha):
    if not os.path.isdir(WORK):
        git("worktree", "add", "--detach", WORK, sha)
    sh("git", "-C", WORK, "checkout", "-q", "-f", "--detach", sha)
    sh("git", "-C", WORK, "clean", "-q", "-xffd")
    if os.path.isdir(STEP_HOME):
        shutil.rmtree(STEP_HOME)
    os.makedirs(STEP_HOME)


def head_still(pr, sha):
    try:
        out = git("ls-remote", "origin", f"refs/pull/{pr}/head")
        return not out or out.split()[0] == sha
    except Exception:
        return True


def run_commit(sha, pr=None, ref=None, post=True, title=None):
    """Run check.yml's steps on SHA (one run at a time on this host: waits for a running one). Returns the run record."""
    with open(os.path.join(STATE, "run.lock"), "w") as lockf:
        fcntl.flock(lockf, fcntl.LOCK_EX)
        RUNNING.update(sha=sha, abort=None, what="")
        try:
            return _run_commit(sha, pr, ref, post, title)
        finally:
            RUNNING.update(sha=None, abort=None, what="")


RUNNING = {"sha": None, "abort": None, "what": ""}  # the head being run now (its "running" status is not overwritten
# by "queued"); abort: set by the claim watcher when the head must be left: ("takeover", runner) or ("release", why)


def _run_commit(sha, pr, ref, post, title):
    prepare(sha)  # cleaning the worktree first: the check sees what this run can really use
    ok, why = disk_ok()
    refused = load("refused.json", {})
    if not ok:
        log("REFUSING to run:", why)
        # once per head: the poller retries every pass, and GitHub takes at most 1000 statuses per commit and context
        # (the 1001st is HTTP 422; a refusal re-posted on every pass reached that on 11 Dec)
        if post and sha not in refused:
            post_status(sha, "error", "CI host: " + why + " (will run when there is room)", PUBLIC_URL + "/")
        refused[sha] = why
        save("refused.json", dict(list(refused.items())[-200:]))
        alert(why)
        return None
    if refused.pop(sha, None) is not None:
        save("refused.json", refused)
    clear_alert()
    rotate()
    started = time.time()
    run_id = dt.datetime.now(dt.timezone.utc).replace(tzinfo=None).strftime("%Y%m%d-%H%M%S") + "-" + sha[:8] + "-" + CFG["name"]
    out_dir = os.path.join(PUBLISH, "runs", run_id)
    os.makedirs(os.path.join(out_dir, "steps"))
    url = f"{PUBLIC_URL}/runs/{run_id}/"
    kind = f"PR #{pr}" if pr else (ref or "main")
    claim = None
    if post:
        post_status(sha, "pending", claims.claim_text(kind, CFG["name"]), url)
    if post and CFG["claims"]:
        claim = claimrun.start(ME, sha, kind, url)
        if claim is None:
            shutil.rmtree(out_dir, ignore_errors=True)
            return None
    wf = os.path.join(WORK, ".github/workflows/check.yml")
    steps = parse_steps(wf) if os.path.isfile(wf) else []
    key = mesa_key(WORK)
    mesa_out = None
    if key:
        mesa_out = os.path.join(CACHE, "mesa-" + key)
        for d in os.listdir(CACHE):  # one Mesa build at a time: disk
            if d.startswith("mesa-") and d != "mesa-" + key:
                shutil.rmtree(os.path.join(CACHE, d), ignore_errors=True)
        os.makedirs(mesa_out, exist_ok=True)
    tmp = os.path.join(HOME, "tmp")
    kf = known_failures()
    hs = known_failures(HOST_SKIPS)
    lo = known_failures(LINUX_ONLY)
    hs = skip_rules(hs, lo, CFG["linux_only_skip"])
    rec = {"id": run_id, "sha": sha, "pr": pr, "ref": ref or ("main" if not pr else None), "title": title,
           "started": dt.datetime.now(dt.timezone.utc).replace(tzinfo=None).isoformat(timespec="seconds") + "Z", "steps": [], "url": url,
           "mesa_key": key, "runner": CFG["name"], "context": CONTEXT}
    cancelled = False
    last_check = time.time()
    for i, st in enumerate(steps, 1):
        RUNNING["what"] = f"{kind}, step {i}/{len(steps)}"
        if RUNNING["abort"]:
            cancelled = True
            break
        if pr and time.time() - last_check > 60:
            last_check = time.time()
            if not head_still(pr, sha):
                cancelled = True
                break
        action, skip = step_action(st["name"], CFG["role"], lo, hs)
        if action == "omit":
            continue  # this runner runs only the steps that need Linux; the mini runs the rest
        if action == "skip":
            with open(os.path.join(out_dir, "steps", f"{i:02d}.txt"), "w") as f:
                f.write(f"# step {i}: {st['name']}\n# SKIPPED on this host: {skip}\n")
            rec["steps"].append({"n": i, "name": st["name"], "result": "skip", "rc": None, "secs": 0, "timeout": False,
                                 "known_reason": None, "skip_reason": skip, "tail": ""})
            log(f"  [{i:02d}/{len(steps)}] skip  {st['name'][:90]} ({skip})")
            continue
        shutil.rmtree(tmp, ignore_errors=True)
        os.makedirs(tmp)
        env = step_env(tmp, mesa_out)
        env.update(st["env"])
        script = os.path.join(tmp, "..", "step.sh")
        with open(script, "w") as f:
            f.write(st["run"])
        long = any(x in st["run"] for x in LONG_STEPS)
        t0 = time.time()
        logf = os.path.join(out_dir, "steps", f"{i:02d}.txt")
        timed_out = False
        with open(logf + ".raw", "w") as lf:
            lf.write(f"# step {i}: {st['name']}\n# commit {sha}\n$ " + st["run"].strip().replace("\n", "\n$ ") + "\n\n")
            lf.flush()
            p = subprocess.Popen(["bash", "--noprofile", "--norc", "-eo", "pipefail", script], cwd=WORK, env=env,
                                 stdout=lf, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, start_new_session=True)
            deadline = t0 + (STEP_TIMEOUT_LONG if long else STEP_TIMEOUT)
            rc = None
            while rc is None:  # a PR head that moves on is cancelled within a minute, also in the middle of a long step
                try:
                    rc = p.wait(timeout=max(1, min(WAIT_SLICE, HEAD_CHECK_EVERY, deadline - time.time())))
                except subprocess.TimeoutExpired:
                    stop = time.time() >= deadline
                    if not stop and RUNNING["abort"]:
                        cancelled = stop = True  # the other runner took the head, or this host gave it back
                    if not stop and pr and time.time() - last_check >= HEAD_CHECK_EVERY:
                        last_check = time.time()
                        if not head_still(pr, sha):
                            cancelled = stop = True
                    if not stop:
                        continue
                    timed_out = not cancelled
                    os.killpg(p.pid, signal.SIGTERM)
                    try:
                        p.wait(10)
                    except subprocess.TimeoutExpired:
                        os.killpg(p.pid, signal.SIGKILL)
                        p.wait()
                    rc = -1
        try:  # anything the step left running in its group
            os.killpg(p.pid, signal.SIGKILL)
        except OSError:
            pass
        dur = time.time() - t0
        raw = open(logf + ".raw", errors="replace").read()
        os.remove(logf + ".raw")
        if len(raw) > 2_000_000:
            raw = raw[:200_000] + "\n\n[... log cut: %d bytes ...]\n\n" % (len(raw) - 400_000) + raw[-200_000:]
        text = scrub(raw) + f"\n# exit {rc}{' (timed out)' if timed_out else ''} after {fmt_dur(dur)}\n"
        with open(logf, "w") as f:
            f.write(text)
        reason = known_reason(st["name"], kf)
        result = step_result(rc, reason)
        # a step the CI could not do on this host says so and is not failed (none today; kept for the rule)
        rec["steps"].append({"n": i, "name": st["name"], "result": result, "rc": rc, "secs": round(dur, 1),
                             "timeout": timed_out, "known_reason": reason,
                             "tail": "\n".join(text.rstrip().splitlines()[-25:]) if result != "pass" else ""})
        log(f"  [{i:02d}/{len(steps)}] {result:5s} {fmt_dur(dur)} {st['name'][:90]}")
        if (cancelled or timed_out) and long and mesa_out:
            # a Mesa build stopped half way must not be trusted by the next run (the stale-dir failure): start it again
            shutil.rmtree(mesa_out, ignore_errors=True)
            os.makedirs(mesa_out, exist_ok=True)
            log(f"  {'cancelled' if cancelled else 'timed out'} in a Mesa step: {mesa_out} emptied")
        if cancelled:
            log(f"  cancelled: {RUNNING['abort'] or ('PR #%s head moved on from %s' % (pr, sha[:8]))}")
            break
    shutil.rmtree(tmp, ignore_errors=True)
    # give the space back now (xnu-src alone is ~360 MB): the host is short of disk between runs too
    sh("git", "-C", WORK, "clean", "-q", "-xffd", check=False)
    rec["secs"] = round(time.time() - started, 1)
    if claim and claimrun.finish(ME, claim, sha):  # not this runner's result to post: the other runner has the head
        shutil.rmtree(out_dir, ignore_errors=True)
        return None
    rec["cancelled"] = cancelled
    judge(rec)
    with open(os.path.join(out_dir, "run.json"), "w") as f:
        json.dump(rec, f, indent=1)
    write_run_page(rec, out_dir)
    publish(out_dir)
    record(sha, {"run": run_id, "state": rec["state"], "summary": rec["summary"], "pr": pr, "ref": rec["ref"],
                 "time": rec["started"], "url": url})
    if post:
        post_status(sha, "error" if cancelled else rec["state"], rec["summary"], url)
    log(f"{sha[:8]} ({kind}): {rec['state']} - {rec['summary']}  {url}")
    if CFG["status_page"]:
        write_index()
        if not pr:
            write_status_page()
    return rec


def publish(out_dir):
    """Each Mac pushes its runs to the VPS (write-only rsync into ~/private/scion-ci/runs)."""
    if not CFG["publish_rsync"]:
        return
    key = os.path.expanduser(CFG["publish_ssh_key"])
    ssh = f"ssh -i {key} -o IdentitiesOnly=yes -o BatchMode=yes -o ConnectTimeout=20"
    pinned = os.path.join(os.path.dirname(key), "known_hosts")  # the VPS's host key beside the upload key (the MacBook)
    if os.path.isfile(pinned):
        ssh += f" -o UserKnownHostsFile={pinned} -o StrictHostKeyChecking=yes"
    for attempt in range(3):
        r = subprocess.run(["rsync", "-a", "-e", ssh, out_dir, CFG["publish_rsync"]], capture_output=True, text=True)
        if r.returncode == 0:
            return
        time.sleep(10)
    log("publish failed:", r.stderr.strip()[-300:])


def run_steps_by_name(run_id):
    p = os.path.join(PUBLISH, "runs", run_id, "run.json")
    try:
        with open(p) as f:
            return {s["name"]: s["result"] for s in json.load(f)["steps"]}
    except (OSError, ValueError):
        return None


def baseline_for(rec):
    """The run a PR is judged against: its merge-base's run, else its nearest tested ancestor's, else the
    earliest tested main after it, else main's latest."""
    res = results()
    try:
        mb = git("merge-base", rec["sha"], "main")
    except Exception:
        mb = None
    if mb and mb in res and res[mb].get("run") and run_steps_by_name(res[mb]["run"]):
        return mb, res[mb]["run"], "merge-base"
    # the merge-base itself was not run on this host (main moves faster than a run): its nearest tested ancestor on
    # main's first-parent line. Main's latest would blame a PR for what main fixed after the PR branched.
    if mb:
        try:
            older = git("rev-list", "--first-parent", "--max-count=300", mb).split()[1:]
        except Exception:
            older = []
        for n, s in enumerate(older, 1):
            if s in res and res[s].get("run") and run_steps_by_name(res[s]["run"]):
                return s, res[s]["run"], f"nearest tested ancestor of the merge-base ({n} back)"
        # none older: the earliest tested main commit after it - main as it was soonest after the PR branched
        try:
            newer = git("rev-list", "--first-parent", "--reverse", f"{mb}..main").split()
        except Exception:
            newer = []
        for n, s in enumerate(newer, 1):
            if s in res and res[s].get("run") and run_steps_by_name(res[s]["run"]):
                return s, res[s]["run"], f"earliest tested main after the merge-base ({n} on)"
    mains = sorted((v for v in res.values() if v.get("ref") == "main" and v.get("run") and not v.get("superseded")),
                   key=lambda v: v["time"], reverse=True)
    for v in mains:
        if run_steps_by_name(v["run"]):
            return None, v["run"], "main's latest"
    return None, None, None


def find_baseline(rec):
    mb, base_run, how = baseline_for(rec)
    return mb, base_run, how, (run_steps_by_name(base_run) if base_run else None)


def judge(rec):
    verdict.judge(rec, known_failures(), find_baseline, CFG["linux_only_skip"])


def rejudge(run_id, post=True):
    out_dir = os.path.join(PUBLISH, "runs", run_id)
    rec = json.load(open(os.path.join(out_dir, "run.json")))
    if rec.get("cancelled"):
        return
    for st in rec["steps"]:
        if st["result"] == "fail-on-main":
            st["result"] = "fail"
    judge(rec)
    with open(os.path.join(out_dir, "run.json"), "w") as f:
        json.dump(rec, f, indent=1)
    write_run_page(rec, out_dir)
    publish(out_dir)
    url = f"{PUBLIC_URL}/runs/{run_id}/"
    old = results().get(rec["sha"], {})
    if old.get("run") == run_id:
        record(rec["sha"], dict(old, state=rec["state"], summary=rec["summary"]))
    if post:
        post_status(rec["sha"], rec["state"], rec["summary"], url)
    log(f"{rec['sha'][:8]} rejudged: {rec['state']} - {rec['summary']} (baseline: {rec.get('baseline')})")


# ---------------------------------------------------------------- pages
def write_run_page(rec, out_dir):
    with open(os.path.join(out_dir, "index.html"), "w") as f:
        f.write(run_pages.run_page(rec, OWNER_REPO))
    with open(os.path.join(out_dir, "summary.txt"), "w") as f:
        f.write(run_pages.run_summary(rec))


def all_runs():
    d = os.path.join(PUBLISH, "runs")
    return sorted(os.listdir(d), reverse=True) if os.path.isdir(d) else []


def write_index():
    runs = []
    for rid in all_runs()[:KEEP_RUNS]:
        try:
            runs.append((rid, json.load(open(os.path.join(PUBLISH, "runs", rid, "run.json")))))
        except (OSError, ValueError):
            continue
    with open(os.path.join(PUBLISH, "runs.html"), "w") as f:
        f.write(run_pages.index_page(runs, KEEP_RUNS))


def alert(msg):
    with open(os.path.join(STATE, "ALERT"), "w") as f:
        f.write(dt.datetime.now(dt.timezone.utc).replace(tzinfo=None).isoformat(timespec="seconds") + "Z " + msg + "\n")
    if not CFG["status_page"]:
        return
    try:
        write_status_page()
    except Exception as e:
        log("status page:", e)


def clear_alert():
    try:
        os.remove(os.path.join(STATE, "ALERT"))
    except OSError:
        pass


def write_status_page():
    import status_page
    status_page.write(sys.modules[__name__])


def rotate():
    po = os.path.join(STATE, "poller.out")
    try:
        if os.path.getsize(po) > 5_000_000:
            tail = open(po, "rb").read()[-1_000_000:]
            open(po, "wb").write(tail)
    except OSError:
        pass
    runs = all_runs()
    for rid in runs:  # a run killed half-way (poller restarted) has no run.json; only called with the run lock held
        if "-build-" in rid:
            continue  # a build's directory has no run.json until it ends; builds.py holds its own lock
        if not os.path.exists(os.path.join(PUBLISH, "runs", rid, "run.json")):
            shutil.rmtree(os.path.join(PUBLISH, "runs", rid), ignore_errors=True)
    runs = all_runs()
    for rid in runs[KEEP_RUNS:]:
        shutil.rmtree(os.path.join(PUBLISH, "runs", rid), ignore_errors=True)
    for rid in runs[KEEP_PLAIN:KEEP_RUNS]:
        sd = os.path.join(PUBLISH, "runs", rid, "steps")
        if not os.path.isdir(sd):
            continue
        for f in os.listdir(sd):
            if f.endswith(".txt"):
                p = os.path.join(sd, f)
                with open(p, "rb") as i, gzip.open(p + ".gz", "wb") as o:
                    shutil.copyfileobj(i, o)
                os.remove(p)
                # links in the run page still say NN.txt: point them at the .gz
        idx = os.path.join(PUBLISH, "runs", rid, "index.html")
        try:
            t = open(idx).read()
            t2 = re.sub(r"href='steps/(\d\d)\.txt'", r"href='steps/\1.txt.gz'", t)
            if t2 != t:
                open(idx, "w").write(t2)
        except OSError:
            pass


# ---------------------------------------------------------------- poller
def fetch():
    # --update-head-ok: without it git refuses the whole fetch while any worktree of the mirror has one of the fetched
    # branches checked out, and no new commit is seen until that worktree is gone (30 Dec 2026: four hours)
    git("fetch", "-q", "--prune", "--update-head-ok", "origin")


def plan():
    """What to test now: main's newest head, then open PRs: merge trains first, then ready ones before drafts,
    then whichever has waited longest; after a main run one PR goes first."""
    fetch()
    res = results()
    queue = []
    main = git("rev-parse", "main")
    if main not in res:
        queue.append({"sha": main, "pr": None, "ref": "main", "title": git("log", "-1", "--format=%s", main)})
    # main commits between the last tested main head and this one are superseded
    tested_mains = [s for s, v in res.items() if v.get("ref") == "main" and v.get("run")]
    if tested_mains:
        last = max(tested_mains, key=lambda s: res[s]["time"])
        try:
            skipped = git("rev-list", "--first-parent", f"{last}..{main}").split()[1:]
        except Exception:
            skipped = []
        for s in skipped:
            if s not in res:
                record(s, {"state": "superseded", "superseded": True, "ref": "main", "summary": f"superseded by {main[:8]}",
                           "time": dt.datetime.now(dt.timezone.utc).replace(tzinfo=None).isoformat(timespec="seconds") + "Z"})
    # merge trains (one CI run for a batch of PRs, title "MERGE TRAIN ...") go before single PRs; then ready PRs, which
    # someone waits to merge, before drafts; then the head that has waited longest (first seen by this poller, then
    # GitHub's updated_at), so PRs pushed often cannot starve older ones
    prs = open_prs()
    now = dt.datetime.now(dt.timezone.utc).replace(tzinfo=None).isoformat(timespec="seconds") + "Z"
    old_seen = load("queue-seen.json", {})
    seen = {p["head"]["sha"]: old_seen.get(p["head"]["sha"], now) for p in prs}
    save("queue-seen.json", seen)
    prs.sort(key=lambda p: (not p["title"].startswith("MERGE TRAIN"), bool(p.get("draft")), seen[p["head"]["sha"]], p["updated_at"]))
    save("prs.json", [{"number": p["number"], "sha": p["head"]["sha"], "title": p["title"], "updated": p["updated_at"],
                       "branch": p["head"]["ref"], "draft": p.get("draft")} for p in prs])
    drafts = {}
    for p in prs:
        sha = p["head"]["sha"]
        if p["head"]["repo"] is None or p["head"]["repo"]["full_name"] != OWNER_REPO:
            continue  # forks: not run (different trust)
        if CFG.get("skip_drafts") and p.get("draft") and DRAFT_LABEL not in [l.get("name") for l in p.get("labels") or []]:
            drafts[sha] = p["number"]
            continue  # the mini's check is ~50 min and serial: a draft waits until it is ready (or labelled)
        if sha not in res:
            queue.append({"sha": sha, "pr": p["number"], "ref": p["head"]["ref"], "title": p["title"]})
    # fairness: when the newest finished run was a main head and a PR is waiting, that PR goes first;
    # main and PRs then alternate, so PRs are still tested on a slow host while main moves every few minutes
    done = [v for v in res.values() if v.get("run") and v.get("time")]
    if len(queue) > 1 and queue[0]["ref"] == "main" and done and max(done, key=lambda v: v["time"]).get("ref") == "main":
        queue.insert(0, queue.pop(1))
    save("drafts.json", drafts)
    return queue


def poll(once=False):
    lockf = open(os.path.join(STATE, "poller.lock"), "w")
    try:
        fcntl.flock(lockf, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        log("another scion-ci poller is running; exiting")
        return
    if not once and CFG["announce"]:
        threading.Thread(target=announce.loop, args=(ME,), daemon=True).start()
    while True:
        t0 = time.time()
        try:
            with STATE_LOCK:
                q = plan()
            if q:
                log("queue:", ", ".join((f"#{x['pr']}" if x["pr"] else "main") + ":" + x["sha"][:8] for x in q))
                item = claimrun.pick(ME, q)  # one run per pass: the plan is recomputed afterwards, so moved PR heads drop out
                # None: nothing for this runner now (claims: the other runner has it, or this host is not ready)
                rec = item and run_commit(item["sha"], pr=item["pr"], ref=item["ref"] if not item["pr"] else None,
                                          title=item["title"])
                if rec is not None and item and q[1:]:
                    continue  # straight on to the next, re-planned (main first if it moved)
                # None = refused (disk), lost or left (claims): wait for the next pass instead of retrying at once
            if CFG["status_page"]:
                write_index()
                write_status_page()
        except Exception as e:
            log("poll error:", repr(e)[:300])
        if once:
            return
        time.sleep(max(5, POLL_EVERY - (time.time() - t0)))


def builds_loop(once=False):
    """The mini's build jobs, in their own process so the checks never wait for a build."""
    import builds
    lockf = open(os.path.join(STATE, "builds.lock"), "w")
    try:
        fcntl.flock(lockf, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        log("another scion-ci builds loop is running; exiting")
        return
    while True:
        try:
            main_sha = git("rev-parse", "main")  # the checks poller fetches every 2 minutes
            builds.run_pending(sys.modules[__name__], main_sha)
        except Exception as e:
            import traceback
            log("builds error:", repr(e)[:300], traceback.format_exc()[-1200:])
        if once:
            return
        time.sleep(POLL_EVERY)


def main():
    ap = argparse.ArgumentParser()
    sp = ap.add_subparsers(dest="cmd", required=True)
    p = sp.add_parser("poll")
    p.add_argument("--once", action="store_true")
    r = sp.add_parser("run")
    r.add_argument("sha")
    r.add_argument("--pr", type=int)
    r.add_argument("--ref")
    r.add_argument("--no-post", action="store_true")
    sp.add_parser("page")
    sp.add_parser("rotate")
    j = sp.add_parser("rejudge")  # judge a finished run again (baseline rule or known-failures changed) and re-post
    j.add_argument("run_id")
    j.add_argument("--no-post", action="store_true")
    b = sp.add_parser("builds")
    b.add_argument("--once", action="store_true")
    a = ap.parse_args()
    os.makedirs(STATE, exist_ok=True)
    os.makedirs(CACHE, exist_ok=True)
    os.makedirs(os.path.join(PUBLISH, "runs"), exist_ok=True)
    if a.cmd == "poll":
        poll(a.once)
    elif a.cmd == "run":
        fetch()
        sha = git("rev-parse", a.sha)
        title = None
        if a.pr:
            try:
                title = api("GET", f"/repos/{OWNER_REPO}/pulls/{a.pr}")["title"]
            except Exception:
                pass
        ref = a.ref or (None if a.pr else ("main" if sha == git("rev-parse", "main") else "manual"))
        rec = run_commit(sha, pr=a.pr, ref=ref, post=not a.no_post, title=title)
        sys.exit(0 if rec and rec["state"] == "success" else 1)
    elif a.cmd == "page":
        write_status_page()
    elif a.cmd == "builds":
        builds_loop(a.once)
    elif a.cmd == "rotate":
        rotate()
    elif a.cmd == "rejudge":
        rejudge(a.run_id, post=not a.no_post)


if __name__ == "__main__":
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    main()
