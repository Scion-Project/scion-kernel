#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 91-wifid.sh ROOT [undo] : launchd may start iOS's Wi-Fi daemon on the Pixel 10 (DEVICE=frankel only; the S9 has 91-wifi, with its
# firmware). iOS's job for wifid is limited to device trees with a wlan node, which this phone's has not; tools/ios27/wifi/
# 62-wifid-loadable.sh takes the limit out. No firmware goes in: the kernel reads the phone's own (lga_wifi=, docs/pixel10-wifi.md).
#   ENABLE_WIFI=1  on; off by default, until lga_wifi=5 has made a network on the phone.   undo: the limit put back.
# NOT run on a phone.
set -euo pipefail
. "$(cd "$(dirname "$0")/.." && pwd)/feature.sh"
[[ ${DEVICE:-starlte} == frankel ]] || { echo "91-wifid: not for ${DEVICE:-starlte}"; exit 0; }
export ENABLE_WIFI=${ENABLE_WIFI:-0}
feature_setup 91-wifid WIFI
feature_apply() { WIFI_WIFID=1 bash "$FEATURE_SK/tools/ios27/wifi/62-wifid-loadable.sh" "$R"; }
feature_undo() { bash "$FEATURE_SK/tools/ios27/wifi/62-wifid-loadable.sh" "$R" undo; }
feature_main "$@"
