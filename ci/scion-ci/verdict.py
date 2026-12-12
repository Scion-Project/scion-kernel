# SPDX-License-Identifier: MIT-0
"""verdict.py : a run's state and one-line summary from its steps. No state, no git, no network (scion-ci-test.py).

main is judged on its own steps. A pull request (or any other branch) is judged against a baseline run: a step that
fails here and does not pass there is "fail-on-main" and does not block; a step that fails here and passes there, or
is not in the baseline at all (a new step, or no baseline), is the pull request's own failure.
"""
from workflow import known_reason


def fmt_dur(s):
    s = int(s)
    return f"{s // 60}m{s % 60:02d}s"


def judge(rec, known, find_baseline=None, linux_only_skip=False):
    """Fill rec's counts, state, summary (and baseline, regressions, preexisting, stale_known) from rec["steps"].
    known: the known-failures rules. find_baseline(rec) -> (sha, run id, how it was chosen, {step name: result} or
    None); called only for a run that is judged against one."""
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
             and known_reason(s["name"], known)]
    rec["stale_known"] = stale
    failed = [s for s in steps if s["result"] == "fail"]
    if rec.get("pr") or rec.get("ref") not in (None, "main"):  # PRs and other branches: judged against a baseline
        mb, base_run, how, base = find_baseline(rec)
        rec["baseline"] = {"sha": mb, "run": base_run, "how": how}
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
        parts.append(f"{n['skip']} skipped (linux-only)" if linux_only_skip else f"{n['skip']} skipped")
    if n.get("fail-on-main"):
        parts.append(f"{n['fail-on-main']} also failing on main")
    summary = ", ".join(parts) + f" ({dur})"
    if failed:
        summary = f"FAILED: {failed[0]['name'][:60]}; " + summary
    rec["summary"] = summary
