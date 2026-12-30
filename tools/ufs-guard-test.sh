#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The write guard of the phone's flash (drivers/storage/ufs/guard/hakios.ufs_guard.h, hakios.ufs_guard_gpt.h, the Pixel 10's list
# hakios.ufs_guard_frankel.h) on this machine: tools/ufs_guard_test.c built against them under the address and
# undefined-behaviour sanitizers, and run; then against broken copies, one mistake in each, every one of which must compile
# and must fail.
# usage: tools/ufs-guard-test.sh
set -e
cd "$(dirname "$0")/.."
src=drivers/storage/ufs/guard
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {
	${CC:-cc} -std=c11 -D_DEFAULT_SOURCE -O1 -g -Wall -Wextra -Werror $3 -fsanitize=address,undefined -fno-sanitize-recover=all \
		-I "$1" tools/ufs_guard_test.c -o "$2"
}
build "$src" "$tmp/good"
"$tmp/good"
G=hakios.ufs_guard.h T=hakios.ufs_guard_gpt.h F=hakios.ufs_guard_frankel.h
n=0
while IFS='@' read -r f from to; do
	[ -n "$f" ] || continue
	n=$((n + 1))
	case $f in G) f=$G ;; T) f=$T ;; F) f=$F ;; esac
	rm -rf "$tmp/m"; mkdir "$tmp/m"; cp "$src/$G" "$src/$T" "$src/$F" "$tmp/m/"
	python3 - "$src/$f" "$tmp/m/$f" "$from" "$to" <<'PY' || exit 1
import sys
text = open(sys.argv[1]).read()
if text.count(sys.argv[3]) != 1:
    sys.exit('ufs-guard-test: a mistake to plant is in the source %d times, not once: %s' % (text.count(sys.argv[3]), sys.argv[3]))
open(sys.argv[2], 'w').write(text.replace(sys.argv[3], sys.argv[4]))
PY
	build "$tmp/m" "$tmp/broken" -w || { echo "ufs-guard-test: broken copy $n ($f: $from) does not compile"; exit 1; }
	if timeout 60 "$tmp/broken" > "$tmp/out" 2>&1; then echo "ufs-guard-test: broken copy $n ($f: $from -> $to) PASSED"; exit 1; fi
	echo "ufs-guard-test: broken copy $n ($f: $from): caught"
done <<'M'
G@if (lun >= 0x80) {@if (lun >= 0xc0) {
G@if (!g->armed || g->allowed_count == 0) {@if (g->allowed_count == 0) {
G@return lun != g->lun ? UFS_GUARD_OTHER_UNIT : UFS_GUARD_PASS;@return lun > g->lun ? UFS_GUARD_OTHER_UNIT : UFS_GUARD_PASS;
G@if (rule != UFS_GUARD_PASS) {@if (rule == UFS_GUARD_WELL_KNOWN) {
G@if (lba < g->usable_first || lba@if (lba < g->usable_first - 1 || lba
G@blocks - 1 > g->usable_last - lba) {@blocks > g->usable_last - lba + 2) {
G@if (ufs_guard_meets(lba, blocks, g->denied[i].first, g->denied[i].blocks)) {@if (ufs_guard_inside(lba, blocks, g->denied[i].first, g->denied[i].blocks)) {
G@inside |= ufs_guard_inside(@inside |= ufs_guard_meets(
G@if (!inside) {@if (!inside && lba == 0) {
G@return g->stopped ? UFS_GUARD_STOPPED : UFS_GUARD_PASS;@return UFS_GUARD_PASS;
G@blocks <= count - (lba - first);@blocks <= count;
G@(lba >= first ? lba - first < count@(lba >= first ? lba - first <= count
G@first - lba < blocks);@first - lba <= blocks);
G@return ufs_guard_write_rule(g, lun, ufs_guard_be(cdb + 2, 4), ufs_guard_be(cdb + 7, 2));@return ufs_guard_write_rule(g, lun, ufs_guard_be(cdb + 2, 4), cdb[8]);
G@ufs_guard_be(cdb + 2, 8), ufs_guard_be(cdb + 10, 4));@ufs_guard_be(cdb + 6, 4), ufs_guard_be(cdb + 10, 4));
G@ufs_guard_be(cdb + 2, 8), ufs_guard_be(cdb + 10, 4));@ufs_guard_be(cdb + 2, 8), ufs_guard_be(cdb + 12, 2));
G@return upiu[5] == 0x01 || !g->armed ?@return upiu[5] != 0x01 || !g->armed ?
G@if (type != 0x01) {@if (type == 0x04) {
G@return ufs_guard_unit_rule(g, lun);@return UFS_GUARD_PASS;
G@return g->armed ? UFS_GUARD_NEVER_SENT : UFS_GUARD_PASS;@return UFS_GUARD_PASS;
G@case 0x9e:                              /* SERVICE ACTION IN(16) */@case 0x9e: case 0x42:
G@case 0x9e:                              /* SERVICE ACTION IN(16) */@case 0x9e: case 0x04:
G@case 0x9e:                              /* SERVICE ACTION IN(16) */@case 0x9e: case 0x3b:
G@case 0x9e:                              /* SERVICE ACTION IN(16) */@case 0x9e: case 0x93:
G@case 0x9e:                              /* SERVICE ACTION IN(16) */@case 0x9e: case 0xba:
G@if (ufs_guard_never(d, name)) {@if (false && ufs_guard_never(d, name)) {
G@if (!ufs_guard_listed(d->own, d->own_count, name)) {@if (false && !ufs_guard_listed(d->own, d->own_count, name)) {
G@if (g->allowed_count == UFS_GUARD_ALLOWED) {@if (g->allowed_count > UFS_GUARD_ALLOWED) {
G@if (found != NULL) {@if (found == t->entry) {
G@if (strcmp(t->entry[k].name, name) != 0) {@if (false) {
G@if (units[lun].boot_lun_id != 0 || @if (
G@units[lun].write_protect != 0 || @
G@if (g->allowed_count != 0 && lun != g->lun) {@if (false) {
G@if (strcmp(g->allowed[i].name, name) == 0) {@if (false) {
G@if (g->device == NULL || g->armed || g->stopped) {@if (g->device == NULL) {
G@for (const char *next = names; next != NULL && why == NULL;) {@for (const char *next = names; next != NULL;) {
G@if (ufs_guard_never(g->device, t->entry[i].name)) {@if (i == 0 && ufs_guard_never(g->device, t->entry[i].name)) {
G@g->usable_last = t->last;@g->usable_last = t->unit_blocks - 1;
G@(d->slots_are_theirs && ufs_guard_slotted(name)) ||@
G@(ufs_guard_slotted(name) && ufs_guard_glob(name, n - 2, list[i]))@false
G@ufs_guard_lower(pattern[p]) == ufs_guard_lower(name[i])@pattern[p] == name[i]
G@if (n >= UFS_GUARD_NAME - 4 || @if (
G@t->first != g->usable_first || @
G@if (same != 1) {@if (false) {
G@return denied == g->denied_count;@return true;
T@if (memcmp(b, "EFI PART", 8) != 0) {@if (memcmp(b, "EFI", 3) != 0) {
T@if (crc != (uint32_t)ufs_guard_le(b + 16, 4)) {@if (crc == 0) {
T@size < 92 || size > UFS_GUARD_BLOCK@size < 92
T@if (h->own != lba) {@if (h->own > lba) {
T@h->count > UFS_GUARD_ENTRIES@h->count > 4096
T@if (h->first > h->last || h->last >= unit_blocks) {@if (h->first > h->last || h->last > unit_blocks) {
T@p->other != unit_blocks - 1 ||@
T@b->other != 1) {@false) {
T@p->first != b->first ||@
T@p->last != b->last || @
T@p->entries_crc != b->entries_crc ||@
T@p->entries >= p->first || p->first - p->entries < blocks@p->entries >= p->first || p->first - p->entries < 1
T@if (b->entries <= b->last || @if (
T@b->own - b->entries < blocks) {@false) {
T@if (crc32(0, e, h->count * UFS_GUARD_ENTRY) != h->entries_crc) {@if (false) {
T@last > h->last) {@last > h->last + 1) {
T@if (first < h->first || @if (
T@if (ufs_guard_meets(first, last - first + 1,@if (ufs_guard_meets(first, 1,
T@r->blocks = last - first + 1;@r->blocks = last - first + 2;
T@return a->mbr_crc == b->mbr_crc && @return 
T@a->backup_crc == b->backup_crc &&@
T@a->entries_crc == b->entries_crc && @
F@"userdata*", @
F@"super*", @
F@"metadata*", @
F@"misc*", @
F@"persist*", @
F@"boot*", @
F@"init_boot*", @
F@"vendor*", @
F@"vbmeta*", @
F@"dtb*", @
F@"bl*", @
F@"abl*", @
F@"pbl*", @
F@"*efs*", @
F@"modem*", @
F@"frp*", @
F@"devinfo*", @
F@"scion*", "ios*",@"*", "ios*",
F@.slots_are_theirs = true,@.slots_are_theirs = false,
G@rpmb_read && lun == UFS_GUARD_RPMB_UNIT &&@lun == UFS_GUARD_RPMB_UNIT &&
G@(cdb[0] == 0xb5 || cdb[0] == 0xa2)@(cdb[0] == 0xb5)
G@cdb[1] == 0xec@cdb[1] != 0xec
M
echo "ufs-guard-test: ok ($n broken copies caught)"
