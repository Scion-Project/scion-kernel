#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 49-wallpaper-png.sh ROOT : Apple's wallpaper layers as PNG data, under their own names (DEVICE=frankel only: the S9's overlay brings its own,
# 30-overlay.sh). Without Apple's video decoder a HEIC is decoded in software, tile by tile (512 x 512), and CMPhoto refuses the tile at the
# picture's edge: ImageIO says "decodeImageImp failed - NULL _blockArray", the layer stays empty and the wallpaper black. ImageIO goes by a
# file's content, not by its name. Written in place: the layers are hard links between the collections, and stay so. Needs a Mac's sips;
# a file that is no HEIC (PNG already) is left alone, so the step may run again.
#   SIPS=PROGRAM   another program with sips's arguments (the test's)
set -euo pipefail
R=${1:?usage: 49-wallpaper-png.sh ROOT}; W=$R/Library/Wallpaper; SIPS=${SIPS:-/usr/bin/sips}
[[ ${DEVICE:-starlte} == frankel ]] || { echo "49-wallpaper-png: not for ${DEVICE:-starlte}"; exit 0; }
[[ -d $W ]] || { echo "49-wallpaper-png: no /Library/Wallpaper"; exit 0; }
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; n=0
while IFS= read -r -d '' f; do
	[[ $(dd if="$f" bs=1 skip=4 count=4 2>/dev/null | tr -d '\0') == ftyp ]] || continue
	"$SIPS" -s format png "$f" --out "$T/p.png" >/dev/null 2>&1 && [[ $(dd if="$T/p.png" bs=1 skip=1 count=3 2>/dev/null) == PNG ]] ||
		{ echo "49-wallpaper-png: ${f#"$R"} could not be read" >&2; exit 1; }
	cat "$T/p.png" > "$f"; rm "$T/p.png"; n=$((n + 1))
done < <(find "$W" -type f -iname '*.heic' -print0)
echo "49-wallpaper-png: $n layers written as PNG"
