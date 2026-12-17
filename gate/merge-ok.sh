#!/bin/bash
# gate merge-ok.sh PR: may this merge train go to main? Yes only if a full gate PASS exists for the train's exact tree:
#   1. the commit status "scion-gate" on the PR head is success (set by channel/promote.sh or by hand from a report), or
#   2. a report under ~/s9/channels/runs/*/report.json with verdict PASS and meta.sk_tree == the head's tree.
# Prints MERGE-OK or MERGE-REFUSED (exit 1). The merger runs this before every merge of a train (COMMON.md rule).
set -u; PR=$1; R=Scion-Project/scion-kernel
SHA=$(gh pr view $PR -R $R --json headRefOid -q .headRefOid); TREE=$(gh api repos/$R/commits/$SHA -q .commit.tree.sha)
st=$(gh api repos/$R/commits/$SHA/statuses -q '[.[] | select(.context=="scion-gate")][0].state' 2>/dev/null)
[ "$st" = success ] && { echo "MERGE-OK: scion-gate success on $SHA"; exit 0; }
for f in $HOME/s9/channels/runs/*/report.json; do [ -e "$f" ] || continue
 python3 -c "import json,sys; r=json.load(open('$f')); sys.exit(0 if r['verdict']=='PASS' and (r['meta'].get('sk_tree') or '').startswith('$TREE'[:12]) else 1)" 2>/dev/null && { echo "MERGE-OK: $f (tree $TREE)"; exit 0; }
done
echo "MERGE-REFUSED: no full gate PASS for PR #$PR head $SHA (tree $TREE). Build the merged state, stage it (channel/stage.sh), run gate.sh on a phone."; exit 1
