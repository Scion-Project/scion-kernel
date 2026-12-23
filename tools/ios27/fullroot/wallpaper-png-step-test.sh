#!/bin/bash
# SPDX-License-Identifier: MIT-0
# wallpaper-png-step-test.sh : steps.d/49-wallpaper-png.sh on a synthetic root, with a stand-in for sips (no Apple files)
set -euo pipefail
H=$(cd "$(dirname "$0")" && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; C="$T/r/Library/Wallpaper/A b/x.ca"
ok() { echo "ok   $1"; }; bad() { echo "FAIL $1"; exit 1; }
printf '#!/bin/bash\n# -s format png IN --out OUT\n! grep -q broken "$4" || exit 1\n(printf "\\211PNG:"; cat "$4") > "$6"\n' > "$T/sips"; chmod +x "$T/sips"
step() { DEVICE=${D:-frankel} SIPS=$T/sips bash "$H/steps.d/49-wallpaper-png.sh" "$T/r"; }
mkdir -p "$C"; printf '\0\0\0\040ftypheic one' > "$C/One.HEIC"; ln "$C/One.HEIC" "$C/same.heic"; printf '\211PNG two' > "$C/Two.HEIC"; printf '\0\0\0\040ftypheic' > "$C/not.txt"
before=$(cat "$T/r/Library/Wallpaper"/*/*/* | tr '\0' 0)
D=starlte step >/dev/null; [[ $(cat "$T/r/Library/Wallpaper"/*/*/* | tr '\0' 0) == "$before" ]] && ok "another phone: nothing changed" || bad "changed for another phone"
[[ $(step) == *": 1 layers"* ]] && ok "one HEIC under two names: written once" || bad "the count"
[[ $(tr -d '\0' < "$C/One.HEIC") == $'\211PNG: ftypheic one' && $C/One.HEIC -ef $C/same.heic ]] && ok "PNG data, still one file" || bad "content or link"
[[ $(cat "$C/Two.HEIC") == $'\211PNG two' && $(tr -d '\0' < "$C/not.txt") == ' ftypheic' ]] && ok "a PNG and another kind of file left alone" || bad "touched another file"
[[ $(step) == *": 0 layers"* ]] && ok "again: nothing to do" || bad "not idempotent"
printf '\0\0\0\040ftypheic broken' > "$C/Bad.HEIC"; if step 2>/dev/null; then bad "an unreadable layer, and no word"; fi
[[ $(tr -d '\0' < "$C/Bad.HEIC") == ' ftypheic broken' ]] && ok "an unreadable layer: the step stops, the file is as it was" || bad "the unreadable file changed"
rm -r "$T/r/Library"; mkdir -p "$T/r"; step >/dev/null && ok "a root without wallpapers: nothing done"
echo "wallpaper-png-step-test: all passed"
