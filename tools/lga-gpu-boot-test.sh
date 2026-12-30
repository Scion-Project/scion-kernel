#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's GPU firmware from handed over to running and answering (drivers/soc/lga/gpu/hakios.lga_gpu_boot.h
# over drivers/gpu/pvr's shared memory and command ring) on this machine: tools/lga_gpu_boot_test.c built against the
# headers under the address and undefined-behaviour sanitizers and run against a small model of the firmware that
# starts only when everything was ready for it and can do each thing wrong. No firmware is in this repository or needed.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/lga-gpu-boot-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/lga_gpu_boot_test.c -o "$2"
}
mkdir "$tmp/src" && cp drivers/soc/lga/gpu/hakios.lga_gpu_boot.h drivers/soc/lga/gpu/hakios.lga_gpu_fw.h \
	drivers/soc/lga/gpu/hakios.lga_gpu_ta.h drivers/gpu/pvr/hakios.pvr_*.h drivers/gpu/pvr/queue/hakios.pvr_fwif_71_job.h "$tmp/src/"
build "$tmp/src" "$tmp/lga_gpu_boot_test"
"$tmp/lga_gpu_boot_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp "$tmp/src/"*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-gpu-boot-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "lga-gpu-boot-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "lga-gpu-boot-test: caught: $4"
}
mistake hakios.lga_gpu_boot.h '	hw->flush(hw->share.ctx);
	if ((why' '	if ((why' 'the shared memory not written out before the core has power'
mistake hakios.lga_gpu_boot.h '	if ((why = hw->power(hw->share.ctx, true)) != NULL) {
		return why;
	}' '	why = hw->power(hw->share.ctx, true); (void)why;' 'a start without power'
mistake hakios.lga_gpu_boot.h '	if (s->refused != 0) {' '	if (0) {' 'a refusal not looked at'
mistake hakios.lga_gpu_boot.h '		(void)hw->power(hw->share.ctx, false);  /* what fails here is not said: the refusal was first */
' '' 'the core left on after a refusal'
mistake hakios.lga_gpu_boot.h '	if (s->started_ms == LGA_GPU_NEVER) {
' '	if (0) {
' 'a firmware that never started called running'
mistake hakios.lga_gpu_boot.h '		return "the firmware was started and does not say so: left as it is";' '		(void)hw->power(hw->share.ctx, false); return "";' 'a started firmware'\''s core switched off under it'
mistake hakios.lga_gpu_boot.h '	s->running = true;
' '' 'a running firmware not remembered'
mistake hakios.lga_gpu_boot.h '.coremem_off = LGA_GPU_FW_OFF_CDATA,' '.coremem_off = 0,' 'the firmware not told where its core memory data is'
mistake hakios.lga_gpu_boot.h '#define LGA_GPU_CORE_HZ         300000000u' '#define LGA_GPU_CORE_HZ         30000000u' 'another core clock'
mistake hakios.lga_gpu_boot.h '#define LGA_GPU_TIMER_HZ        38400000u' '#define LGA_GPU_TIMER_HZ        24576000u' 'another phone'\''s timer'
mistake hakios.lga_gpu_boot.h '#define LGA_GPU_SHADER_UNITS    0x3u' '#define LGA_GPU_SHADER_UNITS    0x1u' 'one shader unit of the two'
mistake hakios.lga_gpu_boot.h '#define LGA_GPU_RAY_UNITS       0x3u' '#define LGA_GPU_RAY_UNITS       0x1u' 'one ray-tracing unit of the two'
mistake hakios.lga_gpu_boot.h '#define LGA_GPU_IDLE_MS         60000u' '#define LGA_GPU_IDLE_MS         1u' 'asked to be switched off after a millisecond, with nobody to do it'
mistake hakios.lga_gpu_boot.h '#define LGA_GPU_STARTED_MS      1000u' '#define LGA_GPU_STARTED_MS      999u' 'a start given up on early'
mistake hakios.lga_gpu_boot.h '#define LGA_GPU_ACTIVE_MS       3000u' '#define LGA_GPU_ACTIVE_MS       30000u' 'ten times the wait for a word the stock driver never reads'
mistake hakios.lga_gpu_boot.h '	s->trouble = pvr_fwccb_first(&hw->share, &s->share);
	return NULL;' '	return NULL;' 'trouble at the start not looked for'
mistake hakios.lga_gpu_boot.h '	if (s->trouble == 0) {
		s->trouble' '	if (1) {
		s->trouble = 0; if (0) s->trouble' 'trouble from the start forgotten'
mistake hakios.lga_gpu_boot.h '		s->trouble = pvr_fwccb_first(&hw->share, &s->share);
	}' '	}' 'trouble during the commands not looked for'
mistake hakios.lga_gpu_boot.h '	hw->ring(hw->share.ctx);
	s->taken' '	s->taken' 'a command without the ring'
mistake hakios.lga_gpu_boot.h '	if (!s->running) {
		return "the firmware is not running: nothing asked' '	if (0) {
		return "the firmware is not running: nothing asked' 'commands for a firmware that is not running'
mistake hakios.lga_gpu_boot.h '	if (lga_gpu_boot_command(hw, s, PVR71_CMD_HEALTH) < 0) {
		return "the firmware did not take \"are you there\" off its ring";
	}' '	(void)lga_gpu_boot_command(hw, s, PVR71_CMD_HEALTH);' 'a second command behind one that was not taken'
mistake hakios.lga_gpu_boot.h 'lga_gpu_boot_command(hw, s, PVR71_CMD_STATEFLAGS)' 'lga_gpu_boot_command(hw, s, PVR71_CMD_HEALTH)' 'the wrong second command'
mistake hakios.lga_gpu_boot.h '	if (s->executed_ms == LGA_GPU_NEVER) {' '	if (0) {' 'a command never executed called so'
mistake hakios.lga_gpu_boot.h '== 1 ? NULL :' '>= -1 ? NULL :' 'an error bit beside executed taken for success'
mistake hakios.lga_gpu_boot.h '		if (waited == ms) {' '		if (waited > ms) {' 'a millisecond too many'
mistake hakios.lga_gpu_boot.h '	return s->taken_ms == LGA_GPU_NEVER ? -1 : slot;' '	return slot;' 'a command not taken called taken'
# stopping
B=hakios.lga_gpu_boot.h
mistake $B '#define LGA_GPU_SMC_STOP        2u' '#define LGA_GPU_SMC_STOP        1u' 'the firmware started a second time for stopped'
mistake $B 'static const uint32_t off[2] = { PVR71_POWER_OFF, 1 };' 'static const uint32_t off[2] = { PVR71_POWER_OFF, 0 };' 'a request to switch off that may be refused'
mistake $B '	if (answers && pvr_kccb_post' '	if ((answers || 1) && pvr_kccb_post' 'a firmware that does not answer asked and waited for'
mistake $B 'ms < LGA_GPU_IDLE_OFF_MS &&' 'ms < 5000 &&' 'ten times the wait for one that does not switch itself off'
mistake $B '		hw->ring(hw->share.ctx);
		for' '		for' 'the request to switch off without the ring'
mistake $B '	if ((s->refused = hw->stop(hw->share.ctx)) != 0) {
		return "the secure monitor refused to stop' '	if ((s->refused = hw->stop(hw->share.ctx)) != 0 && 0) {
		return "the secure monitor refused to stop' 'the core switched off under a firmware that was not stopped'
mistake $B '	s->running = false;
	why = hw' '	why = hw' 'a stopped firmware taken for running'
mistake $B '		return "the firmware is not running: nothing to stop";' '		;' 'a firmware stopped that does not run'
echo "lga-gpu-boot-test: $n mistakes, all caught"
