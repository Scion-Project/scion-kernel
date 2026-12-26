#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The four tests of the Pixel 10's Metal driver that need Mesa, each once and without its planted mistakes: what every pull
# request waits for (ci/scion-ci/linux-only). The mistakes are the four's own steps in check.yml.
# usage: pvr-metal/tests/pvr-quick-test.sh     (MESA_OUT: as theirs)
set -e
cd "$(dirname "$0")"
export PVR_ONCE=1 PVR_METAL_REQUIRE_MESA=1
for t in nir driver sweep compare; do
	sh "pvr-$t-test.sh"
done
