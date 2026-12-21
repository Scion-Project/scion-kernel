"""scion-ci's status page: main, open PRs, and what is on and what is tested (switches x phone results).

Written after every main run (and every poller pass) to ~/private/scion-ci/index.html + STATUS.md, and to
notes/scion/STATUS.md. Nothing here is committed anywhere.
"""
import datetime as dt
import html
import json
import os
import re

import yaml


def esc(s):
    return html.escape(str(s if s is not None else ""))


def cell(s):
    """Text for a markdown table cell."""
    return str(s if s is not None else "").replace("|", "/").replace("\n", " ")


def show(ci, path, rev="main"):
    try:
        return ci.git("show", f"{rev}:{path}")
    except Exception:
        return None


def features(ci):
    try:
        spec = yaml.safe_load(open(os.path.join(ci.HOME, "features.yml"))) or []
    except OSError:
        spec = []
    try:
        phone = yaml.safe_load(open(ci.PHONE_RESULTS)) or {}
    except (OSError, yaml.YAMLError):
        phone = {}
    catalogue = show(ci, "docs/boot-args.md") or ""
    cache = {}
    rows = []
    for f in spec:
        path = f.get("file")
        if path not in cache:
            cache[path] = show(ci, path)
        txt = cache[path]
        if txt is None:
            default = "unknown (file missing on main)"
        else:
            default = "ON" if re.search(f["on_if"], txt, re.M) else "off"
        cat = ""
        if f.get("arg"):
            m = re.search(r"^\| `%s` \| (\w) \| `([^`]+)`" % re.escape(f["arg"]), catalogue, re.M)
            cat = f"{m.group(2)} ({m.group(1)})" if m else "not in catalogue (ios-27 fork)"
        p = phone.get(f["key"]) or {}
        rows.append({"key": f["key"], "switch": f["switch"], "what": f.get("what", ""), "default": default,
                     "file": path, "pr477": f.get("pr477", ""), "catalogue": cat,
                     "phone": p.get("status", "untested"), "date": str(p.get("date", "") or ""),
                     "note": p.get("note", ""), "source": p.get("source", "")})
    return rows


CONTEXTS = [("scion-ci/check", "check (mini)"), ("scion-ci/check-linux", "check-linux (VPS)"),
            ("scion-ci/build/kernel-s9-ios27", "build: S9 kernel"), ("scion-ci/build/kernel-p10-ios27", "build: Pixel 10 kernel"), ("scion-ci/build/metal-bundle", "build: Metal bundle"),
            ("scion-ci/build/ksyntax-s9-ios16", "build: S9 16.5 compile pack"),
            ("scion-ci/build/ksyntax-s8-ios16", "build: S8 16.5 compile pack")]


def all_runs(ci):
    """sha -> context -> newest run record, from every run.json under runs/ (the mini's are pushed here)."""
    out = {}
    d = os.path.join(ci.PUBLISH, "runs")
    for rid in sorted(os.listdir(d)) if os.path.isdir(d) else []:
        try:
            r = json.load(open(os.path.join(d, rid, "run.json")))
        except (OSError, ValueError):
            continue
        ctx = r.get("context") or "scion-ci/check"
        if r.get("runner") is None:  # the VPS's first full runs, before the split
            ctx = "scion-ci/check (vps, before the split)"
        r["time"] = r.get("started", rid)
        out.setdefault(r["sha"], {})[ctx] = r
    return out


def gh_statuses(ci, sha):
    try:
        st = ci.api("GET", f"/repos/{ci.OWNER_REPO}/commits/{sha}/status")
        return {s["context"]: s for s in st.get("statuses", []) if s["context"].startswith("scion-ci/")}
    except Exception:
        return {}


def cell(s):
    return str(s if s is not None else "").replace("|", "/").replace("\n", " ")


def write(ci):
    now = dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%d %H:%M UTC")
    runs = all_runs(ci)
    try:
        main = ci.git("rev-parse", "main")
        main_subject = ci.git("log", "-1", "--format=%s (%cr)", main)
    except Exception:
        main, main_subject = "?", ""
    prs = ci.load("prs.json", [])
    gh_main = gh_statuses(ci, main) if main != "?" else {}
    free, used = ci.disk_report()
    alert = ""
    try:
        alert = open(os.path.join(ci.STATE, "ALERT")).read().strip()
    except OSError:
        pass
    feats = features(ci)
    kf = ci.known_failures()
    lo = ci.known_failures(ci.LINUX_ONLY)
    # main runs, newest first, per context
    main_runs = sorted((r for s in runs.values() for c, r in s.items() if r.get("ref") == "main"),
                       key=lambda r: r["time"], reverse=True)

    def state_of(sha, ctx, gh=None):
        r = runs.get(sha, {}).get(ctx)
        g = (gh or {}).get(ctx)
        if g and (not r or g["state"] == "pending"):
            return g["state"], g.get("description", ""), g.get("target_url")
        if r:
            return r["state"], r["summary"], r["url"]
        return "queued", "", None

    md = ["# Scion status (scion-ci)", "",
          f"Generated {now}. Self-hosted CI (GitHub Actions is locked on scion-kernel): the Mac mini runs check.yml "
          f"(`scion-ci/check`) and the builds; the VPS runs the {len(lo)} Linux-only steps (`scion-ci/check-linux`) and "
          f"serves this page. Web: {ci.PUBLIC_URL}/ (basic auth).", ""]
    if alert:
        md += [f"**ALERT (VPS): {alert}**", ""]
    md += ["## main", "", f"head `{main[:10]}` {main_subject}", "", "| context | state | summary |", "|---|---|---|"]
    for ctx, label in CONTEXTS:
        st, desc, url = state_of(main, ctx, gh_main)
        md.append(f"| {label} | **{st}** | {cell(desc)} {f'([log]({url}))' if url else ''} |")
    for ctx, label in CONTEXTS[:2]:
        last = next((r for r in main_runs if (r.get("context") or "") == ctx), None)
        if last and last["sha"] != main:
            md.append(f"\nLast tested main for {label}: `{last['sha'][:10]}` **{last['state']}** - {cell(last['summary'])} ([log]({last['url']}))")
    md += ["", "## Open pull requests", "", "| PR | head | check (mini) | check-linux (VPS) |", "|---|---|---|---|"]
    for p in prs:
        a = state_of(p["sha"], "scion-ci/check")
        b = state_of(p["sha"], "scion-ci/check-linux")
        md.append(f"| #{p['number']} {cell(p['title'][:70])} | `{p['sha'][:8]}` | **{a[0]}** {cell(a[1])} | **{b[0]}** {cell(b[1])} |")
    md += ["", "## What is on, and what is tested", "",
           "Default = what main's own files say now (rules in ~/scion-ci/features.yml). Phone = notes/scion/phone-results.yml.", "",
           "| switch | what | default on main | PR 477 commit | read by | phone test | date | note |",
           "|---|---|---|---|---|---|---|---|"]
    for f in feats:
        md.append(f"| `{cell(f['switch'])}` | {cell(f['what'])} | {cell(f['default'])} | {f['pr477']} | {cell(f['catalogue'])} | "
                  f"**{f['phone']}** | {f['date']} | {cell(f['note'])} |")
    md += ["", "## Known failures (reported as \"known\", not \"failed\")", ""]
    md += [f"- `{m}`: {r}" for m, r in kf] or ["- none"]
    md += ["", "## Linux-only steps (run on the VPS, skipped on the mini)", ""]
    md += [f"- `{m}`: {r}" for m, r in lo] or ["- none"]
    md += ["", "## Recent main runs", ""]
    for r in main_runs[:10]:
        md.append(f"- `{r['sha'][:10]}` {r['time']} {r.get('context') or 'check (vps, before split)'} **{r['state']}** - {cell(r['summary'])} ([log]({r['url']}))")
    md += ["", f"VPS disk: {free / 1024**3:.2f} GB free; scion-ci uses {used / 1024**2:.0f} MB here (cap 1.5 GB; runs refused under 1.5 GB free). "
           "The mini: cap 10 GB, refuses under 6 GiB free.", ""]
    text = "\n".join(md) + "\n"
    os.makedirs(os.path.dirname(ci.NOTES_STATUS), exist_ok=True)
    for p in (ci.NOTES_STATUS, os.path.join(ci.PUBLISH, "STATUS.md")):
        with open(p + ".tmp", "w") as f:
            f.write(text)
        os.replace(p + ".tmp", p)

    def cls(s):
        return esc(str(s).split()[0]) if s else ""

    def link(st):
        return f"<a href='{esc(st[2])}'>{esc(st[1]) or 'log'}</a>" if st[2] else esc(st[1])

    h = [f"<!doctype html><meta charset=utf-8><title>Scion status</title><style>{ci.CSS}</style>",
         f"<h1>Scion status</h1><p>Generated {now}. <a href='runs.html'>All runs</a> &middot; <a href='STATUS.md'>STATUS.md</a>. "
         f"The Mac mini runs check.yml (<code>scion-ci/check</code>) and the builds; this VPS runs the {len(lo)} Linux-only steps "
         f"(<code>scion-ci/check-linux</code>).</p>"]
    if alert:
        h.append(f"<p class='alert'>ALERT (VPS): {esc(alert)}</p>")
    h.append(f"<h2>main</h2><p>head <a href='https://github.com/{ci.OWNER_REPO}/commit/{main}'><code>{main[:10]}</code></a> {esc(main_subject)}</p><table><tr><th>context</th><th>state</th><th>summary</th></tr>")
    for ctx, label in CONTEXTS:
        st = state_of(main, ctx, gh_main)
        h.append(f"<tr><td>{esc(label)}</td><td class='{cls(st[0])}'>{esc(st[0])}</td><td>{link(st)}</td></tr>")
    h.append("</table>")
    for ctx, label in CONTEXTS[:2]:
        last = next((r for r in main_runs if (r.get("context") or "") == ctx), None)
        if last and last["sha"] != main:
            h.append(f"<p>last tested main for {esc(label)}: <code>{last['sha'][:10]}</code> <span class='{cls(last['state'])}'>{esc(last['state'])}</span> "
                     f"<a href='{esc(last['url'])}'>{esc(last['summary'])}</a></p>")
    h.append("<h2>Open pull requests</h2><table><tr><th>PR</th><th>head</th><th>check (mini)</th><th>check-linux (VPS)</th></tr>")
    for p in prs:
        a = state_of(p["sha"], "scion-ci/check")
        b = state_of(p["sha"], "scion-ci/check-linux")
        h.append(f"<tr><td><a href='https://github.com/{ci.OWNER_REPO}/pull/{p['number']}'>#{p['number']}</a> {esc(p['title'][:90])}</td>"
                 f"<td><code>{p['sha'][:8]}</code></td><td class='{cls(a[0])}'>{esc(a[0])}: {link(a)}</td><td class='{cls(b[0])}'>{esc(b[0])}: {link(b)}</td></tr>")
    h.append("</table><h2>What is on, and what is tested</h2><p>Default = what main's own files say now; phone = "
             "notes/scion/phone-results.yml (hand-maintained).</p><table><tr><th>switch</th><th>what</th><th>default on main</th>"
             "<th>PR 477</th><th>read by</th><th>phone test</th><th>date</th><th>note</th></tr>")
    for f in feats:
        h.append(f"<tr><td><code>{esc(f['switch'])}</code></td><td>{esc(f['what'])}</td><td>{esc(f['default'])}<br><small>{esc(f['file'])}</small></td>"
                 f"<td>{esc(f['pr477'])}</td><td>{esc(f['catalogue'])}</td><td class='{cls(f['phone'])}'>{esc(f['phone'])}</td>"
                 f"<td>{esc(f['date'])}</td><td>{esc(f['note'])}</td></tr>")
    h.append("</table><h2>Known failures</h2><ul>")
    h += [f"<li><code>{esc(m)}</code>: {esc(r)}</li>" for m, r in kf] or ["<li>none</li>"]
    h.append("</ul><h2>Linux-only steps</h2><ul>")
    h += [f"<li><code>{esc(m)}</code>: {esc(r)}</li>" for m, r in lo] or ["<li>none</li>"]
    h.append("</ul><h2>Recent main runs</h2><ul>")
    for r in main_runs[:10]:
        h.append(f"<li><code>{r['sha'][:10]}</code> {esc(r['time'])} {esc(r.get('context') or 'check (vps, before split)')} "
                 f"<span class='{cls(r['state'])}'>{esc(r['state'])}</span> <a href='{esc(r['url'])}'>{esc(r['summary'])}</a></li>")
    h.append(f"</ul><p>VPS disk: {free / 1024**3:.2f} GB free; scion-ci uses {used / 1024**2:.0f} MB here (cap 1.5 GB). The mini: cap 10 GB, refuses under 6 GiB free.</p>")
    p = os.path.join(ci.PUBLISH, "index.html")
    with open(p + ".tmp", "w") as f:
        f.write("\n".join(h))
    os.replace(p + ".tmp", p)
