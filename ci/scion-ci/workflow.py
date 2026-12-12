# SPDX-License-Identifier: MIT-0
"""workflow.py : what scion-ci reads from the commit under test and from its rule files, and what it decides for one step.

No state, no host paths, no network: every function is given what it needs, so scion-ci-test.py runs it anywhere. The
runner (scion_ci.py) owns the worktree, the subprocess and the log; this file owns the three questions whose wrong
answers are silent:
  parse_steps   which steps does check.yml have (a step left out is a check that never runs)
  step_action   does this runner run the step, skip it with a reason, or leave it to the other runner
  step_result   pass, known (fails on main for a written reason) or fail
mesa_key says which cached Mesa build a commit can use (the wrong key tests a commit against another commit's Mesa).

Rule files (known-failures, linux-only, host-skips) share one format, a line per rule:
  <substring of the step's name> :: <reason>
"""
import hashlib
import os
import re


def read_rules(path):
    """The rules of one file as (substring, reason) pairs. A missing file has none."""
    out = []
    try:
        for line in open(path, encoding="utf-8"):
            line = line.strip()
            if line and not line.startswith("#") and "::" in line:
                m, reason = line.split("::", 1)
                out.append((m.strip(), reason.strip()))
    except OSError:
        pass
    return out


def known_reason(name, rules):
    """The reason of the first rule whose substring is in the step's name; None when no rule names it."""
    for m, reason in rules:
        if m and m in name:
            return reason
    return None


def parse_steps(path):
    """Every `run:` step of every job of a workflow file, in order: name, script, env (expressions emptied), job."""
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
    """The key of the Mesa build a commit needs: a digest of its pin, its patches and the two files that shape the build.
    None when the worktree has no pin."""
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


LINUX_ONLY_REASON = "linux-only: run by the VPS runner (scion-ci/check-linux)"


def skip_rules(host_skips, linux_only, linux_only_skip):
    """The rules by which this host skips a step: its own host-skips, and on a runner that leaves the Linux steps to
    the other one (linux_only_skip, the mini) every linux-only rule, with that as the reason."""
    if linux_only_skip:
        return host_skips + [(m, LINUX_ONLY_REASON) for m, _ in linux_only]
    return host_skips


def step_action(name, role, linux_only, skips):
    """("omit", None): not this runner's step, nothing is recorded (a linux-only runner and a step no linux-only rule
    names); ("skip", reason): recorded as skipped; ("run", None)."""
    if role == "linux-only" and not known_reason(name, linux_only):
        return "omit", None
    skip = known_reason(name, skips)
    if skip:
        return "skip", skip
    return "run", None


def step_result(rc, reason):
    """A step that exits 0 passes, whatever the rules say; one that does not is known when a rule names it, else failed."""
    if rc == 0:
        return "pass"
    return "known" if reason else "fail"
