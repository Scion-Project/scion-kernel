# SPDX-License-Identifier: MIT-0
"""run_pages.py : the HTML of one run's page and of the list of runs, and a run's summary.txt, as strings. The runner
writes them; nothing here touches a file (scion-ci-test.py). Everything that comes from a commit, a pull request or a
step's log goes through esc()."""
import html

from verdict import fmt_dur

CSS = """body{font:14px/1.45 system-ui,sans-serif;margin:2em;max-width:1200px;color:#222}
table{border-collapse:collapse;width:100%}td,th{border:1px solid #ddd;padding:3px 6px;text-align:left;vertical-align:top}
th{background:#f4f4f4}.pass,.success,.passed{color:#176f2c;font-weight:600}.fail,.failure,.failed,.FAILED{color:#b00020;font-weight:700}
.known,.partial,.pending,.fail-on-main{color:#a15c00;font-weight:600}.skip,.untested,.superseded,.error{color:#666}
pre{background:#f7f7f7;padding:8px;overflow:auto;font-size:12px}code{font-size:12px}.alert{background:#fde;padding:8px;border:1px solid #b00020}"""


def esc(s):
    return html.escape(str(s if s is not None else ""))


def run_page(rec, owner_repo):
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
    return (f"<!doctype html><meta charset=utf-8><title>scion-ci {esc(rec['id'])}</title><style>{CSS}</style>"
            f"<p><a href='../../'>scion-ci</a></p><h1 class='{rec['state']}'>{esc(rec['state'])}: {esc(rec['summary'])}</h1>"
            f"<p>commit <a href='https://github.com/{owner_repo}/commit/{rec['sha']}'><code>{rec['sha']}</code></a>"
            + (f" &middot; <a href='https://github.com/{owner_repo}/pull/{rec['pr']}'>PR #{rec['pr']}</a> {esc(rec.get('title'))}" if rec.get('pr') else f" &middot; {esc(rec.get('ref'))}")
            + f" &middot; started {esc(rec['started'])} &middot; {fmt_dur(rec['secs'])} &middot; Mesa cache key {esc(rec.get('mesa_key'))}</p>"
            f"{extra}<table><tr><th>#</th><th>result</th><th>time</th><th>step (click for log)</th></tr>{''.join(rows)}</table>")


def run_summary(rec):
    lines = [f"{rec['state']}: {rec['summary']}\ncommit {rec['sha']}\n"]
    for s in rec["steps"]:
        lines.append(f"{s['n']:3d} {s['result']:12s} {fmt_dur(s['secs']):>7s}  {s['name']}\n")
    return "".join(lines)


def index_page(runs, keep):
    """runs: (run id, its run.json) pairs, newest first."""
    rows = []
    for rid, r in runs:
        what = f"PR #{r['pr']} {esc((r.get('title') or '')[:60])}" if r.get("pr") else esc(r.get("ref"))
        rows.append(f"<tr><td><a href='runs/{rid}/'>{rid}</a></td><td>{what}</td><td><code>{r['sha'][:10]}</code></td>"
                    f"<td class='{r['state']}'>{esc(r['state'])}</td><td>{esc(r['summary'])}</td></tr>")
    return (f"<!doctype html><meta charset=utf-8><title>scion-ci runs</title><style>{CSS}</style>"
            f"<h1>scion-ci: runs</h1><p><a href='./'>status page</a> &middot; newest first, last {keep} kept</p>"
            f"<table><tr><th>run</th><th>what</th><th>commit</th><th>state</th><th>summary</th></tr>{''.join(rows)}</table>")
