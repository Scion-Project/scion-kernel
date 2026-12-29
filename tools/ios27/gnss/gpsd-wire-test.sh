#!/bin/bash
# SPDX-License-Identifier: MIT-0
# gpsd-wire-test.sh : host test of tools/ios27/gnss/gpsd_wire.c and nmea_fix.c (gpsd_wire_test.c under ASan/UBSan), then
# faults put into copies of both one at a time, each of which the test must catch.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-cc}
W=$(mktemp -d "${TMPDIR:-/tmp}/gpsdwire.XXXXXX") || exit 1
trap 'rm -rf "$W"' EXIT
SAN="-fsanitize=address,undefined -fno-sanitize-recover=all"
FILES="gpsd_wire.h gpsd_wire.c nmea_fix.h nmea_fix.c gpsd_wire_test.c"
build() { $CC -std=c11 -D_DEFAULT_SOURCE $2 -O1 -g $SAN -I"$1" -o "$1/t" "$1/gpsd_wire_test.c" "$1/gpsd_wire.c" "$1/nmea_fix.c" -lm; }
mkdir -p "$W/ok"; for f in $FILES; do cp "$HERE/$f" "$W/ok/"; done
build "$W/ok" "-Wall -Wextra -Werror" || { echo "gpsd-wire-test: build FAILED"; exit 1; }
"$W/ok/t" || { echo "gpsd-wire-test: FAILED"; exit 1; }
fails=0 i=0
while IFS='|' read -r file fault; do
	[ -n "$fault" ] || continue
	i=$((i + 1))
	rm -rf "$W/m"; mkdir -p "$W/m"; for f in $FILES; do cp "$HERE/$f" "$W/m/"; done
	sed "$fault" "$HERE/$file" > "$W/m/$file"
	if cmp -s "$W/m/$file" "$HERE/$file"; then echo "FAIL fault $i did not apply: $file: $fault"; fails=$((fails + 1)); continue; fi
	if build "$W/m" "-w" 2>/dev/null && timeout 60 "$W/m/t" > "$W/m/out" 2>&1; then
		echo "FAIL fault $i NOT caught: $file: $fault"; fails=$((fails + 1))
	else
		echo "ok   fault $i caught: $file: $fault"
	fi
done <<'FAULTS'
gpsd_wire.c|s/u64(w, (int)ind_type, result);/u64(w, 21, result);/
gpsd_wire.c|s/msg(w, 9, \&s);/msg(w, 8, \&s);/
gpsd_wire.c|s/f64(\&pos, 1, f->lat);/f64(\&pos, 2, f->lat);/
gpsd_wire.c|s/u64(\&pos, 12, f->content);/u64(\&pos, 11, f->content);/
gpsd_wire.c|s/msg(w, 4, \&fix);/msg(w, 5, \&fix);/
gpsd_wire.c|s/i32(\&t, 4, f->leap_seconds);/i32(\&t, 2, f->leap_seconds);/
gpsd_wire.c|s/if (fabs(f->lat) + fabs(f->lon) < 1e-6) return false;//
gpsd_wire.c|s/|| v > n - i) return false;/) return false;/
gpsd_wire.c|s/if (v) c\[i\] |= 0x80;/if (v > 1) c[i] |= 0x80;/
gpsd_wire.c|s/return r->has_type;/return true;/
gpsd_wire.c|s/if (f->has_alt) {/if (1) {/
nmea_fix.c|s/if (sum != (unsigned)(hex(star\[1\]) \* 16 + hex(star\[2\]))) return -1;//
nmea_fix.c|s/x = d + (x - d \* 100) \/ 60;/x = d + (x - d * 100) \/ 100;/
nmea_fix.c|s/if (h\[0\] == 'S' || h\[0\] == 'W') x = -x;/if (h[0] == 'S') x = -x;/
nmea_fix.c|s/ + (int64_t)leap \* 1000//
nmea_fix.c|s/if (t == s->gga_t) e = s->gga;/e = s->gga;/
nmea_fix.c|s/#define KNOT 0.514444/#define KNOT 1.0/
nmea_fix.c|s/e->dim == 1 || //
nmea_fix.h|s/315964800LL/315532800LL/
nmea_fix.c|s/f->has_alt = e->has_alt \&\& e->dim != 2 \&\&/f->has_alt = e->has_alt \&\&/
nmea_fix.c|s/if (len + 1 > cap || len < 6) return -1;/if (len < 6) return -1;/
nmea_fix.c|s/if (x - d >= 1 || x > max) return false;/if (x > max) return false;/
nmea_fix.c|s/(x < 0 ? 'S' : 'N')/'N'/
nmea_fix.c|s/(a - d) \* 60, h);/(a - d) * 100, h);/
nmea_fix.c|s/lon ? "%03d%07.4f,%c" : /lon ? "%02d%07.4f,%c" : /
nmea_fix.c|s/(int)(unix_ms % 1000 \/ 10)/0/
nmea_fix.c|s/tm.tm_mon + 1, /tm.tm_mon, /
nmea_fix.c|s/if (k < 0 || (size_t)k >= cap - \*n) return false;/if (k < 0) return false;/
FAULTS
[ $fails = 0 ] && echo "gpsd-wire-test: all passed ($i faults caught)" || echo "gpsd-wire-test: $fails FAILED"
[ $fails = 0 ]
