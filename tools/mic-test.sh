#!/bin/sh
# The Galaxy S9's microphones on this machine (sanitizers): tools/mic_test.c built against the CS47L93's microphone
# steps (drivers/audio/codec/cs47l93/hakios.cs47l93_mic.h), what is in the jack (hakios.cs47l93_micd.h, beside it) and the
# level's numbers (drivers/audio/hakios.mic_level.h). No header needs the kernel. Then the same test against
# deliberately broken copies of the headers: each must FAIL, or the test would not have noticed that fault.
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <directory with the two headers> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
		-I"$1" tools/mic_test.c -lm -o "$2"
}
mkdir "$tmp/good"
cp drivers/audio/codec/cs47l93/hakios.cs47l93_mic.h drivers/audio/codec/cs47l93/hakios.cs47l93_micd.h drivers/audio/hakios.mic_level.h "$tmp/good/"
build "$tmp/good" "$tmp/mic_test"
"$tmp/mic_test"

# broken <name> <file> <sed expression>: the header with one fault; the test has to fail on it
broken() {
	mkdir "$tmp/$1"
	cp "$tmp/good/"*.h "$tmp/$1/"
	sed -i.bak -e "$3" "$tmp/$1/$2"
	if cmp -s "$tmp/$1/$2" "$tmp/good/$2"; then
		echo "mic-test: the fault '$1' changed nothing in $2: the test's own list is stale" >&2
		exit 1
	fi
	build "$tmp/$1" "$tmp/$1/mic_test"
	if timeout 60 "$tmp/$1/mic_test" >"$tmp/$1/out" 2>&1; then
		echo "mic-test: the broken header '$1' PASSED: the test does not notice that fault" >&2
		exit 1
	fi
	echo "mic-test: broken '$1': fails as it should ($(grep -c '^FAIL' "$tmp/$1/out") checks)"
}
broken cap-raised       hakios.cs47l93_mic.h 's/#define CS47L93_MIC_VOL_MAX             0x9Au/#define CS47L93_MIC_VOL_MAX             0xBFu/'
broken cap-not-applied  hakios.cs47l93_mic.h 's/return (uint16_t)(v > CS47L93_MIC_VOL_MAX ? CS47L93_MIC_VOL_MAX : v);/return (uint16_t)v;/'
broken bias-left-on     hakios.cs47l93_mic.h 's/d->bias, CS47L93_BIAS_ENA, 0, CS47L93_BIAS_ENA, 0,/d->bias, 0, 0, 0, 0,/'
broken bias-off-first   hakios.cs47l93_mic.h 's/CS47L93_INPUT_ENABLES, d->ena, 0, d->ena, 0,/CS47L93_INPUT_ENABLES, 0, 0, 0, 0,/'
broken wrong-bias-level hakios.cs47l93_mic.h 's/\.bias_value = 0x8000 | 3u << 5 | 0x0001,/.bias_value = 0x8000 | 13u << 5 | 0x0001,/'
broken wrong-dmic-clock hakios.cs47l93_mic.h 's/\.ctrl_value = 0x8000 | 1u << 11,/.ctrl_value = 0x8000 | 2u << 11,/'
broken switch-never-on  hakios.cs47l93_mic.h 's/d->sw, (uint16_t)(d->sw_ena | d->sw_disch),$/d->sw, 0,/'
broken step-not-read-back hakios.cs47l93_mic.h 's/(uint16_t)(d->sw_ena | d->sw_disch), 5,/0, 5,/'
broken wrong-source     hakios.cs47l93_mic.h 's/\.sw_disch = 0x0002, \.source = 0x14,/.sw_disch = 0x0002, .source = 0x15,/'
broken top-on-main-switch hakios.cs47l93_mic.h 's/\.sw_ena = 0x0010, \.sw_disch = 0x0020, \.source = 0x16,/.sw_ena = 0x0001, .sw_disch = 0x0002, .source = 0x16,/'
broken top-wrong-input  hakios.cs47l93_mic.h 's/\.name = "the top microphone (IN4L)", \.ena = 0x0080,/.name = "the top microphone (IN4L)", .ena = 0x0040,/'
broken top-wrong-source hakios.cs47l93_mic.h 's/\.sw_disch = 0x0020, \.source = 0x16,/.sw_disch = 0x0020, .source = 0x14,/'
broken top-too-loud     hakios.cs47l93_mic.h 's/#define CS47L93_MIC_TOP_VOL_DEFAULT     0x8Fu/#define CS47L93_MIC_TOP_VOL_DEFAULT     0xA0u/'
broken top-volume-uncapped hakios.cs47l93_mic.h 's/mic == CS47L93_MIC_TOP ? g->top_vol : CS47L93_MIC_VOL_0DB;/mic == CS47L93_MIC_TOP ? CS47L93_MIC_VOL_0DB : CS47L93_MIC_VOL_0DB;/'
broken headset-louder   hakios.cs47l93_mic.h 's/#define CS47L93_HEADSET_PGA_DB          12u/#define CS47L93_HEADSET_PGA_DB          20u/'
broken headset-cap-raised hakios.cs47l93_mic.h 's/#define CS47L93_HEADSET_PGA_DB_MAX      20u/#define CS47L93_HEADSET_PGA_DB_MAX      31u/'
broken headset-cap-not-applied hakios.cs47l93_mic.h 's/((db) > CS47L93_HEADSET_PGA_DB_MAX ? CS47L93_HEADSET_PGA_DB_MAX : (db))/(db)/'
broken headset-on-micbias1 hakios.cs47l93_mic.h 's/\.bias = 0x0219, /.bias = 0x0218, /'
broken headset-wrong-bias-level hakios.cs47l93_mic.h 's/\.bias_value = 0x8000 | 13u << 5 | 0x0008 | 0x0001,/.bias_value = 0x8000 | 15u << 5 | 0x0008 | 0x0001,/'
broken headset-a-pins   hakios.cs47l93_mic.h 's/\.ctrl_value = 0x8000 | 0x4000 | CS47L93_HEADSET_PGA/.ctrl_value = 0x8000 | CS47L93_HEADSET_PGA/'
broken headset-digital-mode-left hakios.cs47l93_mic.h 's/\.ctrl_mask = 0x8000 | 0x4000 | 0x2000 | 0x0400 | 0x00FE,/.ctrl_mask = 0x8000 | 0x4000 | 0x2000 | 0x00FE,/'
broken headset-wrong-source hakios.cs47l93_mic.h 's/\.sw_disch = 0x0002, \.source = 0x10,/.sw_disch = 0x0002, .source = 0x11,/'
broken micd-threshold   hakios.cs47l93_micd.h 's/#define CS47L93_MICD_HEADSET_FROM       64u/#define CS47L93_MICD_HEADSET_FROM       32u/'
broken micd-other-bits-read hakios.cs47l93_micd.h 's/return (adc_register \& CS47L93_MICD_ADCVAL) >= CS47L93_MICD_HEADSET_FROM;/return adc_register >= CS47L93_MICD_HEADSET_FROM;/'
broken micd-bias-left-on hakios.cs47l93_micd.h 's/d->bias, CS47L93_BIAS_ENA, 0, CS47L93_BIAS_ENA, 0, "MICBIAS2 off"/d->bias, CS47L93_BIAS_ENA, CS47L93_BIAS_ENA, CS47L93_BIAS_ENA, 0, "MICBIAS2 off"/'
broken micd-switch-left-on hakios.cs47l93_micd.h 's/d->sw, d->sw_ena, 0, d->sw_ena, 0, "MICBIAS2.s switch A off"/d->sw, d->sw_ena, d->sw_ena, d->sw_ena, 0, "MICBIAS2 switch A"/'
broken micd-clamp-left-off hakios.cs47l93_micd.h 's/	if (!headset) {/	if (!headset \&\& ovd_was == 0x7777) {/'
broken micd-clamp-shorts-headset hakios.cs47l93_micd.h 's/	if (!headset) {/	if (!headset || ovd_was != 0x7777) {/'
broken micd-wrong-ground hakios.cs47l93_micd.h 's/0x8000 | 0u << 4 | 1u, 0x80F7, 0,/0x8000 | 0u << 4 | 0u, 0x80F7, 0,/'
broken micd-wrong-bias-source hakios.cs47l93_micd.h 's/1u << 12 | 7u << 8 | 4u << 4 | 0x0002 | CS47L93_MICD_ENA, 0xFFF3, 0,/1u << 12 | 7u << 8 | 1u << 4 | 0x0002 | CS47L93_MICD_ENA, 0xFFF3, 0,/'
broken micd-not-stopped-to-read hakios.cs47l93_micd.h 's/CS47L93_MIC_DETECT_1_CONTROL_1, CS47L93_MICD_ENA, 0,$/CS47L93_MIC_DETECT_1_CONTROL_1, CS47L93_MICD_ENA, CS47L93_MICD_ENA,/'
broken micd-clamp-mode-written hakios.cs47l93_micd.h 's/CS47L93_MICD_CLAMP_CONTROL, CS47L93_MICD_CLAMP_OVD, 0,$/CS47L93_MICD_CLAMP_CONTROL, 0x001F, 0,/'
broken floor-any-level  hakios.mic_level.h   's/l->peak \* 10 >= 3 \* rms10 \&\&/1 \&\&/'
broken zeroes-not-seen  hakios.mic_level.h   's/if (l->peak == 0) {/if (0) {/'
broken rms-shifted      hakios.mic_level.h   's/l->squares += (uint64_t)((int64_t)v \* v);/l->squares += (uint64_t)((int64_t)(v >> 8) * (v >> 8));/'
broken clip-not-seen    hakios.mic_level.h   's/if (l->clipped \* 1000 > l->frames) {/if (0) {/'
