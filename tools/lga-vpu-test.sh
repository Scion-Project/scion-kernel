#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Tensor G5's video codec powered, looked at and powered off (drivers/media/lga/hakios.lga_vpu_seq.h, with the numbers
# of hakios.lga_vpu_hw.h) against a model of its subsystem, under the sanitizers; then with one rule at a time broken.
# usage: tools/lga-vpu-test.sh
set -e
cd "$(dirname "$0")/.."
. tools/wave6/mutate.sh
includes="-I drivers/media/lga"
sources="tools/lga_vpu_test.c"
subject=drivers/media/lga/hakios.lga_vpu_seq.h
run
mutant "registers read with the power off" 's/^	const char \*why = hw->power(hw->ctx, true);$/	const char *why = NULL;/'
mutant "a refused power taken for a yes" '/^	\*s = zero;$/,/^	s->left_on = true;$/s/if (why != NULL) {/if (0) {/'
mutant "an answer of nobody's" 's/^	\*s = zero;$/	(void)zero;/'
mutant "power taken from a busy block" 's/^	if (!lga_vpu_idle(hw)) {$/	if (0) {/'
mutant "only the block's busy asked" 's/ \&\& hw->rd32(hw->ctx, W6_CMD_BUSY) == 0//'
mutant "only the command's busy asked" 's/hw->rd32(hw->ctx, W6_VPU_BUSY) == 0 \&\& //'
mutant "polling with no wait" 's/^		hw->wait_us(hw->ctx, LGA_VPU_IDLE_POLL_US);$/		(void)0;/'
mutant "one try too few" 's/n < LGA_VPU_IDLE_POLLS/n + 1 < LGA_VPU_IDLE_POLLS/'
mutant "the power left on" 's/^	why = hw->power(hw->ctx, false);$/	why = NULL;/'
mutant "the power switched on again" 's/^	why = hw->power(hw->ctx, false);$/	why = hw->power(hw->ctx, true);/'
mutant "a refused off not said" 's/^	return why;$/	return NULL;/'
mutant "left on and not known" 's/^	s->left_on = why != NULL;$/	s->left_on = false;/'
mutant "off and said to be on" 's/^	s->left_on = why != NULL;$/	(void)0;/'
mutant "a register short" 's/i < LGA_VPU_REGS; i++) {$/i + 1 < LGA_VPU_REGS; i++) {/'
mutant "read and not said" 's/^	s->read = true;$/	(void)0;/'
mutant "ones taken for an answer" 's/if (ones == 0xffffffffu) {/if (0) {/'
mutant "zeros taken for an answer" 's/^	if (any == 0) {$/	if (0) {/'
mutant "a running processor missed" 's/if (s->value\[0\] != 0 || s->value\[1\] != 0) {/if (0) {/'
mutant "a start asked for missed" 's/ || s->value\[1\] != 0//'
mutant "a running processor untouched" 's/ \&\& s->value\[0\] == 0//'
mutant "a started processor untouched" 's/ \&\& s->value\[1\] == 0//'
mutant "nothing read, and untouched" 's/return s->read \&\& /return /'
subject=drivers/media/lga/hakios.lga_vpu_hw.h
mutant "the registers somewhere else" 's/0x3f140000ULL/0x3f170000ULL/'
mutant "another block's interrupt" 's/IRQ             562u/IRQ             563u/'
mutant "a stream id twice" 's/0x890a, 0x8901/0x8902, 0x8901/'
mutant "a core said to be known" 's/\.sized = false/.sized = true/'
mutant "small pictures encoded" 's/true, \(.*\), 256, 128,/true, \1, 64, 64,/'
mutant "no ten bits" 's/ | 1u << VCODEC_P010//'
mutant "a codec no source has the number of" 's/{ VCODEC_HEVC, true/{ VCODEC_AV1, true/'
done_all
