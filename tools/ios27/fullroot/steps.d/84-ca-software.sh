#!/bin/bash
# 84-ca-software.sh ROOT : CoreAnimation without a GPU (DEVICE=frankel only; the S9 has 80-metal-ca).
# With no Metal device, backboardd draws with CoreAnimation's software renderer. Layers that ask for asynchronous drawing (the Lock
# Screen's swipe up) then end in an assertion of CA::OGL::Context::push_surface and backboardd aborts (QEMU, 22 December 2026).
# CoreAnimation's own switch, CA_DISABLE_ASYNCHRONOUS, turns that drawing off. CA_SOFTWARE=0 takes the switch out again: do that
# once the PowerVR driver draws.
set -euo pipefail
R=${1:?usage: 84-ca-software.sh ROOT}; H=$(cd "$(dirname "$0")" && pwd)
[[ ${DEVICE:-starlte} == frankel ]] || { echo "84-ca-software: not for ${DEVICE:-starlte}"; exit 0; }
[[ -n ${CA_SOFTWARE:-} ]] || CA_SOFTWARE=$([[ ${ENABLE_PVR_METAL:-0} == 1 ]] && echo 0 || echo 1)   # 79-pvr-metal's switch decides
case $CA_SOFTWARE in 1) V=1;; 0) V=;; *) echo "84-ca-software: CA_SOFTWARE=$CA_SOFTWARE: 0 or 1" >&2; exit 1;; esac
${PY:-/usr/bin/python3} "$H/edit-job-env.py" "$R" com.apple.backboardd "CA_DISABLE_ASYNCHRONOUS=$V"
