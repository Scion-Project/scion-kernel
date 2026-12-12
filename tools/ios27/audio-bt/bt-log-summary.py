#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""bt-log-summary.py LOG [--top N] [--only CATEGORY,...] : what bluetoothd said, as counted message shapes, with nothing
in it that says who was near or what the phone's keys are.

bluetoothd's stderr on a test root (AUDIO_BT_LOG=1: /private/var/local/oslog/bluetoothd.err, OS_ACTIVITY_DT_MODE) is the
only place that says what bluetoothd makes of the chip: whether it starts an inquiry or an LE scan, what the keychain
answers, how a pairing goes. It also holds what must not leave the phone: the phone's own root keys printed in clear
(the "IRK='..' DHK='..' IR='..' ER='..'" line), neighbours' addresses and the names they advertise. This reads such a
log and prints only the shapes of its lines with a count each:

  - each line's time stamp, process and thread are dropped; its "[Category]" kept;
  - a line that names a key (IRK, DHK, IR, ER, LTK, CSRK, link key, ...) followed by a value is dropped whole and only
    counted ("lines with key material dropped: N");
  - runs of hex bytes ("63 24 EE ..", "<6324eec1 ...>", 0x... of 8 digits or more) become <bytes>; Bluetooth addresses,
    whole or cut, <addr>; UUIDs <uuid>; quoted text <q>, unless it is a com.apple.* session or service name;
    "name: ..."/"name=..." up to the next field <name>; other hex of 3 to 7 digits (a class of device) 0x<h>;
  - numbers become N, except a status, result, reason, error or code (bluetoothd's -25300, 701, ...), which are kept.

Two logs of the same run with other neighbours give the same summary (tools/ios27/audio-bt/bt-log-summary-test.py).
Run it where the log is (on the Mac the phone is plugged into) and keep only its output; the log itself stays on the phone.
"""
import argparse
import collections
import re
import sys

KEY_LINE = re.compile(r"(?i)\b(IRK|DHK|IR|ER|LTK|CSRK|EDIV|Rand|link ?key|linkkey|identity ?root ?key)\b\s*[=:]\s*['\"<]?[0-9A-Fa-f]")
PREFIX = re.compile(r"^\s*(?:\d{4}-\d\d-\d\d[ T][\d:.]+[-+]\d{4}\s+)?(?:\w[\w.]*\[\d+(?::\d+)?\]\s*)?")
KEEP_NUM = re.compile(r"(?i)\b(status|result|reason|error|returned|code|STATUS)(\s*[:=]?\s*)(-?\d{1,6}|0x[0-9a-f]{1,8})\b")
SUBS = [
    (re.compile(r"[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}"), "<uuid>"),
    (re.compile(r"\b[0-9A-Fa-f]{2}(?::[0-9A-Fa-f]{1,2}){1,5}\b:?"), "<addr>"),
    (re.compile(r"<[0-9a-fA-F]{2,}(?:\s+[0-9a-fA-F]{2,})*>"), "<bytes>"),
    (re.compile(r"\b(?:[0-9A-Fa-f]{2}\s){3,}[0-9A-Fa-f]{2}\b"), "<bytes>"),
    (re.compile(r"\b0x[0-9A-Fa-f]{8,}\b"), "<bytes>"),
    (re.compile(r"\b0x[0-9A-Fa-f]{3,7}\b"), "0x<h>"),
    (re.compile(r"(?i)\b(name\s*[:=]\s*)[^,;)\]}]*"), r"\1<name>"),
]
QUOTED = re.compile(r"\"([^\"]*)\"|'([^']*)'")
APPLE = re.compile(r"^com\.apple\.[\w.-]+$")
NUMBER = re.compile(r"\b\d+(?:\.\d+)?\b")


def shape(line):
    """The line's shape, or None when it holds key material (dropped)."""
    if KEY_LINE.search(line):
        return None
    s = PREFIX.sub("", line.rstrip("\n"), count=1)
    kept = []

    def keep(m):
        kept.append(m.group(3))
        return "%s%s\x01%s\x01" % (m.group(1), m.group(2), "".join(chr(97 + int(d)) for d in str(len(kept) - 1)))

    s = KEEP_NUM.sub(keep, s)
    for pat, rep in SUBS:
        s = pat.sub(rep, s)

    def quoted(m):
        q = m.group(1) if m.group(1) is not None else m.group(2)
        if APPLE.match(q):
            return '"%s"' % NUMBER.sub("N", q)
        return '"<q>"'

    s = QUOTED.sub(quoted, s)
    s = NUMBER.sub("N", s)
    s = re.sub(r"\x01([a-j]+)\x01", lambda m: kept[int("".join(str(ord(c) - 97) for c in m.group(1)))], s)
    return re.sub(r"\s+", " ", s).strip()


def summarize(lines, only=None):
    counts = collections.Counter()
    dropped = 0
    for line in lines:
        s = shape(line)
        if s is None:
            dropped += 1
            continue
        if not s:
            continue
        if only:
            m = re.match(r"\[([^\]]+)\]", s)
            if not m or not any(m.group(1).startswith(o) for o in only):
                continue
        counts[s] += 1
    return counts, dropped


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("log")
    ap.add_argument("--top", type=int, default=120)
    ap.add_argument("--only", default="", help="categories to keep, by prefix, e.g. Server.Security,Server.LE.Scan")
    a = ap.parse_args(argv)
    only = [o for o in a.only.split(",") if o]
    with open(a.log, "r", encoding="utf-8", errors="replace") as f:
        counts, dropped = summarize(f, only)
    for s, n in sorted(counts.items(), key=lambda kv: (-kv[1], kv[0]))[:a.top]:
        print("%6d %s" % (n, s[:300]))
    print("bt-log-summary: %d shapes, %d lines; lines with key material dropped: %d" % (len(counts), sum(counts.values()), dropped))
    return 0


if __name__ == "__main__":
    sys.exit(main())
