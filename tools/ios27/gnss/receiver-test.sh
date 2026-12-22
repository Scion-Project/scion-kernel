#!/bin/bash
# SPDX-License-Identifier: MIT-0
# receiver-test.sh : host test of scion-gnssd's receivers (receiver_loop.c, receiver_s9.c, receiver_kepler.c), under
# ASan/UBSan: the S9's calls in the order they are known to work in, the Pixel 10's against a made-up chip behind a
# made-up device; then mistakes put into copies one at a time, each of which the test must catch.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-cc}
W=$(mktemp -d "${TMPDIR:-/tmp}/receiver.XXXXXX") || exit 1
trap 'rm -rf "$W"' EXIT
FLAGS="-std=c11 -D_DEFAULT_SOURCE -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all"
# without the C library's checked open() and read(), which would go past the made-up ones
DEVICE="-U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -Dopen=dev_open -Dclose=dev_close -Dread=dev_read -Dwrite=dev_write"
ALL="receiver_test.c receiver_loop.c receiver_s9.c nmea_receiver.c receiver_kepler.c nmea_fix.c gpsd_wire.c
	kepler/session.c kepler/chpp.c kepler/betp.c kepler/osp.c"
copy() { mkdir -p "$1/kepler"; cp "$HERE"/*.[ch] "$1/"; cp "$HERE"/kepler/*.[ch] "$1/kepler/"; }
build() { # DIR WARNINGS FILES
	local c dev
	for c in $3; do
		dev=; [ "$c" != receiver_kepler.c ] || dev=$DEVICE
		# shellcheck disable=SC2086
		$CC $FLAGS $2 $dev -I"$1" -I"$HERE/../../../userland/src" -c -o "$1/$(basename "$c" .c).o" "$1/$c" || return 1
	done
	# shellcheck disable=SC2086
	$CC $FLAGS -o "$1/t" "$1"/*.o -lm
}
copy "$W/ok"
build "$W/ok" "-Wall -Wextra -Werror" "$ALL" || { echo "receiver-test: build FAILED"; exit 1; }
timeout 60 "$W/ok/t" || { echo "receiver-test: FAILED"; exit 1; }
fails=0 i=0
while IFS='@' read -r file fault; do
	[ -n "$fault" ] || continue
	i=$((i + 1))
	rm -rf "$W/m"; copy "$W/m"; cp "$W"/ok/*.o "$W/m/"
	sed "$fault" "$HERE/$file" > "$W/m/$file"
	if cmp -s "$W/m/$file" "$HERE/$file"; then echo "FAIL mistake $i did not apply: $file: $fault"; fails=$((fails + 1)); continue; fi
	if ! build "$W/m" "-w" "$file" 2>/dev/null; then echo "FAIL mistake $i does not compile: $file: $fault"; fails=$((fails + 1)); continue; fi
	if timeout 20 "$W/m/t" > "$W/m/out" 2>&1; then echo "FAIL mistake $i NOT caught: $file: $fault"; fails=$((fails + 1)); fi
done <<'MISTAKES'
receiver_loop.c@s/if (searching) l->r->stop();//
receiver_loop.c@s/#define RETRY_START_S   30/#define RETRY_START_S   3/
receiver_loop.c@s/provider_note_rx(RX_OFF); l->retry_s = 0;/provider_note_rx(RX_OFF);/
receiver_loop.c@s/if (searching) provider_note_rx(RX_FAILED);//
receiver_loop.c@s/ \&\& l->retry_s <= 0) {/) {/
receiver_loop.c@s/	provider_set_rx(RX_STARTING);//
receiver_loop.c@s/		provider_set_rx(RX_OFF);/		provider_note_rx(RX_OFF);/
receiver_loop.c@s/		l->since_report_s = 0;//;s/l->since_report_s = 0; l->r->report/l->r->tally(0, 0); l->r->report/
receiver_s9.c@s/gc_poll(2);//
receiver_s9.c@s/gc_poll(5);//
receiver_s9.c@s/if (!powered) {/if (1) {/
receiver_s9.c@s/is_open = powered = false;/is_open = false;/
receiver_s9.c@s/gr_stage(&nmea.rep) >= 3 || //
receiver_s9.c@s/	nr_reset(&nmea);//
nmea_receiver.c@s/#define LEAP_SECONDS 18/#define LEAP_SECONDS 0/
receiver_kepler.c@s/errno == EAGAIN || //
receiver_kepler.c@s/broken = true; broken_errno = errno;/broken_errno = errno;/
receiver_kepler.c@s/		broken = false;//
receiver_kepler.c@s/	kepler_search(&chip, false);//
receiver_kepler.c@s/	kepler_search(&chip, true);//
receiver_kepler.c@s/	(void)kepler_poll(STOP_S);//
receiver_kepler.c@s/if (fd >= 0) close(fd);//
receiver_kepler.c@s/broken || chip.state == KEPLER_FAILED/broken/
receiver_kepler.c@s/broken_errno == ETIMEDOUT ?/0 ?/
MISTAKES
[ $fails = 0 ] && echo "receiver-test: all passed ($i mistakes, all caught)" || echo "receiver-test: $fails FAILED"
[ $fails = 0 ]
