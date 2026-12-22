#!/bin/sh
# SPDX-License-Identifier: MIT-0
# A UFS host's inline encryption (drivers/storage/ufs/crypto/hakios.ufshc_crypto.h) on this machine: tools/ufs_crypto_test.c built
# against it under the address and undefined-behaviour sanitizers, and run; then against broken copies, one mistake in each,
# every one of which must compile and must fail.
# usage: tools/ufs-crypto-test.sh
set -e
cd "$(dirname "$0")/.."
src=drivers/storage/ufs/crypto H=hakios.ufshc_crypto.h
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {
	${CC:-cc} -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
		-I "$1" tools/ufs_crypto_test.c -o "$2"
}
build "$src" "$tmp/good"
"$tmp/good"
mkdir "$tmp/m"
n=0
while IFS='@' read -r from to; do
	[ -n "$from" ] || continue
	n=$((n + 1))
	python3 - "$src/$H" "$tmp/m/$H" "$from" "$to" <<'PY' || exit 1
import sys
text = open(sys.argv[1]).read()
if text.count(sys.argv[3]) != 1:
    sys.exit('ufs-crypto-test: a mistake to plant is in the source %d times, not once: %s' % (text.count(sys.argv[3]), sys.argv[3]))
open(sys.argv[2], 'w').write(text.replace(sys.argv[3], sys.argv[4]))
PY
	build "$tmp/m" "$tmp/broken" || { echo "ufs-crypto-test: broken copy $n ($from) does not compile"; exit 1; }
	if "$tmp/broken" > "$tmp/out" 2>&1; then echo "ufs-crypto-test: broken copy $n ($from -> $to) PASSED"; exit 1; fi
	echo "ufs-crypto-test: broken copy $n ($from): caught"
done <<'M'
(0x104 + 4 * (n))@(0x100 + 4 * (n))
#define UTRD_CE                 (1u << 23)@#define UTRD_CE                 (1u << 24)
#define UFSHC_CRYPTO_CFG_ON     (1u << 31)@#define UFSHC_CRYPTO_CFG_ON     (1u << 30)
c->count = ccap & 0xff;@c->count = ccap & 0x7f;
((ccap >> 8) & 0xff) + 1;@((ccap >> 8) & 0xff);
(ccap >> 24) * 0x100;@(ccap >> 24) * 0x80;
if (c->count == 0) {@if (false) {
if (c->count > UFSHC_CRYPTOCAP_MAX) {@if (c->count > UFSHC_CRYPTOCAP_MAX + 1) {
if (c->slots_at < (uint32_t)UFSHC_CRYPTOCAP(c->count)) {@if (c->slots_at < 0x100) {
(uint8_t)(reg >> 8);@(uint8_t)(reg >> 9);
(uint8_t)(reg >> 16);@(uint8_t)(reg >> 17);
{ 0, 128, 192, 256, 512 }@{ 0, 128, 256, 192, 512 }
bytes % UFSHC_CRYPTO_UNIT == 0 && @
n < 0x100 && @n < 0x80 &&
 && (n & (n - 1)) == 0@
c->cap[i].algorithm == UFSHC_CRYPTO_AES_XTS && @c->cap[i].algorithm <= 2 && 
c->cap[i].key == UFSHC_CRYPTO_KEY_256 &&@
(c->cap[i].units & unit) != 0@(c->cap[i].units | unit) != 0
i < c->count && i < UFSHC_CRYPTOCAP_MAX@i < UFSHC_CRYPTOCAP_MAX
(uint32_t)cap >= c->count || @
 || (c->cap[cap].units & unit) == 0@
(uint32_t)cap << 8@(uint32_t)cap << 9
slot >= c->slots@slot > c->slots
(utrd[0] & (UTRD_CE | UTRD_CCI_MASK)) != 0@(utrd[0] & UTRD_CE) != 0
 || utrd[1] != 0@
 || utrd[3] != 0@
utrd[0] |= UTRD_CE | slot;@utrd[0] |= slot;
utrd[1] = (uint32_t)unit;@utrd[1] = (uint32_t)(unit >> 32);
(uint32_t)(unit >> 32);@0;
M
echo "ufs-crypto-test: ok ($n broken copies caught)"
