#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""usage: untouched.py OVERLAY.qcow2: after a test on a `full` disk, on the computer. The overlay (qemu-img create -f qcow2 -o cluster_size=4096
-b DISK.raw -F raw) holds every block that was written or discarded, one by one: not one may lie in userdata_exp.ai."""
import json
import os
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import layout       # noqa: E402

first, last = next((a * 4096, (b + 1) * 4096) for n, a, b in layout.STOCK if n == layout.AI)
wrote = [e for e in json.loads(subprocess.check_output(['qemu-img', 'map', '--output=json', sys.argv[1]])) if e['depth'] == 0]
bad = [e for e in wrote if e['start'] < last and e['start'] + e['length'] > first]
print('%d MB of the disk written or discarded, %d pieces of it in %s' % (sum(e['length'] for e in wrote) >> 20, len(bad), layout.AI))
sys.exit(bool(bad) or not wrote)
