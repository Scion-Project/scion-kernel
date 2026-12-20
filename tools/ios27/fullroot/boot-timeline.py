#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""boot-timeline.py LOG [--boot N] [--minutes M] : where a boot's time and CPU go, from a console capture whose lines
are "HH:MM:SS text" (the gate's con-*.log; boot-metrics.py reads the "EPOCH text" captures of tools/verify-boot.sh).

For each boot in LOG (a "Darwin Kernel Version" line starts one), or boot N alone:
  marks      seconds from the kernel's first line to: bsd_init done, launchd, backboardd and SpringBoard started,
             each one's GPU device (the "MTL2[pid name]: device" line: the process can draw), the first presented
             frames, lsd and installd started, DHCP. All are log lines; a mark the log lacks prints "--".
  lsd build  the span of lsd's "denied attempt to escape CPU monitor" lines: lsd writes them while it builds the
             LaunchServices database from nothing, and none on a boot that finds one.
  per 2 min  CPU of the eight cores (cpufreq_gov's stat lines: big cluster of 400%, little of 100%), processes
             started, crash-report starts, processes killed for an extension check-in timeout, CRASH lines, and the
             GPU lines of wallpaper (poster) extensions and of widget renderers, with the processes behind each.

The console has no CPU per process unless the kernel's STARLTE TOP report is on (boot-argument startop=1, or on a
running phone the USB console's "sysctl kern.hakios.sweetprof=1000", which also turns the sampling profiler on); the
per-2-minute columns are the nearest thing a plain capture holds. Reads the log only; prints text.
"""
import argparse, collections, re, sys

MARKS = [("kernel bsd_init done", r"SBBOOT \d+ ms: bsd_init: done"), ("launchd", r"^exec launchd"),
         ("SpringBoard started", r"^exec SpringBoard"), ("backboardd started", r"^exec backboardd"),
         ("lsd started", r"^exec lsd"), ("backboardd GPU device", r"MTL2\[\d+ backboardd\]: device "),
         ("first presented frames", r"A5XELTE FB: frames=[1-9]"),
         ("SpringBoard GPU device", r"MTL2\[\d+ SpringBoard\]: device "), ("installd started", r"^exec installd"),
         ("DHCP", r"DHCP gives")]
REPORTERS = ("ReportCrash", "ReportMemoryException", "ReportSystemMemory")


def boots(path):
    rows = []
    for line in open(path, "rb").read().decode("latin1").split("\n"):
        m = re.match(r"(\d\d):(\d\d):(\d\d) (.*)$", line.rstrip("\r"))
        if m:
            rows.append((int(m[1]) * 3600 + int(m[2]) * 60 + int(m[3]), m[4]))
    starts = [i for i, (_, text) in enumerate(rows) if text.startswith("Darwin Kernel Version")]
    for n, b in enumerate(starts):
        end = starts[n + 1] if n + 1 < len(starts) else len(rows)
        t0 = rows[b][0]
        # the clock is the capturing host's time of day: a boot that runs past midnight wraps
        yield t0, [((t - t0) % 86400, text) for t, text in rows[b:end]]


def report(t0, rows, minutes):
    print("boot at %02d:%02d:%02d, %d lines, %d min of log" % (t0 // 3600, t0 // 60 % 60, t0 % 60, len(rows),
                                                              rows[-1][0] // 60))
    for name, rx in MARKS:
        hit = next(((t, text) for t, text in rows if re.search(rx, text)), None)
        if hit and name.startswith("kernel"):
            print("  %-24s %s ms" % (name, re.search(r"SBBOOT (\d+)", hit[1])[1]))
        else:
            print("  %-24s %s" % (name, "%4d s" % hit[0] if hit else "  --"))
    lsd = [t for t, text in rows if "lsd[" in text and "escape CPU monitor" in text]
    print("  %-24s %s" % ("lsd database build", "%d-%d s (%d lines)" % (lsd[0], lsd[-1], len(lsd)) if lsd
                          else "none (no CPU-monitor line from lsd)"))
    cpu = collections.defaultdict(lambda: [0, 0, 0])
    col = collections.defaultdict(collections.Counter)
    posters, reasons, crashing = collections.Counter(), collections.Counter(), collections.Counter()
    for t, text in rows:
        k = t // 120
        if k * 2 >= minutes:
            break
        c = col[k]
        m = re.match(r"cpufreq_gov: stat .*sum big (\d+)% lit (\d+)%", text)
        if m:
            cpu[k][0] += int(m[1]); cpu[k][1] += int(m[2]); cpu[k][2] += 1
        elif text.startswith("exec "):
            c["exec"] += 1
            c["report"] += text[5:].startswith(REPORTERS)
        elif text.startswith("SWEET EXIT:"):
            m = re.search(r"signal (\d+) exit \d+(?: reason ns \d+ code \S+: (.*))?", text)
            if m and m[1] != "0":
                reason = (m[2] or "signal " + m[1])[:48]
                reasons[reason] += 1
                c["checkin"] += "check-in timeout" in reason
        elif text.startswith("CRASH "):
            c["crash"] += 1
            crashing[re.sub(r"\[\d+\]", "", text[6:].split(" ")[0])] += 1
        else:
            m = re.match(r"MTL2\[\d+ ([^\]]+)\]", text)
            if m and "Poster" in m[1]:
                c["poster"] += 1; posters[m[1]] += 1
            elif m and m[1].startswith("WidgetRenderer"):
                c["widget"] += 1
    print("  min  big%  lit%  execs  crash-reports  check-in-timeouts  CRASH-lines  poster-GPU-lines  widget-GPU-lines")
    for k in sorted(col):
        n = max(1, cpu[k][2]); c = col[k]
        print("  %3d  %4d  %4d  %5d  %13d  %17d  %11d  %16d  %16d" % (k * 2, cpu[k][0] // n, cpu[k][1] // n, c["exec"],
              c["report"], c["checkin"], c["crash"], c["poster"], c["widget"]))
    for title, counter in (("poster extensions drawing", posters), ("killed, by reason", reasons),
                           ("CRASH lines, by process", crashing)):
        print("  %s: %s" % (title, ", ".join("%s %d" % kv for kv in counter.most_common(13)) or "none"))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("log")
    ap.add_argument("--boot", type=int, help="the Nth boot of the log only (1 = first)")
    ap.add_argument("--minutes", type=int, default=30, help="how much of each boot the per-2-minute table covers")
    a = ap.parse_args()
    found = 0
    for n, (t0, rows) in enumerate(boots(a.log), 1):
        if a.boot in (None, n):
            found += 1
            report(t0, rows, a.minutes)
    if not found:
        sys.exit("no boot (no 'Darwin Kernel Version' line) in " + a.log)


if __name__ == "__main__":
    main()
