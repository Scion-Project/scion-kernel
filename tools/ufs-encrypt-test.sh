#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The encrypted partition of a flash that holds another system (drivers/storage/ufs/crypto/hakios.ufs_encrypt.h, which commands go
# through this kernel's key slot; hakios.ufs_encrypt_open.h, the record of the key, opening and making) on this machine:
# tools/ufs_encrypt_test.c built against them under the address and undefined-behaviour sanitizers, and run; then against
# broken copies, one mistake in each, every one of which must compile and must fail.
# usage: tools/ufs-encrypt-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# the headers name each other by "..." as in the kernel, where they are in one folder: so they are here
src=$tmp/src
mkdir "$src"
for d in crypto guard host; do cp drivers/storage/ufs/$d/hakios.ufs*.h "$src/"; done
build() {
	${CC:-cc} -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
		-I "$1" tools/ufs_encrypt_test.c -o "$2"
}
build "$src" "$tmp/good"
"$tmp/good"
n=0
while IFS='@' read -r file from to; do
	[ -n "$file" ] || continue
	n=$((n + 1))
	rm -rf "$tmp/m"
	cp -r "$src" "$tmp/m"
	python3 - "$src/hakios.$file.h" "$tmp/m/hakios.$file.h" "$from" "$to" <<'PY' || exit 1
import sys
text = open(sys.argv[1]).read()
if text.count(sys.argv[3]) != 1:
    sys.exit('ufs-encrypt-test: a mistake to plant is in the source %d times, not once: %s' % (text.count(sys.argv[3]), sys.argv[3]))
open(sys.argv[2], 'w').write(text.replace(sys.argv[3], sys.argv[4]))
PY
	build "$tmp/m" "$tmp/broken" || { echo "ufs-encrypt-test: broken copy $n ($from) does not compile"; exit 1; }
	if FIRST_FAILURE=1 timeout 60 "$tmp/broken" > "$tmp/out" 2>&1; then echo "ufs-encrypt-test: broken copy $n ($from -> $to) PASSED"; exit 1; fi
	echo "ufs-encrypt-test: broken copy $n ($from): caught"
done <<'M'
ufs_encrypt@cdb[0] != 0x2a && !sixteen)@cdb[0] != 0x2a)
ufs_encrypt@(cdb[0] & 0x02) != 0@(cdb[0] & 0x80) != 0
ufs_encrypt@(sixteen ? 14 : 9)@(sixteen ? 12 : 9)
ufs_encrypt@lun == k->lun; i++@lun < 8; i++
ufs_encrypt@i < k->parts && i < UFS_ENCRYPT_PARTS && lun@i < 1 && i < k->parts && lun
ufs_encrypt@: first - lba < blocks@: first - lba <= blocks
ufs_encrypt@lba - first < k->part[i].blocks@lba - first <= k->part[i].blocks
ufs_encrypt@ || unit != 0, right@, right
ufs_encrypt@return asked ? "encryption asked for where nothing is encrypted" : NULL;@return NULL;
ufs_encrypt@lba < k->part[part].first || blocks == 0@lba < k->part[part].first
ufs_encrypt@ || blocks > size - (lba - k->part[part].first)@
ufs_encrypt@== (UTRD_CE | k->slot) && unit@!= 0 && unit
ufs_encrypt@ && unit == at;@;
ufs_encrypt@		if (asked) {@		if (asked && write) {
ufs_encrypt@write && !(k->making && k->state == UFS_ENCRYPT_CLOSED)@write && !k->making
ufs_encrypt@!(k->making && k->state == UFS_ENCRYPT_CLOSED)@(k->state != UFS_ENCRYPT_CLOSED)
ufs_encrypt@at != UFS_ENCRYPT_WITNESS(size) || blocks != 1@blocks != 1
ufs_encrypt@at != UFS_ENCRYPT_WITNESS(size) || blocks != 1@at != UFS_ENCRYPT_WITNESS(size)
ufs_encrypt@if (!write && !asked) {@if (!asked) {
ufs_encrypt@!right || k->state < UFS_ENCRYPT_PROVING@!right
ufs_encrypt@return write && !(k->making && k->state == UFS_ENCRYPT_PROVING) ? "a write over the witness" : NULL;@return NULL;
ufs_encrypt@blocks > UFS_ENCRYPT_WITNESS(size) - at@blocks > size - at
ufs_encrypt@k->state == UFS_ENCRYPT_LOOKING && !write && !asked@k->state == UFS_ENCRYPT_LOOKING && !asked
ufs_encrypt@k->state == UFS_ENCRYPT_LOOKING && !write && !asked@k->state <= UFS_ENCRYPT_CLOSED && !write && !asked
ufs_encrypt@if (k->state != UFS_ENCRYPT_OPEN) {@if (k->state < UFS_ENCRYPT_PROVING) {
ufs_encrypt@return right ? NULL :@return right || !asked ? NULL :
ufs_encrypt@return right ? NULL :@return right || !write ? NULL :
ufs_encrypt@*dw0 |= UTRD_CE | k->slot;@*dw0 |= UTRD_CE;
ufs_encrypt@		*unit = lba;@		*unit = lba + 1;
ufs_encrypt@? k->state == UFS_ENCRYPT_OPEN :@? k->state >= UFS_ENCRYPT_PROVING :
ufshc_upiu@return why != NULL ? why : hc_refusal(@return why != NULL && p->guard == NULL ? why : hc_refusal(
ufshc_upiu@p->encrypt != NULL ? c->dw0 & ~(UTRD_CE | UTRD_CCI_MASK) : c->dw0, p, false)@c->dw0, p, false)
ufshc_crypto@#define UTRD_CE                 (1u << 23)@#define UTRD_CE                 (1u << 24)
ufs_encrypt_open@	if ((uint32_t)ufs_encrypt_get(b + UFS_RECORD_CRC, 4) != ufs_record_crc(b)) {@	if (false) {
ufs_encrypt_open@if (ufs_encrypt_get(b + 8, 4) != UFS_RECORD_VERSION || @if (
ufs_encrypt_open@ || ufs_encrypt_get(b + 12, 4) != UFS_ENCRYPT_BLOCK) {@) {
ufs_encrypt_open@if (ufs_encrypt_get(b + 16, 8) != blocks) {@if (blocks == 0) {
ufs_encrypt_open@*length == 0 || *length > UFS_RECORD_KEY_MAX ?@*length == 0 ?
ufs_encrypt_open@*length == 0 || *length > UFS_RECORD_KEY_MAX ?@*length > UFS_RECORD_KEY_MAX ?
ufs_encrypt_open@if (blocks < 4 * UFS_ENCRYPT_LOOK) {@if (blocks == 0) {
ufs_encrypt_open@return UFS_FOUND_DAMAGED;       /* (not@return UFS_FOUND_CLEAR;         /* (not
ufs_encrypt_open@bad[0] == NULL && bad[1] == NULL && memcmp@false && memcmp
ufs_encrypt_open@if (bad[0] == NULL || bad[1] == NULL) {@if (bad[0] == NULL) {
ufs_encrypt_open@if (memcmp(w->record[i], "SCIONKEY", 8) == 0) {@if (blocks == 0) {
ufs_encrypt_open@*why = o->read(o->ctx, 0, UFS_ENCRYPT_LOOK@*why = o->read(o->ctx, 1, UFS_ENCRYPT_LOOK
ufs_encrypt_open@		if (*why == NULL && ufs_encrypt_zeros(w->look, sizeof(w->look))) {@		if (*why == NULL) {
ufs_encrypt_open@*why == NULL && ufs_encrypt_zeros(w->back, sizeof(w->back)) &&@*why == NULL &&
ufs_encrypt_open@ufs_encrypt_zeros(w->record[0], sizeof(w->record))@ufs_encrypt_zeros(w->record[0], sizeof(w->record[0]))
ufs_encrypt_open@why = o->write(o->ctx, UFS_ENCRYPT_RECORD(blocks) + (uint64_t)i, w->record[0]);@why = o->write(o->ctx, UFS_ENCRYPT_RECORD(blocks), w->record[0]);
ufs_encrypt_open@why == NULL && memcmp(w->back, w->record[0], UFS_ENCRYPT_BLOCK) != 0@why == NULL && blocks == 0
ufs_encrypt_open@memcmp(w->back, w->witness, UFS_ENCRYPT_BLOCK) == 0 || ufs@ufs
ufs_encrypt_open@if (why == NULL && memcmp(w->back, w->witness, UFS_ENCRYPT_BLOCK) != 0) {@if (blocks == 0) {
ufs_encrypt_open@o->state(o->ctx, UFS_ENCRYPT_PROVING, false);@o->state(o->ctx, UFS_ENCRYPT_PROVING, first);
ufs_encrypt_open@first = why == NULL && ufs_encrypt_zeros(w->look, sizeof(w->look));@first = why == NULL;
ufs_encrypt_open@if (found == UFS_FOUND_NOTHING) {@if (found != UFS_FOUND_RECORD) {
ufs_encrypt_open@why == NULL ? UFS_ENCRYPT_OPEN : UFS_ENCRYPT_CLOSED@UFS_ENCRYPT_OPEN
M
echo "ufs-encrypt-test: ok ($n broken copies caught)"
