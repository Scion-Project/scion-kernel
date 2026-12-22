#!/bin/bash
# SPDX-License-Identifier: MIT-0
# kepler-test.sh : host test of the Pixel 10's GNSS protocol (tools/ios27/gnss/kepler: CHPP, its positioning service, the
# session, the navigation message) against a made-up chip, under ASan/UBSan; then mistakes put into copies of it one at a
# time, each of which the test must catch.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-cc}
W=$(mktemp -d "${TMPDIR:-/tmp}/kepler.XXXXXX") || exit 1
trap 'rm -rf "$W"' EXIT
SAN="-fsanitize=address,undefined -fno-sanitize-recover=all"
copy() { mkdir -p "$1/kepler"; cp "$HERE"/gpsd_wire.[ch] "$HERE"/nmea_fix.[ch] "$1/"; cp "$HERE"/kepler/*.[ch] "$1/kepler/"; }
ALL='nmea_fix.c gpsd_wire.c kepler/chpp.c kepler/betp.c kepler/osp.c kepler/session.c kepler/kepler_test.c'
build() { # DIR FLAGS FILES
	# shellcheck disable=SC2086
	for c in $3; do $CC -std=c11 -D_DEFAULT_SOURCE $2 -O1 -g $SAN -c -o "$1/$(basename "$c" .c).o" "$1/$c" || return 1; done
	$CC $SAN -o "$1/t" "$1"/*.o -lm
}
copy "$W/ok"
build "$W/ok" "-Wall -Wextra -Werror" "$ALL" || { echo "kepler-test: build FAILED"; exit 1; }
timeout 60 "$W/ok/t" || { echo "kepler-test: FAILED"; exit 1; }
fails=0 i=0
while IFS='@' read -r file fault; do
	[ -n "$fault" ] || continue
	i=$((i + 1))
	rm -rf "$W/m"; copy "$W/m"; cp "$W"/ok/*.o "$W/m/"
	sed "$fault" "$HERE/kepler/$file" > "$W/m/kepler/$file"
	if cmp -s "$W/m/kepler/$file" "$HERE/kepler/$file"; then echo "FAIL mistake $i did not apply: $file: $fault"; fails=$((fails + 1)); continue; fi
	if ! build "$W/m" "-w" "kepler/$file" 2>/dev/null; then echo "FAIL mistake $i does not compile: $file: $fault"; fails=$((fails + 1)); continue; fi
	if timeout 60 "$W/m/t" > "$W/m/out" 2>&1; then echo "FAIL mistake $i NOT caught: $file: $fault"; fails=$((fails + 1)); fi
done <<'MISTAKES'
chpp.c@s/0xedb88320u/0x04c11db7u/
chpp.c@s/0x68, 0x43 }/0x43, 0x68 }/
chpp.c@s/h\[2\] = c->expected;/h[2] = c->acked;/
chpp.c@s/h\[3\] = c->acked;/h[3] = c->expected;/
chpp.c@s/if (crc == le32(c->sum)) {/if (1) {/
chpp.c@s/if (seq != c->expected) {/if (0) {/
chpp.c@s/if (seq == (uint8_t)(c->expected - 1)) c->ack_due = true;/if (0) ;/
chpp.c@s/c->have += n;/c->have = n;/
chpp.c@s/if (flags & UNFINISHED) return;//
chpp.c@s/if (ack != (uint8_t)(c->acked + 1) ||/if (ack == c->acked ||/
chpp.c@s/if (c->have + n > sizeof(c->rx)) {/if (n > sizeof(c->rx)) {/
chpp.c@s/if (now - c->heard_ms > CHPP_GAP_MS) c->phase = RX_P0;//
chpp.c@s/b\[i\] == preamble\[0\] ? RX_P1 : RX_P0;/RX_P0;/
chpp.c@s/now - c->sent_ms < CHPP_ACK_MS) return;/0) return;/
chpp.c@s/c->attempts > CHPP_RETRIES) { ask_reset/c->attempts > 99) { ask_reset/
chpp.c@s/if (++c->resets < CHPP_RESETS) {/if (1) {/
chpp.c@s/start_afresh(c, CHPP_RESET_ACK, CHPP_OK);/start_afresh(c, CHPP_RESET, CHPP_OK);/
chpp.c@s/n > CHPP_TX_MAX || //
chpp.c@s/ || c->count == CHPP_QUEUE) return false;/) return false;/
chpp.c@s/c->complain = CHPP_BAD_SUM;//
betp.c@s/0xb4, 0x34, 0xc1/0xb4, 0x34, 0xc2/
betp.c@s/(uint8_t)(CHPP_FIRST_SERVICE + i)/CHPP_FIRST_SERVICE/
betp.c@s/if (left < FROM_CHIP) return -1;//
betp.c@s/if (data < FROM_CHIP || data + len > (next != 0 ? next : left) || next > left) return -1;//
betp.c@s/data + len == left ? count : -1/count/
betp.c@s/return walk(b, n, NULL, NULL) < 0 ? -1 : /return /
betp.c@s/put32(h + 4, (uint32_t)m->n);//
betp.c@s/cap < CHPP_APP_HEADER + TO_CHIP + m->n/cap < m->n/
osp.c@s/if (n < NAV_MIN) return OSP_NONSENSE;//
osp.c@s/le32(b + NAV_VALIDITY) != 0 || //
osp.c@s/how > HOW_LSQ_3D || //
osp.c@s/how < HOW_KF_3 || //
osp.c@s/ || \*used < 3) return/) return/
osp.c@s/if (off > 1000 .*return false;//
osp.c@s/ && off < WEEK_MS - 1000) return false;/) return false;/
osp.c@s/ + f->leap_seconds \* 1000;/;/
osp.c@s/f->leap_seconds > LEAP_MAX || //
osp.c@s/(int32_t)le32(b + NAV_LON)/le32(b + NAV_LON)/
osp.c@s/NAV_LAT = 52, NAV_LON = 56/NAV_LAT = 56, NAV_LON = 52/
osp.c@s/f.undulation = f.alt_wgs84 - cm(b + NAV_ALT_SEA);/f.undulation = cm(b + NAV_ALT_SEA);/
osp.c@s/(how == HOW_KF_4 || how == HOW_LSQ_3D) && //
osp.c@s/ && le32(b + NAV_EVPE) != 0;/;/
osp.c@s/(le32(b + NAV_INFO) & INFO_NO_SPEED) || //
osp.c@s/f->speed <= 0.5 || //
osp.c@s/if (!gw_fix_ok(&f)) return OSP_NONSENSE;//
osp.c@s/le32(b + NAV_EHPE) \/ 100.0;/le32(b + NAV_EHPE) \/ 1000.0;/
osp.c@s/b\[NAV_HDOP\] == 0 ? GW_REL_LOW : //
osp.c@s/if (here > SATS_A_PAGE) return false;//
session.c@s/if (k->wanted) k->ops->fix/k->ops->fix/
session.c@s/k->wanted == k->asked_for || //
session.c@s/	k->asked_for = false;//
session.c@s/if (a->transaction != k->transaction) return;//
session.c@s/if (a->error != 0) { fail/if (0) { fail/
session.c@s/k->state == KEPLER_READY && a.handle == k->handle) {/k->state == KEPLER_READY) {/
session.c@s/if (k->asks < KEPLER_ASKS) ask(k);/if (1) ask(k);/
session.c@s/s.first ? s.listed : k->n.coming + s.listed;/s.listed;/
session.c@s/? 0 : CHPP_UNSUPPORTED;/? 0 : 0;/
MISTAKES
[ $fails = 0 ] && echo "kepler-test: all passed ($i mistakes, all caught)" || echo "kepler-test: $fails FAILED"
[ $fails = 0 ]
