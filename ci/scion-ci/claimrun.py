"""scion_ci's side of the claims (claims.py): reading a head's statuses from GitHub, the claim a run holds and its
heartbeat, the laptop's guard, and which queued head this runner takes. `ci` is the scion_ci module (as for builds.py).

  pick(ci, q)                      the head to run now, or None
  start(ci, sha, kind, url)        after the claim is posted: None if the race was lost, else a handle for finish()
  finish(ci, handle, sha)          after the steps: True when the run was left (its result is not this runner's to post)
"""
import os
import shutil
import subprocess
import threading
import time

import claims

CLAIM_SETTLE = 5      # seconds between posting a claim and reading who won
GUARD_EVERY = 10      # seconds between the host guard's looks while a run holds a claim
MID_RUN_MIN_FREE = 2  # GiB: during a run (whose own worktree is on the disk) the head is given back below this


def context_statuses(ci, sha):
    """This context's statuses on SHA, newest first (GitHub lists a commit's statuses newest first)."""
    return [s for s in ci.api("GET", f"/repos/{ci.OWNER_REPO}/commits/{sha}/statuses?per_page=100") or []
            if s.get("context") == ci.CONTEXT]


def head_state(ci, sha):
    return claims.classify(context_statuses(ci, sha), time.time())


def pmset():
    try:
        return subprocess.run(["pmset", "-g", "batt"], capture_output=True, text=True, timeout=20).stdout
    except (OSError, subprocess.SubprocessError):
        return ""


def host_ready(ci, disk=True):
    """(ok, why): before a run the disk floor and cap; during one only a hard free-space floor (the run's own worktree
    counts against the cap). On a laptop (host_guard) also AC power, charge and the PAUSE file."""
    g = ci.CFG["host_guard"]
    if disk:
        ok, why = ci.disk_ok()
    else:  # only the free space (statfs; no walk of the worktree every few seconds)
        free = shutil.disk_usage(ci.HOME).free
        ok, why = (not g or free >= MID_RUN_MIN_FREE * 1024**3), f"host disk low: {free / 1024**3:.2f} GiB free"
    if not ok:
        return ok, why
    if not g:
        return True, why
    return claims.host_guard(pmset(), g.get("min_battery_pct", 0), g.get("ac_only", False),
                             os.path.exists(os.path.join(ci.HOME, "PAUSE")))


def watch(ci, sha, kind, url, done):
    """While a run holds a claim: re-post it every HEARTBEAT seconds (with the step); stop the run when the other runner
    holds the head (it took over after this host slept or was offline), or when this host must give it back."""
    last_post = time.time()
    while not done.wait(GUARD_EVERY):
        try:
            ok, why = host_ready(ci, disk=False)
            if not ok:
                ci.RUNNING["abort"] = ("release", why)
                return
            if time.time() - last_post < claims.HEARTBEAT:
                continue
            state, who = head_state(ci, sha)  # read before posting: a host back from sleep must not re-claim a taken head
            if state == "claimed" and who != ci.CFG["name"]:
                ci.RUNNING["abort"] = ("takeover", f"by {who}")
                return
            if state == "final":
                ci.RUNNING["abort"] = ("takeover", "a result is already posted")
                return
            ci.post_status(sha, "pending", claims.claim_text(ci.RUNNING["what"] or kind, ci.CFG["name"]), url)
            last_post = time.time()
        except Exception as e:  # offline: keep running; the claim goes stale and the other runner may take it
            ci.log("claim watch:", repr(e)[:200])


def caffeinate(ci):
    """caffeinate -i (idle sleep only; a closed lid still sleeps) for this process's life, when configured and on AC."""
    if not ci.CFG["caffeinate"] or not claims.battery(pmset())[0]:
        return None
    try:
        return subprocess.Popen(["caffeinate", "-i", "-w", str(os.getpid())])
    except OSError:
        return None


def start(ci, sha, kind, url):
    """The claim is posted: settle a race (the earliest claim wins), then heartbeat it while the steps run."""
    time.sleep(CLAIM_SETTLE)
    state, who = head_state(ci, sha)
    if state != "claimed" or who != ci.CFG["name"]:
        ci.log(f"{sha[:8]}: claim lost to {who if state == 'claimed' else state}; leaving it")
        if state == "claimed":  # withdraw this runner's claim so the head shows the winner's
            ci.post_status(sha, "pending", claims.release_text(ci.CFG["name"], f"{who} has it"), url)
        return None
    done = threading.Event()
    threading.Thread(target=watch, args=(ci, sha, kind, url, done), daemon=True).start()
    return {"done": done, "caff": caffeinate(ci), "kind": kind}


def finish(ci, handle, sha):
    handle["done"].set()
    if handle["caff"]:
        handle["caff"].terminate()
    abort = ci.RUNNING["abort"]
    if not abort:
        return False
    if abort[0] == "release":
        ci.post_status(sha, "pending", claims.release_text(ci.CFG["name"], abort[1]), ci.PUBLIC_URL + "/")
    ci.log(f"{sha[:8]} ({handle['kind']}): left - {abort[0]} {abort[1]}")
    return True


def record_foreign(ci, item, status):
    """A head the other runner has a result for: recorded so that this runner does not run it again."""
    ci.record(item["sha"], {"state": status["state"], "summary": status.get("description") or "", "pr": item["pr"],
                            "ref": item["ref"], "time": status["created_at"], "url": status.get("target_url"),
                            "foreign": True})


def pick(ci, q):
    """The head this runner runs now, or None. Without claims: the queue's first. With claims: the first head that has
    no result and no fresh claim of the other runner; the standby runner takes one only when the other runner holds
    no claim at all and the head has waited STANDBY_GRACE in this runner's queue."""
    if not ci.CFG["claims"]:
        return q[0]
    ok, why = host_ready(ci)
    if not ok:
        if ci.load("not-ready.json", None) != why:
            ci.log("not taking a head:", why)
            ci.save("not-ready.json", why)
        return None
    ci.save("not-ready.json", None)
    now = time.time()
    seen = ci.load("first-seen.json", {})
    seen = {x["sha"]: seen.get(x["sha"], now) for x in q}
    ci.save("first-seen.json", seen)
    standby = ci.CFG["standby"]
    chosen = None
    for x in q:
        state, who = head_state(ci, x["sha"])
        if state == "final":
            record_foreign(ci, x, who)
            continue
        if state == "claimed" and who != ci.CFG["name"]:
            if standby:
                return None  # the other runner is up and working through the queue
            continue
        if chosen is None and (state == "claimed" or not standby or now - seen[x["sha"]] >= claims.STANDBY_GRACE):
            chosen = x  # (a claim of this runner's own: left by a poller of this host that died; take it again)
            if not standby:
                return chosen
    return chosen


def busy_elsewhere(ci, sha):
    """For the announcer: the other runner has this head (or its result is there), so no 'queued' / 'not tested'."""
    return ci.CFG["claims"] and head_state(ci, sha)[0] != "free"
