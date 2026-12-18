"""The announcer: every POLL_EVERY seconds, even while a long run holds the poll loop, post "pending queued" on each
newly queued head, so agents see at once that a result is coming, and close the pending of a head that left the queue
untested. With claims, a head the other runner holds or has a result for is left alone. `ci` is the scion_ci module."""
import json
import os
import time

import claimrun


def loop(ci):
    path = os.path.join(ci.STATE, "announced.json")
    while True:
        try:
            with ci.STATE_LOCK:
                q = ci.plan()
                res = ci.results()
            ann = ci.load("announced.json", {})
            queued = {x["sha"] for x in q}
            for n, x in enumerate(q):
                if x["sha"] == ci.RUNNING["sha"]:
                    ann[x["sha"]] = x["pr"] or "main"
                elif x["sha"] not in ann:
                    if claimrun.busy_elsewhere(ci, x["sha"]):
                        ann[x["sha"]] = x["pr"] or "main"
                        continue  # the other runner has it (or its result is there)
                    ci.post_status(x["sha"], "pending", f"queued, {n} ahead (scion-ci {ci.CFG['name']})", ci.PUBLIC_URL + "/")
                    ann[x["sha"]] = x["pr"] or "main"
            for sha in [s for s in ann if s not in queued]:
                r = res.get(sha)
                if not r and claimrun.busy_elsewhere(ci, sha):
                    del ann[sha]
                    continue  # run (or being run) by the other runner: not "not tested"
                if sha in ci.load("drafts.json", {}):
                    ci.post_status(sha, "error", f"not run on {ci.CFG['name']}: draft (mark it ready, or label it {ci.DRAFT_LABEL})", ci.PUBLIC_URL + "/")
                elif r and r.get("superseded"):
                    ci.post_status(sha, "error", f"not tested: {r.get('summary', 'superseded')}", ci.PUBLIC_URL + "/")
                elif not r:
                    ci.post_status(sha, "error", "not tested: the PR head moved on (or the PR closed)", ci.PUBLIC_URL + "/")
                del ann[sha]  # a tested head got its result from the run itself
            tmp = path + ".tmp"
            json.dump(ann, open(tmp, "w"))
            os.replace(tmp, path)
        except Exception as e:
            ci.log("announce error:", repr(e)[:300])
        time.sleep(ci.POLL_EVERY)
