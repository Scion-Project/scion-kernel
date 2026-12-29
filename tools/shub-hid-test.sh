#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Galaxy S9's environment sensors as iOS's HID events (drivers/input/ssp/sensors/hakios.shub_hid.h: ambient light,
# proximity, compass, barometer; what the iOS 27 tree's SweetHIDSensors.cpp sends) on this machine: tools/shub_hid_test.c
# built against it under the address and undefined-behaviour sanitizers and run over lines the hub really logged
# (tools/shub-hid/recorded.txt). Invalid readings must give no event, and nothing is sent before the first valid one.
# Also each of the hub's samples taken apart from bytes (the decoders of hakios.ssp_motion.h and the four sensors' headers).
# Then the same test against copies of the headers each with one decoder, conversion or rule broken on purpose: every one must fail.
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $flags tools/shub_hid_test.c -o "$tmp/shub_hid_test"
"$tmp/shub_hid_test" tools/shub-hid/recorded.txt

# broken on purpose: header (in drivers/input/ssp/sensors/)|name|sed expression on it
d=drivers/input/ssp/sensors
mkdir -p "$tmp/$d" "$tmp/tools"
cp tools/shub_hid_test.c "$tmp/tools/"
n=0
while IFS='|' read -r file name expr; do
	[ -n "$name" ] || continue
	cp "$d"/hakios.shub_hid.h "$d"/hakios.ssp_*.h "$tmp/$d/"
	sed "$expr" "$d/$file" > "$tmp/$d/$file"
	if cmp -s "$d/$file" "$tmp/$d/$file"; then
		echo "shub-hid: the broken variant '$name' changed nothing" >&2
		exit 1
	fi
	cc $flags "$tmp/tools/shub_hid_test.c" -o "$tmp/broken"
	if timeout 60 "$tmp/broken" tools/shub-hid/recorded.txt > "$tmp/out" 2>&1; then
		echo "shub-hid: the broken variant '$name' passed" >&2
		exit 1
	fi
	n=$((n + 1))
done <<'BROKEN'
hakios.ssp_baro.h|barometer level in hPa, not kPa|s/\*kpa_fixed = (raw \* 8 + 2) \/ 5;/*kpa_fixed = raw * 16;/
hakios.ssp_baro.h|barometer level in Pa|s/\*kpa_fixed = (raw \* 8 + 2) \/ 5;/*kpa_fixed = (raw * 8 + 2) \/ 5 * 100;/
hakios.ssp_baro.h|barometer scale off by 25 %|s/\*kpa_fixed = (raw \* 8 + 2) \/ 5;/*kpa_fixed = (raw * 8 + 2) \/ 4;/
hakios.ssp_baro.h|barometer range not checked|s/if (raw < SHUB_HID_HPA_MIN \* 4096 || raw > SHUB_HID_HPA_MAX \* 4096) {/if (raw < 0) {/
hakios.ssp_baro.h|barometer range too narrow|s/#define SHUB_HID_HPA_MIN                300/#define SHUB_HID_HPA_MIN                1000/
hakios.ssp_baro.h|barometer hundredths truncated|s/return (int32_t)(((int64_t)raw \* 100 + 2048) \/ 4096);/return (int32_t)((int64_t)raw * 100 \/ 4096);/
hakios.ssp_light.h|a negative lux taken|s/if (v0 < 0 || (uint32_t)v0 > SHUB_HID_LUX_MAX) {/if ((uint32_t)v0 > 0xffffffffu) {/
hakios.ssp_light.h|colour temperature never reported|s/return (v1 >= SHUB_HID_CCT_MIN \&\& v1 <= SHUB_HID_CCT_MAX) ? (uint32_t)v1 : 0;/return (uint32_t)v1 \& 0u;/
hakios.ssp_light.h|light sent on any change|s/return (uint64_t)diff \* 20 > a->lux || diff > 2 || now_us - a->at_us >= SHUB_HID_ALS_EVERY_US;/return diff > 0 || now_us - a->at_us >= SHUB_HID_ALS_EVERY_US;/
hakios.ssp_light.h|an old light given again for ever|s/now_us - q->read_us > SHUB_HID_ALS_AGAIN_US/false/
hakios.ssp_light.h|an invalid light given again|s/if (!q->have || /if (/
hakios.ssp_light.h|a light given again on every sample|s/^\tq->given_us = now_us;$/\t(void)now_us;/
hakios.ssp_light.h|a light given again too soon|s/now_us < q->given_us || //
hakios.ssp_prox.h|proximity byte 2 taken as near|s/if (v0 != 0 \&\& v0 != 1) {/if (v0 < 0) {/
hakios.ssp_prox.h|proximity sent on every sample|s/return !p->have || p->mask != mask;/return p != NULL || mask != 0;/
hakios.ssp_mag.h|magnetometer at the chip's 0.15 uT|s/return (int32_t)((int64_t)count \* 98304 \/ 100);/return (int32_t)((int64_t)count * 98304 \/ 10);/
hakios.ssp_mag.h|magnetometer accuracy 4 taken|s/#define SHUB_HID_MAG_ACCURACY_MAX       3/#define SHUB_HID_MAG_ACCURACY_MAX       4/
hakios.ssp_motion.h|accelerometer read unsigned|s/v\[0\] = (int16_t)ssp_u16(d);/v[0] = ssp_u16(d);/
hakios.ssp_motion.h|accelerometer full range taken as 16384 counts|s/#define SSP_ACCEL_COUNTS_FULL           32768/#define SSP_ACCEL_COUNTS_FULL           16384/
hakios.ssp_motion.h|gyroscope read as s16|s/v\[0\] = (int32_t)ssp_u32(d);/v[0] = (int16_t)ssp_u16(d);/
hakios.ssp_motion.h|gyroscope step in dps, not mdps|s/return counts \* SSP_GYRO_STEP_MDPS \/ 1000;/return counts * SSP_GYRO_STEP_MDPS \/ 1000000;/
hakios.ssp_mag.h|magnetometer accuracy from the overflow byte|s/v\[3\] = d\[6\];/v[3] = d[7];/
hakios.ssp_baro.h|barometer temperature read unsigned|s/v\[1\] = (int16_t)ssp_u16(d + 4);/v[1] = ssp_u16(d + 4);/
hakios.ssp_bytes.h|samples read big-endian|s/return (uint32_t)d\[0\] | (uint32_t)d\[1\] << 8 | (uint32_t)d\[2\] << 16 | (uint32_t)d\[3\] << 24;/return (uint32_t)d[3] | (uint32_t)d[2] << 8 | (uint32_t)d[1] << 16 | (uint32_t)d[0] << 24;/
hakios.ssp_light.h|colour temperature from the wrong offset|s/v\[1\] = (int32_t)ssp_u32(d + 4);/v[1] = (int32_t)ssp_u32(d + 2);/
hakios.ssp_prox.h|proximity ADC from the near byte|s/v\[1\] = ssp_u16(d + 1);/v[1] = ssp_u16(d);/
BROKEN
echo "shub-hid: $n broken variants, each failed as it must"
