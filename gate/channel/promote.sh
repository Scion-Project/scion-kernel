#!/bin/bash
# gate channel/promote.sh RUNDIR: candidate -> stable, ONLY when RUNDIR/report.json is a full (not quick) gate PASS of
# exactly the candidate now in ~/s9/channels/candidate (its boot sha256 and root identity equal the report's). The old
# stable goes to ~/s9/channels/history/. The report is copied into stable/ (gate-report.txt/.json), and the run's fps leg
# into stable/fps.json (the next candidates' fps reference, py/report.py). If the MANIFEST
# names an sk commit, a commit status "scion-gate" = success is set on it (gh). ~/s9/stable (the build inputs) is not touched.
set -eu; CHS=$HOME/s9/channels; RUN=$1; C=$CHS/candidate; S=$CHS/stable
python3 - "$RUN" "$C" <<'PY'
import json, sys
run, c = sys.argv[1:]
r = json.load(open(run + '/report.json'))
m = dict(l.strip().split('=', 1) for l in open(c + '/MANIFEST') if '=' in l and not l.startswith('#'))
if r['verdict'] != 'PASS': sys.exit('REFUSED: verdict %s (only a full PASS promotes)' % r['verdict'])
if r['meta'].get('boot_sha256') != m['boot_sha256'] or r['meta'].get('root_sha256') != m['root_chunks_sha256']:
    sys.exit('REFUSED: the report is for another image (%s) than the candidate (%s)' % (r['meta'].get('image'), m['name']))
print('PASS report for', m['name'])
PY
[ "$(shasum -a 256 $C/boot.img | cut -c1-64)" = "$(grep '^boot_sha256=' $C/MANIFEST | cut -d= -f2)" ] || { echo "REFUSED: candidate boot.img changed since staging"; exit 1; }
mkdir -p $CHS/history; [ -e $S ] && mv $S $CHS/history/stable-$(grep -m1 '^name=' $S/MANIFEST | cut -d= -f2)-$(date -u +%m%d%H%M)
mkdir -p $S; for f in boot.img root.img; do [ -e $C/$f ] && cp -c $C/$f $S/$f; done; cp $C/MANIFEST $S/MANIFEST; [ -e $C/NOTES ] && cp $C/NOTES $S/
cp $RUN/report.txt $S/gate-report.txt; cp $RUN/report.json $S/gate-report.json; echo "promoted=$(date -u +%FT%TZ) from $RUN" >> $S/MANIFEST
# the fps reference follows stable (18 Dec): the promoting run's own fps leg, which report.py uses for the next candidates on
# this phone (spread carried from baseline.json); tools/fps-baseline.py makes a several-run reference of it later.
python3 - "$RUN" "$S" <<'PY' || true
import json, os, sys
run, s = sys.argv[1:]
f = json.load(open(run + '/results/fps.json')); meta = json.load(open(run + '/meta.json'))
name = [l.split('=', 1)[1].strip() for l in open(s + '/MANIFEST') if l.startswith('name=')][0]
json.dump(dict(image=name, phone=meta.get('phone'), run=os.path.basename(run.rstrip('/')),
               fps={g: dict(fps=v['fps'], gt33=v['gt33']) for g, v in f.items()}), open(s + '/fps.json', 'w'), indent=1)
print('stable fps recorded (%s on %s): %s' % (name, meta.get('phone'), ', '.join('%s %.2f' % (g, v['fps']) for g, v in sorted(f.items()))))
PY
[ -s $S/fps.json ] || echo "WARNING: stable fps NOT recorded (no results/fps.json?): report.py falls back to baseline.json"
SK=$(grep -m1 '^sk_commit=' $S/MANIFEST | cut -d= -f2)
if [ -n "$SK" ] && command -v gh >/dev/null; then gh api -X POST repos/Scion-Project/scion-kernel/statuses/$SK -f state=success -f context=scion-gate \
  -f description="gate PASS $(grep -m1 '^name=' $S/MANIFEST | cut -d= -f2) ($(basename $RUN))" >/dev/null 2>&1 && echo "status scion-gate=success on $SK"; fi
echo "PROMOTED $(grep -m1 '^name=' $S/MANIFEST | cut -d= -f2) to stable"
