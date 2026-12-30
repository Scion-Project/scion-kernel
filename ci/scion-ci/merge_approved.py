#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""A contributor without write access merges their own approved pull request by commenting /merge (CONTRIBUTING.md).

GitHub lets only people with write access press Merge, and write access is also the right to push any branch, which the
runners at home then run. So the contributor asks, and this program merges when all of this holds for the head as it is now:
  - the comment /merge is by the pull request's author;
  - an owner of the organisation approved this very commit (a push after it needs a new approval), and no owner's request
    for changes is open: a later approval by the lead owner (LEAD) settles another owner's request, not the other way round;
  - it is open, against the branch in REPOS, not a draft, without conflicts, and the check REPOS names is success.
The merge names the commit that was approved, so a push in between is refused by GitHub.

Forks are not run by scion-ci by itself (different trust). An approval by CI_REVIEWER, who reads the change for that too, starts
scion-ci/check-linux here; after another owner's approval alone the program says so (TALON_FIRE) and waits.

  merge_approved.py            look every 2 minutes
  merge_approved.py --once     look once
  merge_approved.py --dry-run  look once, say what would be done, change nothing
"""
import json
import os
import subprocess
import sys
import time
import urllib.error
import urllib.request

ORG = "Scion-Project"
LEAD = "dylanneve1"
CI_REVIEWER = "claudiusthebot"
CONTEXT = "scion-ci/check-linux"
# repository: (the branch pull requests go to, the status that has to be green; None: it has no checks, the approval is all)
REPOS = {"scion-kernel": ("main", CONTEXT), "xnu": ("scion/xnu-12377", None)}
REPOS.update({name: ("main", None) for name in (
    "scion-frankel", "scion-soc-lga", "scion-starlte", "scion-star2lte", "scion-crownlte", "scion-installer", "scion-xnu-recovery",
    "scion-recovery", "scion-boot-exynos9810", "scion", "scion-avf", "scion-project.github.io", ".github")})
HERE = os.path.expanduser("~/scion-ci")
STATE = os.path.join(HERE, "state", "merge-approved.json")
MIRROR = os.path.join(HERE, "repo", "scion-kernel.git")  # scion_ci.py's bare clone


def api(method, path, data=None):
    token = subprocess.run(["gh", "auth", "token"], capture_output=True, text=True, check=True).stdout.strip()
    req = urllib.request.Request("https://api.github.com" + path, method=method,
                                 data=json.dumps(data).encode() if data is not None else None)
    req.add_header("Authorization", "Bearer " + token)
    req.add_header("Accept", "application/vnd.github+json")
    with urllib.request.urlopen(req, timeout=30) as r:
        body = r.read()
        return json.loads(body) if body else None


def every(path):
    out, page = [], 1
    while True:
        got = api("GET", f"{path}{'&' if '?' in path else '?'}per_page=100&page={page}")
        out += got
        if len(got) < 100:
            return out
        page += 1


def asked(pr, comments):
    """The id of the author's newest /merge comment, or None."""
    ids = [c["id"] for c in comments if c["user"] and c["user"]["login"] == pr["user"]["login"]
           and c["body"].strip().lower() == "/merge"]
    return ids[-1] if ids else None


def approval(pr, reviews, owners):
    """(who approved this head, why not): exactly one of the two is empty."""
    last = {}
    for r in reviews:  # oldest first; a plain comment changes nothing
        who = r["user"]["login"] if r["user"] else None
        if who in owners and who != pr["user"]["login"] and r["state"] in ("APPROVED", "CHANGES_REQUESTED", "DISMISSED"):
            last[who] = r
    head = pr["head"]["sha"]
    good = [w for w, r in last.items() if r["state"] == "APPROVED" and r["commit_id"] == head]
    open_requests = [w for w, r in last.items() if r["state"] == "CHANGES_REQUESTED"]
    if LEAD in good:
        open_requests = [w for w in open_requests if last[w]["submitted_at"] > last[LEAD]["submitted_at"]]
    if open_requests:
        return [], f"changes are still requested by {', '.join(sorted(open_requests))}"
    if not good:
        stale = any(r["state"] == "APPROVED" for r in last.values())
        return [], "there are commits after the approval, so it needs a new one" if stale else "it is not approved by an owner yet"
    return sorted(good), ""


def decide(pr, reviews, comments, status, owners, base="main"):
    """(action, text): none, wait (text said once to the author), ci, tell, or merge."""
    if pr["user"]["login"] in owners or pr["state"] != "open":
        return "none", ""
    if asked(pr, comments) is None:  # nothing to merge yet, but the approval starts the check, so the author can see it
        who, why = approval(pr, reviews, owners)
        ready = not why and CI_REVIEWER in who and pr["base"]["ref"] == base and not pr["draft"] and pr["mergeable"]
        return ("ci", "") if ready and status is None else ("none", "")
    if pr["base"]["ref"] != base:
        return "wait", f"it is not against `{base}`"
    if pr["draft"]:
        return "wait", "it is still a draft"
    who, why = approval(pr, reviews, owners)
    if why:
        return "wait", why
    if pr["mergeable"] is None:
        return "none", ""  # GitHub is still working it out
    if not pr["mergeable"]:
        return "wait", f"it conflicts with `{base}`"
    if status == "success":
        return "merge", ", ".join(who)
    if status in ("failure", "error"):
        return "wait", f"`{CONTEXT}` did not pass"
    if status == "pending":
        return "none", ""
    return ("ci", "") if CI_REVIEWER in who else ("tell", "")


def check_state(repo, sha, context):
    if context is None:
        return "success"
    for s in api("GET", f"/repos/{repo}/commits/{sha}/status?per_page=100")["statuses"]:
        if s["context"] == context:
            return s["state"]
    return None


def look(state, dry):
    owners = {m["login"] for m in every(f"/orgs/{ORG}/members?role=admin")}
    for name, (base, context) in REPOS.items():
        look_in(f"{ORG}/{name}", base, context, owners, state, dry)


def look_in(repo, base, context, owners, state, dry):
    for item in every(f"/repos/{repo}/pulls?state=open"):
        n = item["number"]
        if item["user"]["login"] in owners:
            continue
        comments = every(f"/repos/{repo}/issues/{n}/comments")
        request = asked(item, comments)
        if request is None and context is None:
            continue  # no check to start, nothing asked
        pr = api("GET", f"/repos/{repo}/pulls/{n}")
        sha = pr["head"]["sha"]
        action, text = decide(pr, every(f"/repos/{repo}/pulls/{n}/reviews"), comments, check_state(repo, sha, context), owners, base)
        if dry:
            print(f"{repo}#{n} {sha[:8]}: {action} {text}")
            continue
        said = state.setdefault(f"{repo}#{n}", {})
        if action == "wait" and said.get("wait") != [request, text]:
            api("POST", f"/repos/{repo}/issues/{n}/comments",
                {"body": f"Not merged yet: {text}. It is merged by itself once that is settled; no need to ask again."})
            said["wait"] = [request, text]
        elif action == "tell" and said.get("tell") != sha:
            print(f"TALON_FIRE: PR {n} at {sha} is approved by the lead owner and its author asked for the merge; it is a fork, so "
                  f"{CONTEXT} has not run: read the change, then approve it or run scion_ci.py run {sha} --pr {n}", flush=True)
            said["tell"] = sha
        elif action == "ci" and said.get("ci") != sha:
            subprocess.run(["git", "-C", MIRROR, "fetch", "-q", "origin", f"refs/pull/{n}/head"], check=True)
            said["ci"] = sha  # after the fetch: one that failed is tried again at the next look
            print(f"PR {n}: {CONTEXT} started at {sha}", flush=True)
            subprocess.run([sys.executable, os.path.join(HERE, "scion_ci.py"), "run", sha, "--pr", str(n)],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        elif action == "merge":
            try:
                done = api("PUT", f"/repos/{repo}/pulls/{n}/merge", {"sha": sha, "merge_method": "squash"})
            except urllib.error.HTTPError as e:
                if e.code not in (405, 409, 422):
                    raise
                print(f"PR {n}: GitHub refused the merge ({e.code}); looked at again next time", flush=True)
                continue
            print(f"TALON_FIRE: {repo} PR {n} merged as {done['sha'][:9]} on its author's /merge; approved by {text}", flush=True)


def main():
    dry = "--dry-run" in sys.argv
    while True:
        try:
            with open(STATE) as f:
                state = json.load(f)
        except FileNotFoundError:
            state = {}
        try:
            look(state, dry)
        except Exception as e:  # GitHub away for a moment: the next look tries again
            print("merge_approved:", repr(e)[:300], flush=True)
            if dry or "--once" in sys.argv:
                return 1
        finally:
            if not dry:
                with open(STATE + ".new", "w") as f:
                    json.dump(state, f)
                os.replace(STATE + ".new", STATE)
        if dry or "--once" in sys.argv:
            return 0
        time.sleep(120)


if __name__ == "__main__":
    sys.exit(main())
