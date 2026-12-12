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
import hashlib
import html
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
POLL_EVERY = 120
STEP_TIMEOUT = 20 * 60
STEP_TIMEOUT_LONG = 75 * 60             # steps that may build the pinned Mesa
LONG_STEPS = ("mali-metal-test.sh", "mali-metal-tables-test.sh", "bifrost-check.sh")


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


# ---------------------------------------------------------------- disk
def du(path):
    total = 0
    for root, dirs, files in os.walk(path):
        for f in files:
            try:
                total += os.lstat(os.path.join(root, f)).st_blocks * 512
            except OSError:
                pass
    return total


def disk_report():
    free = shutil.disk_usage(HOME).free
    used = du(HOME) + du(PUBLISH)
    return free, used


def gib(n):
    return f"{n / 1024**3:.2f} GiB"


def disk_ok(min_free=None):
    """(ok, why). min_free: the floor for this job (default MIN_FREE, a check run's; the builds pass BUILD_MIN_FREE).
    The numbers in the reason are the ones compared (they were once a fixed "1.5 GB" whatever the host's floor was)."""
    need = MIN_FREE if min_free is None else min_free
    free, used = disk_report()
    if free < need:
        return False, f"host disk low: {gib(free)} free, this job needs {gib(need)}"
    if used > CAP_TOTAL:
        return False, f"scion-ci over its cap: uses {gib(used)}, cap {gib(CAP_TOTAL)}"
    return True, f"{gib(free)} free, scion-ci uses {used/1024**2:.0f} MiB"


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
    """Lines: `<substring of the step name> :: <reason>`."""
    out = []
    try:
        for line in open(path or KNOWN, encoding="utf-8"):
            line = line.strip()
            if line and not line.startswith("#") and "::" in line:
                m, reason = line.split("::", 1)
                out.append((m.strip(), reason.strip()))
    except OSError:
        pass
    return out


def known_reason(name, kf):
    for m, reason in kf:
        if m and m in name:
            return reason
    return None


# ---------------------------------------------------------------- workflow
def parse_steps(path):
    import yaml
    with open(path, encoding="utf-8") as f:
        wf = yaml.safe_load(f)
    steps = []
    for job_name, job in (wf.get("jobs") or {}).items():
        for i, s in enumerate(job.get("steps") or []):
            if "run" not in s:
                continue
            name = s.get("name") or s["run"].strip().splitlines()[0]
            env = {}
            for k, v in (s.get("env") or {}).items():
                # ${{ secrets.X }} and every other expression become empty: steps never see a secret
                env[k] = re.sub(r"\$\{\{.*?\}\}", "", str(v))
            steps.append({"name": str(name), "run": s["run"], "env": env, "job": job_name})
    return steps


def mesa_key(work):
    pin = os.path.join(work, "tools/ios27/metal/mk-panvk27.sh")
    h = hashlib.sha256()
    try:
        txt = open(pin, encoding="utf-8").read()
    except OSError:
        return None
    m = re.search(r"^MESA_SHA256=([0-9a-f]+)$", txt, re.M)
    pm = re.search(r'^PATCHES="(.*?)"', txt, re.M | re.S)
    if not m or not pm:
        return None
    h.update(m.group(1).encode())
    for p in pm.group(1).split():
        h.update(p.encode())
        try:
            h.update(open(os.path.join(work, "tools/ios27/mesa-ios", p + ".patch"), "rb").read())
        except OSError:
            pass
    for extra in ("tools/mesa/air-frontend.patch", "mali-metal/tools/mesa-host.sh"):
        try:
            h.update(open(os.path.join(work, extra), "rb").read())
        except OSError:
            pass
    return h.hexdigest()[:16]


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
        "MAKEFLAGS": "-j4",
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


def fmt_dur(s):
    s = int(s)
    return f"{s // 60}m{s % 60:02d}s"


def run_commit(sha, pr=None, ref=None, post=True, title=None):
    """Run check.yml's steps on SHA (one run at a time on this host: waits for a running one). Returns the run record."""
    with open(os.path.join(STATE, "run.lock"), "w") as lockf:
        fcntl.flock(lockf, fcntl.LOCK_EX)
        RUNNING["sha"] = sha
        try:
            return _run_commit(sha, pr, ref, post, title)
        finally:
            RUNNING["sha"] = None


RUNNING = {"sha": None}  # the head being run now: its own "running" status is not overwritten by "queued"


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
    if post:
        post_status(sha, "pending", f"running check.yml ({kind})", url)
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
    if CFG["linux_only_skip"]:
        hs = hs + [(m, "linux-only: run by the VPS runner (scion-ci/check-linux)") for m, _ in lo]
    rec = {"id": run_id, "sha": sha, "pr": pr, "ref": ref or ("main" if not pr else None), "title": title,
           "started": dt.datetime.now(dt.timezone.utc).replace(tzinfo=None).isoformat(timespec="seconds") + "Z", "steps": [], "url": url,
           "mesa_key": key, "runner": CFG["name"], "context": CONTEXT}
    cancelled = False
    last_check = time.time()
    for i, st in enumerate(steps, 1):
        if pr and time.time() - last_check > 60:
            last_check = time.time()
            if not head_still(pr, sha):
                cancelled = True
                break
        if CFG["role"] == "linux-only" and not known_reason(st["name"], lo):
            continue  # this runner runs only the steps that need Linux; the mini runs the rest
        skip = known_reason(st["name"], hs)
        if skip:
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
            try:
                rc = p.wait(timeout=STEP_TIMEOUT_LONG if long else STEP_TIMEOUT)
            except subprocess.TimeoutExpired:
                timed_out = True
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
        if rc == 0:
            result = "pass"
        elif reason:
            result = "known"
        else:
            result = "fail"
        # a step the CI could not do on this host says so and is not failed (none today; kept for the rule)
        rec["steps"].append({"n": i, "name": st["name"], "result": result, "rc": rc, "secs": round(dur, 1),
                             "timeout": timed_out, "known_reason": reason,
                             "tail": "\n".join(text.rstrip().splitlines()[-25:]) if result != "pass" else ""})
        log(f"  [{i:02d}/{len(steps)}] {result:5s} {fmt_dur(dur)} {st['name'][:90]}")
    shutil.rmtree(tmp, ignore_errors=True)
    # give the space back now (xnu-src alone is ~360 MB): the host is short of disk between runs too
    sh("git", "-C", WORK, "clean", "-q", "-xffd", check=False)
    rec["secs"] = round(time.time() - started, 1)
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
    """The mini pushes each run to the VPS (write-only rsync into ~/private/scion-ci/runs)."""
    if not CFG["publish_rsync"]:
        return
    ssh = (f"ssh -i {os.path.expanduser(CFG['publish_ssh_key'])} -o IdentitiesOnly=yes -o BatchMode=yes "
           f"-o ConnectTimeout=20")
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


def judge(rec):
    steps = rec["steps"]
    n = {k: sum(1 for s in steps if s["result"] == k) for k in ("pass", "fail", "known", "skip")}
    rec["counts"] = n
    dur = fmt_dur(rec["secs"])
    if rec.get("cancelled"):
        rec["state"] = "error"
        rec["summary"] = f"superseded: PR head moved after {len(steps)} steps ({dur})"
        return
    if not steps:
        rec["state"] = "error"
        rec["summary"] = "no check.yml steps found"
        return
    stale = [s["name"] for s in steps if s["result"] == "pass" and s.get("known_reason") is None
             and known_reason(s["name"], known_failures())]
    rec["stale_known"] = stale
    failed = [s for s in steps if s["result"] == "fail"]
    if rec.get("pr") or rec.get("ref") not in (None, "main"):  # PRs and other branches: judged against a baseline
        mb, base_run, how = baseline_for(rec)
        rec["baseline"] = {"sha": mb, "run": base_run, "how": how}
        base = run_steps_by_name(base_run) if base_run else None
        regress, preexisting = [], []
        for s in failed:
            if base is None or base.get(s["name"]) in ("pass", None):
                regress.append(s)  # passes on the baseline, or a new step / no baseline: the PR's own
            else:
                preexisting.append(s)
                s["result"] = "fail-on-main"
        rec["regressions"] = [s["name"] for s in regress]
        rec["preexisting"] = [s["name"] for s in preexisting]
        n["fail"] = len(regress)
        n["fail-on-main"] = len(preexisting)
        failed = regress
    rec["state"] = "failure" if failed else "success"
    parts = [f"{n['pass']} passed", f"{n['known']} known", f"{len(failed)} failed"]
    if n.get("skip"):
        parts.append(f"{n['skip']} skipped (linux-only)" if CFG["linux_only_skip"] else f"{n['skip']} skipped")
    if n.get("fail-on-main"):
        parts.append(f"{n['fail-on-main']} also failing on main")
    summary = ", ".join(parts) + f" ({dur})"
    if failed:
        summary = f"FAILED: {failed[0]['name'][:60]}; " + summary
    rec["summary"] = summary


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
CSS = """body{font:14px/1.45 system-ui,sans-serif;margin:2em;max-width:1200px;color:#222}
table{border-collapse:collapse;width:100%}td,th{border:1px solid #ddd;padding:3px 6px;text-align:left;vertical-align:top}
th{background:#f4f4f4}.pass,.success,.passed{color:#176f2c;font-weight:600}.fail,.failure,.failed,.FAILED{color:#b00020;font-weight:700}
.known,.partial,.pending,.fail-on-main{color:#a15c00;font-weight:600}.skip,.untested,.superseded,.error{color:#666}
pre{background:#f7f7f7;padding:8px;overflow:auto;font-size:12px}code{font-size:12px}.alert{background:#fde;padding:8px;border:1px solid #b00020}"""


def esc(s):
    return html.escape(str(s if s is not None else ""))


def write_run_page(rec, out_dir):
    rows = []
    for s in rec["steps"]:
        rows.append(f"<tr><td>{s['n']}</td><td class='{s['result']}'>{s['result']}</td><td>{fmt_dur(s['secs'])}</td>"
                    f"<td><a href='steps/{s['n']:02d}.txt'>{esc(s['name'])}</a>"
                    + (f"<br><i>known: {esc(s['known_reason'])}</i>" if s.get("known_reason") else "")
                    + (f"<pre>{esc(s['tail'])}</pre>" if s.get("tail") and s["result"] == "fail" else "") + "</td></tr>")
    base = rec.get("baseline") or {}
    extra = ""
    if rec.get("baseline"):
        extra = (f"<p>Judged against {esc(base.get('how'))}: run <a href='../{esc(base.get('run'))}/'>{esc(base.get('run'))}</a>."
                 f" Regressions: {esc(', '.join(rec.get('regressions') or []) or 'none')}."
                 f" Failing here and on the baseline (not blocking): {esc(', '.join(rec.get('preexisting') or []) or 'none')}.</p>")
    if rec.get("stale_known"):
        extra += f"<p class='known'>Known-failure entries that now pass (remove them from known-failures): {esc(', '.join(rec['stale_known']))}</p>"
    page = (f"<!doctype html><meta charset=utf-8><title>scion-ci {esc(rec['id'])}</title><style>{CSS}</style>"
            f"<p><a href='../../'>scion-ci</a></p><h1 class='{rec['state']}'>{esc(rec['state'])}: {esc(rec['summary'])}</h1>"
            f"<p>commit <a href='https://github.com/{OWNER_REPO}/commit/{rec['sha']}'><code>{rec['sha']}</code></a>"
            + (f" &middot; <a href='https://github.com/{OWNER_REPO}/pull/{rec['pr']}'>PR #{rec['pr']}</a> {esc(rec.get('title'))}" if rec.get('pr') else f" &middot; {esc(rec.get('ref'))}")
            + f" &middot; started {esc(rec['started'])} &middot; {fmt_dur(rec['secs'])} &middot; Mesa cache key {esc(rec.get('mesa_key'))}</p>"
            f"{extra}<table><tr><th>#</th><th>result</th><th>time</th><th>step (click for log)</th></tr>{''.join(rows)}</table>")
    with open(os.path.join(out_dir, "index.html"), "w") as f:
        f.write(page)
    with open(os.path.join(out_dir, "summary.txt"), "w") as f:
        f.write(f"{rec['state']}: {rec['summary']}\ncommit {rec['sha']}\n")
        for s in rec["steps"]:
            f.write(f"{s['n']:3d} {s['result']:12s} {fmt_dur(s['secs']):>7s}  {s['name']}\n")


def all_runs():
    d = os.path.join(PUBLISH, "runs")
    return sorted(os.listdir(d), reverse=True) if os.path.isdir(d) else []


def write_index():
    rows = []
    for rid in all_runs()[:KEEP_RUNS]:
        try:
            r = json.load(open(os.path.join(PUBLISH, "runs", rid, "run.json")))
        except (OSError, ValueError):
            continue
        what = f"PR #{r['pr']} {esc((r.get('title') or '')[:60])}" if r.get("pr") else esc(r.get("ref"))
        rows.append(f"<tr><td><a href='runs/{rid}/'>{rid}</a></td><td>{what}</td><td><code>{r['sha'][:10]}</code></td>"
                    f"<td class='{r['state']}'>{esc(r['state'])}</td><td>{esc(r['summary'])}</td></tr>")
    page = (f"<!doctype html><meta charset=utf-8><title>scion-ci runs</title><style>{CSS}</style>"
            f"<h1>scion-ci: runs</h1><p><a href='./'>status page</a> &middot; newest first, last {KEEP_RUNS} kept</p>"
            f"<table><tr><th>run</th><th>what</th><th>commit</th><th>state</th><th>summary</th></tr>{''.join(rows)}</table>")
    with open(os.path.join(PUBLISH, "runs.html"), "w") as f:
        f.write(page)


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
    git("fetch", "-q", "--prune", "origin")


def plan():
    """What to test now: main's newest head, then open PRs: merge trains first, then by update time (newest first);
    after a main run one PR goes first."""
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
    # merge trains (one CI run for a batch of PRs, title "MERGE TRAIN ...") go before single PRs
    prs = sorted(open_prs(), key=lambda p: (p["title"].startswith("MERGE TRAIN"), p["updated_at"]), reverse=True)
    save("prs.json", [{"number": p["number"], "sha": p["head"]["sha"], "title": p["title"], "updated": p["updated_at"],
                       "branch": p["head"]["ref"], "draft": p.get("draft")} for p in prs])
    for p in prs:
        sha = p["head"]["sha"]
        if p["head"]["repo"] is None or p["head"]["repo"]["full_name"] != OWNER_REPO:
            continue  # forks: not run (different trust)
        if sha not in res:
            queue.append({"sha": sha, "pr": p["number"], "ref": p["head"]["ref"], "title": p["title"]})
    # fairness: when the newest finished run was a main head and a PR is waiting, that PR goes first;
    # main and PRs then alternate, so PRs are still tested on a slow host while main moves every few minutes
    done = [v for v in res.values() if v.get("run") and v.get("time")]
    if len(queue) > 1 and queue[0]["ref"] == "main" and done and max(done, key=lambda v: v["time"]).get("ref") == "main":
        queue.insert(0, queue.pop(1))
    return queue


def announce_loop():
    """Every 2 minutes, even while a long run holds the loop: post "pending" on each newly queued head, so agents
    see at once that a result is coming, and close the pending of a head that left the queue untested."""
    path = os.path.join(STATE, "announced.json")
    while True:
        try:
            with STATE_LOCK:
                q = plan()
                res = results()
            ann = load("announced.json", {})
            queued = {x["sha"] for x in q}
            for n, x in enumerate(q):
                if x["sha"] == RUNNING["sha"]:
                    ann[x["sha"]] = x["pr"] or "main"
                elif x["sha"] not in ann:
                    post_status(x["sha"], "pending", f"queued, {n} ahead (scion-ci {CFG['name']})", PUBLIC_URL + "/")
                    ann[x["sha"]] = x["pr"] or "main"
            for sha in [s for s in ann if s not in queued]:
                r = res.get(sha)
                if r and r.get("superseded"):
                    post_status(sha, "error", f"not tested: {r.get('summary', 'superseded')}", PUBLIC_URL + "/")
                elif not r:
                    post_status(sha, "error", "not tested: the PR head moved on (or the PR closed)", PUBLIC_URL + "/")
                del ann[sha]  # a tested head got its result from the run itself
            tmp = path + ".tmp"
            json.dump(ann, open(tmp, "w"))
            os.replace(tmp, path)
        except Exception as e:
            log("announce error:", repr(e)[:300])
        time.sleep(POLL_EVERY)


def poll(once=False):
    lockf = open(os.path.join(STATE, "poller.lock"), "w")
    try:
        fcntl.flock(lockf, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        log("another scion-ci poller is running; exiting")
        return
    if not once:
        threading.Thread(target=announce_loop, daemon=True).start()
    while True:
        t0 = time.time()
        try:
            with STATE_LOCK:
                q = plan()
            if q:
                log("queue:", ", ".join((f"#{x['pr']}" if x["pr"] else "main") + ":" + x["sha"][:8] for x in q))
                item = q[0]  # one run per pass: the plan is recomputed afterwards, so moved PR heads drop out
                rec = run_commit(item["sha"], pr=item["pr"], ref=item["ref"] if not item["pr"] else None, title=item["title"])
                if rec is not None and q[1:]:
                    continue  # straight on to the next, re-planned (main first if it moved)
                # None = refused (disk): wait for the next pass instead of retrying at once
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
