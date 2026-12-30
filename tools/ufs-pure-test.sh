#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The UFS driver's pure parts (drivers/storage/ufs/host/hakios.ufshc_sense.h: the sense data of a response, and what is done about it; hakios.ufs_gpt.h:
# a unit's GPT header) on this machine: tools/ufs_pure_test.c built against them under the address and undefined-behaviour
# sanitizers, and run; then against broken copies of the headers, each of which must fail.
# usage: tools/ufs-pure-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {
	${CC:-cc} -std=c11 -D_DEFAULT_SOURCE -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
		-I "$1" tools/ufs_pure_test.c -o "$2"
}
mkdir "$tmp/src"; cp drivers/storage/ufs/host/hakios.ufshc_sense.h drivers/storage/ufs/partition/hakios.ufs_gpt.h "$tmp/src/"
build "$tmp/src" "$tmp/good"
"$tmp/good"
n=0
for m in \
	'hakios.ufshc_sense.h|sense_len > seg - 2|sense_len > seg' \
	'hakios.ufshc_sense.h|sense_len >= 14|sense_len >= 13' \
	'hakios.ufshc_sense.h|== 0x73|== 0x74' \
	'hakios.ufshc_sense.h|*ascq = sense\[13\]|*ascq = sense[12]' \
	'hakios.ufshc_sense.h|case 0x7: |case 0x17: ' \
	'hakios.ufshc_sense.h|case 0x28: |case 0x18: ' \
	'hakios.ufshc_sense.h|case 0x6: |case 0x3: ' \
	'hakios.ufshc_sense.h|ascq == 0x01 ?|ascq <= 0x02 ?' \
	'hakios.ufshc_sense.h|key == 0x6 \&\& asc|key != 0x2 \&\& asc' \
	'hakios.ufs_gpt.h|hsize > 4096|hsize > 8192' \
	'hakios.ufs_gpt.h|g->backup <= g->last|g->backup < g->last' \
	'hakios.ufs_gpt.h|g->count > 256|g->count > 512' \
	'hakios.ufs_gpt.h|*(uint32_t \*)(h + 16) = 0;|;' \
	'hakios.ufs_gpt.h|g->first - g->elba < g->tblocks|g->first - g->elba < 1'; do
	n=$((n + 1))
	f=${m%%|*}; rest=${m#*|}; from=${rest%%|*}; to=${rest#*|}
	rm -rf "$tmp/m"; mkdir "$tmp/m"; cp "$tmp/src/"* "$tmp/m/"
	sed "s/$from/$to/" "$tmp/src/$f" > "$tmp/m/$f"
	if cmp -s "$tmp/src/$f" "$tmp/m/$f"; then echo "ufs-pure-test: broken copy $n ($f: $from) changed nothing"; exit 1; fi
	build "$tmp/m" "$tmp/broken"
	if timeout 60 "$tmp/broken" > "$tmp/out" 2>&1; then echo "ufs-pure-test: broken copy $n ($f: $from -> $to) PASSED"; exit 1; fi
	echo "ufs-pure-test: broken copy $n ($f: $from -> $to): caught ($(grep -c FAIL "$tmp/out") checks failed$(grep -q Sanitizer "$tmp/out" && echo ", the sanitizer stopped it"))"
done
echo "ufs-pure-test: ok ($n broken copies caught)"
