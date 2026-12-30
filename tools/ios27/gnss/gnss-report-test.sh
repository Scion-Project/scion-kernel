#!/bin/bash
# SPDX-License-Identifier: MIT-0
# gnss-report-test.sh : host test of tools/ios27/gnss/gnss_report.h (gnss_report_test.c under ASan/UBSan), then faults put
# into a copy of the header one at a time, each of which the test must catch. Also builds gnssrun.c for the host
# (with userland/src/gnss_chip.c) with -Werror, so the iOS tool's C stays compilable on any machine.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
SK=$(cd "$HERE/../../.." && pwd)
CC=${CC:-cc}
W=$(mktemp -d "${TMPDIR:-/tmp}/gnssrep.XXXXXX") || exit 1
trap 'rm -rf "$W"' EXIT
SAN="-fsanitize=address,undefined -fno-sanitize-recover=all"
$CC -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -O1 -g $SAN -I"$HERE" -o "$W/t" "$HERE/gnss_report_test.c" || { echo "gnss-report-test: build FAILED"; exit 1; }
"$W/t" || { echo "gnss-report-test: FAILED"; exit 1; }
$CC -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -O1 -I"$HERE" -I"$SK/userland/src" -o "$W/gnssrun" "$HERE/gnssrun.c" "$HERE/gnss_bringup.c" \
	"$SK/userland/src/gnss_chip.c" || { echo "gnss-report-test: gnssrun does not build"; exit 1; }
out=$("$W/gnssrun" bogus 2>&1); [ $? = 2 ] || { echo "gnss-report-test: gnssrun usage exit not 2"; exit 1; }
out=$("$W/gnssrun" run -f "$W/none" 2>&1); [ $? = 3 ] && echo "$out" | grep -q "no ESW" || { echo "gnss-report-test: gnssrun without ESW: $out"; exit 1; }
mkdir -p "$W/esw"; : > "$W/esw/gnss-esw-0-5fdf0.bin"; : > "$W/esw/gnss-esw-2-5fff0.bin"
out=$("$W/gnssrun" run -f "$W/esw" 2>&1); [ $? = 3 ] && echo "$out" | grep -q "no gaps" || { echo "gnss-report-test: gnssrun took an ESW with a gap"; exit 1; }
echo "ok   gnssrun builds and refuses a missing ESW and one with a gap"
fails=0 i=0
while IFS= read -r fault; do
	[ -n "$fault" ] || continue
	i=$((i + 1))
	mkdir -p "$W/m"; sed "$fault" "$HERE/gnss_report.h" > "$W/m/gnss_report.h"
	if cmp -s "$W/m/gnss_report.h" "$HERE/gnss_report.h"; then echo "FAIL fault $i did not apply: $fault"; fails=$((fails + 1)); continue; fi
	cp "$HERE/gnss_report_test.c" "$W/m/"
	if $CC -std=c11 -D_DEFAULT_SOURCE -w -O1 $SAN -I"$W/m" -o "$W/m/t" "$W/m/gnss_report_test.c" 2>/dev/null && timeout 60 "$W/m/t" > "$W/m/out" 2>&1; then
		echo "FAIL fault $i NOT caught: $fault"; fails=$((fails + 1))
	else
		echo "ok   fault $i caught: $fault"
	fi
done <<'FAULTS'
s/return end == p + 3 \&\& (x \& 0xff) == want;/return (x \& 0xff) == want;/
s/st->fix_quality = gr_field(s, 6,/st->fix_quality = gr_field(s, 7,/
s/st->sats_used = gr_field(s, 7,/st->sats_used = gr_field(s, 6,/
s/if (st->first_fix_sentence == 0) st->first_fix_sentence/st->first_fix_sentence/
s/for (int i = 7; i <= 19; i += 4)/for (int i = 7; i <= 15; i += 4)/
s/if (c > st->best_cn0 \&\& c < 100)/if (c > st->best_cn0)/
s/f\[0\] == 'A') st->rmc_valid++/f[0] != 'V') st->rmc_valid++/
s/if (c == GR_GPS) st->tables++;/st->tables++;/
s/if (c < 0 || det < 0 || att < 0 || vpr < 0) return 0;/if (c < 0) return 0;/
s/return gr_text_private(b) ? -1 : gr_count(st, b);/return gr_count(st, b);/
s/if (m == t || m\[-1\] == ' ' || m\[-1\] == '.' || m\[-1\] == ':')/if (1)/
s/while ((m = strstr(p, "ONCHIP_NMEA\[")) != NULL) p = m + 12;/if ((m = strstr(p, "ONCHIP_NMEA[")) != NULL) p = m + 12;/
s/\&\& k + 1 < max) { out\[k\] = m\[k\]; k++; }/) { out[k] = m[k]; k++; }/
s/if (s->best_cn0 > 0 \&\& iv > 0) return 4;/if (iv > 0) return 4;/
s/if (v > 0) return 3;/if (d > 1) return 3;/
s/st->sentences--;/;/
FAULTS
[ $fails = 0 ] && echo "gnss-report-test: all passed ($i faults caught)" || echo "gnss-report-test: $fails FAILED"
[ $fails = 0 ]
