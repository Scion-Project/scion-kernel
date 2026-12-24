#!/bin/bash
# 84-ca-software.sh ROOT : CoreAnimation without a GPU (DEVICE=frankel only; the S9 has 80-metal-ca).
# With no Metal device, backboardd draws with CoreAnimation's software renderer. Layers that ask for asynchronous drawing (the Lock
# Screen's swipe up) then end in an assertion of CA::OGL::Context::push_surface and backboardd aborts (QEMU, 22 December 2026).
# CoreAnimation's own switch, CA_DISABLE_ASYNCHRONOUS, turns that drawing off.
# That renderer has no Liquid Glass either: a tab bar was one torn grey pill and nothing else. SwiftUI's feature flag Solarium, which UIKit
# asks too, gives the bars from before it (and a white dock); the override file is the owner's way to change a flag (as lsd-extkit does for ExtensionKit).
# CA_SOFTWARE=0 takes both out again: do that once the PowerVR driver draws.
set -euo pipefail
R=${1:?usage: 84-ca-software.sh ROOT}; H=$(cd "$(dirname "$0")" && pwd)
[[ ${DEVICE:-starlte} == frankel ]] || { echo "84-ca-software: not for ${DEVICE:-starlte}"; exit 0; }
[[ -n ${CA_SOFTWARE:-} ]] || CA_SOFTWARE=$([[ ${ENABLE_PVR_METAL:-0} == 1 ]] && echo 0 || echo 1)   # 79-pvr-metal's switch decides
case $CA_SOFTWARE in 1) V=1;; 0) V=;; *) echo "84-ca-software: CA_SOFTWARE=$CA_SOFTWARE: 0 or 1" >&2; exit 1;; esac
${PY:-/usr/bin/python3} "$H/edit-job-env.py" "$R" com.apple.backboardd "CA_DISABLE_ASYNCHRONOUS=$V"
"${PY:-/usr/bin/python3}" -I - "$R/private/var/preferences/FeatureFlags/Domain/SwiftUI.plist" "$CA_SOFTWARE" <<'P'
import os, plistlib, sys
path, soft = sys.argv[1], sys.argv[2] == '1'
old = plistlib.load(open(path, 'rb')) if os.path.exists(path) else {}
new = {k: v for k, v in old.items() if k != 'Solarium'} | ({'Solarium': {'Enabled': False}} if soft else {})
if new and new != old:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f: plistlib.dump(new, f)
elif not new and old:
    os.remove(path)
print('84-ca-software: Liquid Glass %s' % ('off' if soft else 'as Apple has it'))
P
