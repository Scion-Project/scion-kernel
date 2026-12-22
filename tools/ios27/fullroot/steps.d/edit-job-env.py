#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""edit-job-env.py ROOT LABEL KEY=VALUE... : environment variables of one launchd job (launchd.plist, in place, idempotent).
KEY= (nothing after the sign) takes the variable out. A label that names no job stops the step."""
import plistlib, sys

root, label, pairs = sys.argv[1], sys.argv[2], sys.argv[3:]
path = root + '/System/Library/xpc/launchd.plist'
with open(path, 'rb') as f:
    d = plistlib.load(f)
found = [j for j in d['LaunchDaemons'].values() if j.get('Label') == label]
if len(found) != 1:
    sys.exit(f'edit-job-env: {len(found)} jobs named {label}')
env = found[0].setdefault('EnvironmentVariables', {})
for pair in pairs:
    key, sign, value = pair.partition('=')
    if not key or not sign:
        sys.exit(f'edit-job-env: {pair!r}: KEY=VALUE')
    if value:
        env[key] = value
    else:
        env.pop(key, None)
if not env:
    del found[0]['EnvironmentVariables']
with open(path, 'r+b') as f:   # the file keeps its owner and mode
    f.write(plistlib.dumps(d, fmt=plistlib.FMT_BINARY)); f.truncate()
print(f'{label}: environment {env}')
