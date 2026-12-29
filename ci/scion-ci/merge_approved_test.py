#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""merge_approved.py's decision, on made-up pull requests: nothing is merged without an owner's approval of that very commit."""
import copy
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from merge_approved import decide  # noqa: E402

OWNERS = {"dylanneve1", "claudiusthebot"}
PR = {"user": {"login": "guest"}, "state": "open", "draft": False, "mergeable": True, "base": {"ref": "main"}, "head": {"sha": "b"}}
ASK = [{"id": 1, "user": {"login": "guest"}, "body": "/merge\n"}]


def review(who, state, sha="b", at=1):
    return {"user": {"login": who}, "state": state, "commit_id": sha, "submitted_at": f"2026-01-0{at}T00:00:00Z"}


ME, LEAD = review("claudiusthebot", "APPROVED"), review("dylanneve1", "APPROVED", at=2)
CASES = [
    ("approved, asked, green", {}, [ME], ASK, "success", "merge"),
    ("approved by the lead", {}, [LEAD], ASK, "success", "merge"),
    ("not asked", {}, [ME], [], "success", "none"),
    ("not asked, approved by the reviewer, no check yet", {}, [ME], [], None, "ci"),
    ("not asked, the check running", {}, [ME], [], "pending", "none"),
    ("not asked, approved by the lead alone", {}, [LEAD], [], None, "none"),
    ("not asked, not approved", {}, [], [], None, "none"),
    ("not asked, a draft", {"draft": True}, [ME], [], None, "none"),
    ("asked by somebody else", {}, [ME], [{"id": 1, "user": {"login": "other"}, "body": "/merge"}], "success", "none"),
    ("the word in a sentence", {}, [ME], [{"id": 1, "user": {"login": "guest"}, "body": "can I /merge?"}], "success", "none"),
    ("no review", {}, [], ASK, "success", "wait"),
    ("approved by a stranger", {}, [review("other", "APPROVED")], ASK, "success", "wait"),
    ("approved by its author", {}, [review("guest", "APPROVED")], ASK, "success", "wait"),
    ("a push after the approval", {}, [review("claudiusthebot", "APPROVED", "a")], ASK, "success", "wait"),
    ("approval dismissed", {}, [ME, review("claudiusthebot", "DISMISSED", at=2)], ASK, "success", "wait"),
    ("changes requested, then approved", {}, [review("claudiusthebot", "CHANGES_REQUESTED", "a"), ME], ASK, "success", "merge"),
    ("approved, then changes requested", {}, [ME, review("claudiusthebot", "CHANGES_REQUESTED", at=2)], ASK, "success", "wait"),
    ("a comment after the approval", {}, [ME, review("claudiusthebot", "COMMENTED", at=2)], ASK, "success", "merge"),
    ("the lead settles another's request", {}, [review("claudiusthebot", "CHANGES_REQUESTED"), LEAD], ASK, "success", "merge"),
    ("a request after the lead's approval", {}, [LEAD, review("claudiusthebot", "CHANGES_REQUESTED", at=3)], ASK, "success", "wait"),
    ("the lead's request stays", {}, [review("dylanneve1", "CHANGES_REQUESTED"), review("claudiusthebot", "APPROVED", at=2)], ASK, "success", "wait"),
    ("a draft", {"draft": True}, [ME], ASK, "success", "wait"),
    ("another base", {"base": {"ref": "x"}}, [ME], ASK, "success", "wait"),
    ("closed", {"state": "closed"}, [ME], ASK, "success", "none"),
    ("conflicts", {"mergeable": False}, [ME], ASK, "success", "wait"),
    ("mergeable not known yet", {"mergeable": None}, [ME], ASK, "success", "none"),
    ("an owner's own", {"user": {"login": "claudiusthebot"}}, [LEAD], ASK, "success", "none"),
    ("the check failed", {}, [ME], ASK, "failure", "wait"),
    ("the check refused", {}, [ME], ASK, "error", "wait"),
    ("the check running", {}, [ME], ASK, "pending", "none"),
    ("not run, read by the CI's reviewer", {}, [ME], ASK, None, "ci"),
    ("not run, the lead alone", {}, [LEAD], ASK, None, "tell"),
    ("not run, not approved", {}, [], ASK, None, "wait"),
]
bad = 0
for name, change, reviews, comments, status, want in CASES:
    got = decide(dict(copy.deepcopy(PR), **change), reviews, comments, status, OWNERS)
    if got[0] != want:
        bad += 1
        print(f"FAIL {name}: {got}, not {want}")
xnu = dict(copy.deepcopy(PR), base={"ref": "scion/xnu-12377"})
if decide(xnu, [ME], ASK, "success", OWNERS, "scion/xnu-12377")[0] != "merge" or decide(PR, [ME], ASK, "success", OWNERS, "scion/xnu-12377")[0] != "wait":
    bad += 1
    print("FAIL the base of another repository")
print(f"merge_approved_test: {len(CASES) - bad} of {len(CASES)} as they should be")
sys.exit(bad != 0)
