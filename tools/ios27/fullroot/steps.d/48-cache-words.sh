#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 48-cache-words.sh ROOT : the single words of Apple's shared cache that this port changes, on the Pixel 10's root (DEVICE=frankel only: the
# S9's cache pipeline does it from its own list). Without them no wallpaper is ever stored (HFS+ has no file protection to ask for) and
# Core Image, asked by a program without a Metal device, answers nil: symbols, scaled icons and blurred wallpapers stay empty.
#   CACHE_WORDS=FILE   "ADDRESS EXPECTED NEW note" a line. Default ../../pixel/cache-words-BUILD.txt, BUILD read from the root
# A note that starts with "cpu:" marks a word that is right only while the CPU draws (84-ca-software's switch: CA_SOFTWARE, or 79-pvr-metal's
# ENABLE_PVR_METAL); with the GPU the expected word is put back.
# A word that is neither the expected nor the new one stops the step, before any is written. Safe to run again.
set -euo pipefail
R=${1:?usage: 48-cache-words.sh ROOT}; H=$(cd "$(dirname "$0")" && pwd); PY=${PY:-python3}
[[ ${DEVICE:-starlte} == frankel ]] || { echo "48-cache-words: not for ${DEVICE:-starlte}"; exit 0; }
B=$("$PY" -I -c 'import plistlib,sys; print(plistlib.load(open(sys.argv[1], "rb"))["ProductBuildVersion"])' "$R/System/Library/CoreServices/SystemVersion.plist")
L=${CACHE_WORDS:-$H/../../pixel/cache-words-$B.txt}; C=$R/System/Library/Caches/com.apple.dyld
[[ -f $L ]] || { echo "48-cache-words: no list for iOS build $B ($L): ../../speed/samecode.py finds the words" >&2; exit 1; }
SOFT=${CA_SOFTWARE:-$([[ ${ENABLE_PVR_METAL:-0} == 1 ]] && echo 0 || echo 1)}
n=0
for pass in --dry-run ''; do
	while read -r va was new note; do
		[[ -n $va && $va != \#* ]] || continue
		if [[ $note == cpu:* && $SOFT == 0 ]]; then t=$was was=$new new=$t; fi
		"$PY" -I "$H/../../speed/cachepatch.py" "$C" "$va" "$was" "$new" $pass >/dev/null || { echo "48-cache-words: $va of $L does not hold $was: not this cache" >&2; exit 1; }
		n=$((n + 1))
	done < "$L"
done
echo "48-cache-words: $((n / 2)) words for $B"
