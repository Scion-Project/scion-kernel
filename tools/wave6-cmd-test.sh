#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Wave6 video codec's command protocol (drivers/media/wave6/hakios.wave6_cmd.h) against a model of its firmware
# (tools/wave6/model.h says what the model is), under the sanitizers; then the same with one rule at a time broken.
# usage: tools/wave6-cmd-test.sh
set -e
cd "$(dirname "$0")/.."
. tools/wave6/mutate.sh
includes="-I tools/wave6"
sources="tools/wave6_cmd_test.c tools/wave6/model.c tools/wave6/model_dec.c tools/wave6/model_enc.c"
subject=drivers/media/wave6/hakios.wave6_cmd.h
run
mutant "a command with no busy flag" 's/^	wave6_wr(b, W6_CMD_BUSY, 1);$/	(void)0;/'
mutant "a refusal taken for a yes" 's/if (wave6_rd(b, W6_RET_SUCCESS) != 1) {/if (0) {/'
mutant "the reason not kept" 's/b->why = wave6_rd(b, W6_RET_FAIL_REASON);/b->why = 0;/'
mutant "the reason kept too long" 's/^	b->why = 0;$/	(void)0;/'
mutant "a command never taken forgiven" '/a command was not taken/{s/.*/		(void)0;/;};s/^	if (!wave6_settle(b, W6_CMD_BUSY)) {$/	if (!wave6_settle(b, W6_CMD_BUSY) \&\& 0) {/'
mutant "the instance in the wrong half" 's/std << 16 | (instance & 0xffff)/instance << 16 | std/'
mutant "commands to a block asleep" 's/^	if (b->state != W6_AWAKE) {$/	if (b->state == W6_DEAD) {/'
mutant "commands to a dead block" 's/^	if (b->state != W6_AWAKE) {$/	if (b->state == W6_ASLEEP) {/'
mutant "a lost interrupt forgiven" 's/if (b->io.wait(b->io.ctx, reason, instance, W6_WAIT_MS) == 0) {/if (b->io.wait(b->io.ctx, reason, instance, W6_WAIT_MS) == 0 \&\& 0) {/'
mutant "the reasons not acknowledged" 's/io->wr(io->ctx, W6_VINT_REASON_CLR, reason);/(void)0;/'
mutant "the line not taken down" 's/io->wr(io->ctx, W6_VINT_CLEAR, 1);/(void)0;/'
mutant "instances of nobody's interrupt" 's/^	\*instances = 0;$/	(void)0;/'
mutant "no interrupt for a picture" 's/W6_INT_INIT_SEQ | W6_INT_PICTURE |/W6_INT_INIT_SEQ |/'
mutant "no interrupt for a sleep refused" 's/ | W6_INT_SLEEP_IDLE;/;/'
mutant "INIT requested of nobody" 's/wave6_wr(b, W6_CORE_START, 1);/wave6_wr(b, W6_HOST_INT_REQ, 1);/'
mutant "a processor that did not come up used" 's/^		b->state = W6_DEAD;             \/\* a processor.*$//;s/^		return VCODEC_E_DEAD;$/		return VCODEC_E_BROKEN;/'
mutant "the name backwards" 's/24 - 8 \* n/8 * n/'
mutant "the name unprintable" 's/c >= 0x20 \&\& c < 0x7f ? c/c != 0 ? c/'
mutant "another family taken" 's/(i->version >> 12) == 6/i->version != 0/'
mutant "a running block started again" 's/if (b->state != W6_OFF \&\& b->state != W6_DEAD) {/if (0) {/'
mutant "scratch memory off a page" 's/(temp_at & 4095) != 0 || //'
mutant "scratch memory at 0" 's/ || temp_at == 0) {/) {/'
mutant "one try at a sleep" 's/i < W6_SLEEP_TRIES/i < 1/'
mutant "a sleep refused for good asked again" 's/^		if (!(b->why & W6_WHY_RUNNING)) {$/		if (0) {/'
mutant "power off under a busy block" 's/if (!wave6_settle(b, W6_VPU_BUSY)) {/if (0) {/'
mutant "a sleep not noted" 's/b->state = W6_ASLEEP;/b->state = W6_AWAKE;/'
mutant "a wake of a block awake" 's/if (b->state != W6_ASLEEP) {/if (b->state == W6_DEAD) {/'
mutant "woken with INIT" 's/wave6_boot(b, W6_CMD_WAKEUP)/wave6_boot(b, W6_CMD_INIT)/'
mutant "a codec with no number" 's/if (std > W6_STD_H264_ENC) {/if (std > 0x7fffffff) {/;s/bit\[std\]/bit[std \& 3]/'
mutant "a codec the core does not have" 's/if (!(b->info.std1 & bit\[std\])) {/if (bit[std] == 0) {/'
mutant "HEVC's bit for H.264" 's/\[W6_STD_HEVC_DEC\] = W6_STD1_HEVC_DEC/[W6_STD_HEVC_DEC] = W6_STD1_H264_DEC/'
mutant "a core that says nothing refused" 's/^		return true;$/		return false;/'
mutant "ten-bit HEVC from a core without" 's/return (b->info.feature & W6_FEATURE_HEVC10_ENC) != 0;/return true;/'
mutant "ten-bit H.264 from a core without" 's/return (b->info.feature & W6_FEATURE_H264_10_ENC) != 0;/return true;/'
mutant "an instance closed with its result unread" 's/(void)wave6_query(b, std, instance, W6_QUERY_RESULT);/(void)0;/'
done_all
