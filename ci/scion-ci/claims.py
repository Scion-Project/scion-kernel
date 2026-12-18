"""Two runners, one commit-status context: who runs a head is decided by GitHub's own commit statuses.

A runner that starts a head posts `pending "running check.yml (...) [<runner>]"` (its claim) and posts it again every
HEARTBEAT seconds while the run lasts. A claim is fresh for CLAIM_TTL seconds after its last post. A runner that gives a
head back (on battery, paused, low disk) posts `pending "released [<runner>]: <why>"`.

Reading a head's statuses (newest first, one context) gives one of:
  ("final", status)     a result is there (success / failure, or an error that is not a refusal): never run it again
  ("claimed", runner)   a runner holds a fresh claim; with several, the one whose claim is oldest (both runners
                        compute the same winner from the same list, so a race is settled without a lock)
  ("free", None)        nobody: no claim, or only stale or released ones

Pure functions: scion_ci.py fetches the statuses and posts. pmset's battery line is parsed here too (the MacBook's
guard: run on AC power only, with enough charge)."""
import datetime as dt
import re

HEARTBEAT = 180
CLAIM_TTL = 12 * 60
STANDBY_GRACE = 6 * 60     # the standby runner (the mini) leaves a free head this long to the other runner

CLAIM_PREFIX = "running check.yml"
RELEASE_PREFIX = "released ["
NOT_FINAL_ERRORS = ("CI host:", "not tested", "not run on", RELEASE_PREFIX)
TAG = re.compile(r"\[([A-Za-z0-9_.-]+)\]")


def claim_text(what, runner):
    return f"{CLAIM_PREFIX} ({what}) [{runner}]"


def release_text(runner, why):
    return f"{RELEASE_PREFIX}{runner}]: {why}"


def _when(s):
    return dt.datetime.strptime(s["created_at"], "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=dt.timezone.utc).timestamp()


def is_final(s):
    if s["state"] in ("success", "failure"):
        return True
    return s["state"] == "error" and not (s.get("description") or "").startswith(NOT_FINAL_ERRORS)


def runner_of(s):
    d = s.get("description") or ""
    if not (d.startswith(CLAIM_PREFIX) or d.startswith(RELEASE_PREFIX)):
        return None
    m = TAG.search(d)
    return m.group(1) if m else None


def claims(statuses, now):
    """runner -> (first, last): the times of its oldest and newest claim since the newest final status and since its own
    newest release, for runners whose newest claim is fresh. statuses: one context's, newest first."""
    out, released = {}, set()
    for s in statuses:
        if is_final(s):
            break  # older statuses belong to an earlier run of this head
        r = runner_of(s)
        if r is None or r in released:
            continue
        if (s.get("description") or "").startswith(RELEASE_PREFIX):
            released.add(r)
            continue
        t = _when(s)
        first, last = out.get(r, (t, t))
        out[r] = (min(first, t), max(last, t))
    return {r: v for r, v in out.items() if now - v[1] < CLAIM_TTL}


def classify(statuses, now):
    if statuses and is_final(statuses[0]):
        return "final", statuses[0]
    fresh = claims(statuses, now)
    if not fresh:
        return "free", None
    return "claimed", min(fresh, key=lambda r: (fresh[r][0], r))


def battery(pmset_out):
    """(on_ac, percent) from `pmset -g batt`; (True, 100) on a machine without a battery."""
    on_ac = "AC Power" in pmset_out.splitlines()[0] if pmset_out else True
    m = re.search(r"(\d+)%", pmset_out or "")
    return on_ac, int(m.group(1)) if m else 100


def host_guard(pmset_out, min_pct, ac_only, paused):
    """(ok, why): may this host run a check now?"""
    if paused:
        return False, "paused"
    on_ac, pct = battery(pmset_out)
    if ac_only and not on_ac:
        return False, f"on battery ({pct}%)"
    if pct < min_pct:
        return False, f"battery {pct}% < {min_pct}%"
    return True, f"{'AC' if on_ac else 'battery'} {pct}%"
