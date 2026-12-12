#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""tools/ios27/audio-bt/bt-log-summary.py on made-up bluetoothd lines (none from a phone): key lines dropped, neighbours'
addresses, names and classes never in the output, statuses kept, and two logs that differ only in who was near give the
same summary."""
import importlib.util
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("bls", os.path.join(HERE, "bt-log-summary.py"))
bls = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bls)

fails = 0


def check(name, ok, extra=""):
    global fails
    if not ok:
        fails += 1
        print("FAIL", name, extra)


P = "1969-12-31 16:01:57.848017-0800 bluetoothd[249:2938] "


def log(who, addr, key):
    return [
        P + "[Server.Security] Failed to query keychain with result -25300\n",
        P + "[Server.LE.Security] IRK='%s' DHK='17 6D 20 5F' IR='D0 64' ER='42 2B' fLocalStaticRandomAddress:Random %s\n" % (key, addr[:4]),
        P + "[Server.Security] linkKey = <%s>\n" % key.replace(" ", "").lower(),
        P + "[Server.Discovery] Device \"%s\" (%s) found rssi -61 name: %s, cod 0x240404\n" % (who, addr, who),
        P + "[Server.LE.Scan] adv from %s data <0201060aff4c0010> uuid 1234ABCD-1111-2222-3333-444455556666\n" % addr,
        P + "[Server.XPC] Received XPC check-in from session \"com.apple.springboard-central-38-2\"\n",
        P + "[Stack.VSC] status STATUS 701\n",
        P + "[Server.Core] BD_VSC_LE_META_ENA_FEATURES completed with status 717\n",
    ]


a = log("Alice's Headphones", "12:34:56:78:9A:BC", "63 24 EE C1 5B 82 B0 1C")
b = log("Bob Watch 2", "DE:AD:BE:EF:00:01", "01 02 03 04 05 06 07 08")
ca, da = bls.summarize(a)
cb, db = bls.summarize(b)
check("same summary whoever was near", ca == cb, "\n%s\n%s" % (sorted(ca), sorted(cb)))
check("two key lines dropped", da == 2 and db == 2, "%d %d" % (da, db))
text = "\n".join(ca)
for secret in ("Alice", "Headphones", "12:34", "9A:BC", "63 24", "6324", "0x240404", "0201060aff", "1234ABCD", "E9:4", "12:3"):
    check("no %r in the summary" % secret, secret not in text, text)
check("a status kept", any("result -25300" in s for s in ca), text)
check("a VSC status kept", any("STATUS 701" in s for s in ca) and any("status 717" in s for s in ca), text)
check("a com.apple session kept (numbers out)", any('"com.apple.springboard-central-N-N"' in s for s in ca), text)
check("the time stamp and pid gone", all(s.startswith("[") for s in ca), text)
check("counts", ca["[Server.Security] Failed to query keychain with result -25300"] == 1, text)
_, d = bls.summarize([P + "[X] nothing secret here\n"])
check("an ordinary line not dropped", d == 0)
check("--only keeps a category", set(bls.summarize(a, ["Stack.VSC"])[0]) == {"[Stack.VSC] status STATUS 701"})
print("bt-log-summary-test: %s" % ("all passed" if fails == 0 else "%d failed" % fails))
sys.exit(1 if fails else 0)
