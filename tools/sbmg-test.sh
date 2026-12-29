#!/bin/sh
# SPDX-License-Identifier: MIT-0
# backboardd's MobileGestalt switch, bb_mg (tools/ios27/brightness/sbmg.h): tools/sbmg_test.c under ASan/UBSan; then
# broken copies of the header must each fail.
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
h=tools/ios27/brightness/sbmg.h
cc -std=c99 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all tools/sbmg_test.c -o "$tmp/t"
"$tmp/t"
# each obfuscated name is MobileGestalt's for the plain name before it: base64(md5("MGCopyAnswer" + name)), 22 characters
sed -n '/^static const char \*const sbmg_colour_keys/,/NULL/p' "$h" | grep -o '"[^"]*", "[^"]*"' | tr -d '",' |
while read -r name hash; do
	want=$(printf 'MGCopyAnswer%s' "$name" | openssl md5 -binary | openssl base64 | cut -c1-22)
	[ "$want" = "$hash" ] || { echo "sbmg-test: $name's obfuscated name is $want, the header has $hash"; exit 1; }
done
mkdir -p "$tmp/tools/ios27/brightness"
cp tools/sbmg_test.c "$tmp/tools/"
n=0
broken() {
	n=$((n + 1))
	sed "$1" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then echo "sbmg-test: broken copy $n ($2) did not change the header"; exit 1; fi
	cc -std=c99 -O1 -w "$tmp/tools/sbmg_test.c" -o "$tmp/b$n"
	if timeout 60 "$tmp/b$n" >/dev/null 2>&1; then echo "sbmg-test: broken copy $n ($2) passed"; exit 1; fi
	echo "sbmg-test: broken copy $n fails as it should: $2"
}
broken 's/strcmp(key, sbmg_colour_keys\[i\]) == 0/strncmp(key, sbmg_colour_keys[i], strlen(sbmg_colour_keys[i])) == 0/' "a key matched by its start"
broken 's/return (mode \& SBMG_COLOUR_NOW) != 0 \&\& sbmg_colour_key(key);/return sbmg_colour_key(key);/' "answered with the switch off"
broken 's/return (mode \& SBMG_LOG_SLOW) != 0 \&\& ms >= SBMG_SLOW_MS;/return (mode \& SBMG_LOG_SLOW) != 0 \&\& ms > SBMG_SLOW_MS;/' "the bar itself not reported"
broken 's/return (mode \& SBMG_LOG_SLOW) != 0 \&\& ms/return (mode != 0) \&\& ms/' "reported with bit 1 off"
broken 's|"DeviceRGBColor", "8/tysfSvORoyVg9IE901oQ",|"DeviceRGBColor",|' "the obfuscated name of DeviceRGBColor missing"
broken 's|if (key == NULL) {|if (key == NULL \&\& 0) {|' "no key taken for a key"
echo "sbmg-test: all good"
