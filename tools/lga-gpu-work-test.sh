#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's GPU given memory and work, and brought back after trouble (drivers/soc/lga/gpu/hakios.lga_gpu_work.h
# over drivers/gpu/pvr) on this machine: tools/lga_gpu_work_test.c built against the headers under the address and
# undefined-behaviour sanitizers and run against a phone with a core, a monitor and tools/pvr_fw_model.h's firmware,
# each of which can do its part wrong. No firmware is in this repository or needed.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/lga-gpu-work-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter -fsanitize=address,undefined \
		-fno-sanitize-recover=all -I "$1" -I tools tools/lga_gpu_work_test.c -o "$2"
}
mkdir "$tmp/src" && cp drivers/soc/lga/gpu/hakios.lga_gpu_work.h drivers/soc/lga/gpu/hakios.lga_gpu_compute.h drivers/soc/lga/gpu/hakios.lga_gpu_boot.h \
	drivers/soc/lga/gpu/hakios.lga_gpu_fw.h drivers/soc/lga/gpu/hakios.lga_gpu_ta.h drivers/gpu/pvr/hakios.pvr_*.h drivers/gpu/pvr/*/hakios.pvr_*.h "$tmp/src/"
build "$tmp/src" "$tmp/lga_gpu_work_test"
"$tmp/lga_gpu_work_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp "$tmp/src/"*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/hakios.$1.h" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-gpu-work-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 20 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "lga-gpu-work-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "lga-gpu-work-test: caught: $4"
}
mistake lga_gpu_work 'PVR_CR_MMU_RANGE + 8 * i);' 'PVR_CR_MMU_RANGE + 4 * i);' 'the page size registers read at half their width'
mistake lga_gpu_work '			w->failed += pvr_queue_kill(&w->queue[i]);' '			w->failed++;' 'jobs of a context that was reset still waited for'
mistake lga_gpu_work '(everyone || w->queue[i].id == id)) {' '(everyone || w->queue[i].id != id)) {' 'the other queue killed'
mistake lga_gpu_work '		return false;
	}
	if (w->boot->share.end' '		return true;
	}
	if (w->boot->share.end' 'a restart that failed called good'
mistake lga_gpu_work '	pvr_forget_power_lost(&w->forget);
' '' 'an address space that never settles after a restart'
mistake lga_gpu_work '			hw->wait_ms(hw->share.ctx, LGA_GPU_SETTLE_MS);
' '' 'the firmware asked in the middle of its reset'
mistake lga_gpu_work '			ok = lga_gpu_boot_health(hw, w->boot) == NULL;' '			ok = true;' 'a firmware that went silent after the reset not noticed'
mistake lga_gpu_work 'w->boot->share.sysdata + PVR71_SD_STATE));' 'w->boot->share.sysdata + PVR71_SD_FAULTS));' 'the wrong word for the firmware'\''s state'
mistake lga_gpu_work 'action = pvr_recovery_restarted(&w->recovery, lga_gpu_work_again(w, false));' 'action = pvr_recovery_restarted(&w->recovery, true);' 'a restart only said'
mistake lga_gpu_work '		if (got < 0) {
			lga_gpu_work_act(w, pvr_recovery_restart(&w->recovery));' '		if (got < 0) {' 'messages that make no sense passed over'
mistake lga_gpu_work '		lga_gpu_work_act(w, pvr_recovery_message(&w->recovery, &m, w->hw->now_ms(io->ctx)));' '		(void)pvr_recovery_message(&w->recovery, &m, w->hw->now_ms(io->ctx));' 'messages read and not acted on'
mistake lga_gpu_work 'w->recovery.generation == generation && w->recovery.mends == mends;' 'w->recovery.generation == generation;' 'a wait that goes on through a reset'
mistake lga_gpu_work 'w->recovery.generation == generation && w->recovery.mends' 'w->recovery.mends' '... or through a restart'
mistake lga_gpu_work '	hw->ring(hw->share.ctx);
	for (w->forget_ms' '	for (w->forget_ms' 'the command to forget without the ring'
mistake lga_gpu_work '		if (w->forget_ms >= LGA_GPU_FORGET_MS) {
			return "the firmware did not say that it forgot: what was mapped stays taken";' '		if (w->forget_ms >= LGA_GPU_FORGET_MS) {
			return NULL;' 'a silent firmware said to have forgotten'
mistake lga_gpu_work '	if ((why = lga_gpu_work_settle(w)) != NULL) {
		return why;
	}
	pvr_vm_unmap' '	pvr_vm_unmap' 'a buffer used before its pages are known'
mistake lga_gpu_work 'pvr_vm_release(&w->vm, &b) || pvr_pool_give(&w->pool, memory, pages) != 0) {' 'pvr_vm_release(&w->vm, &b)) {' 'the test'\''s own memory kept'
mistake lga_gpu_work '		if (w->queue[i].pages != 0 && !pvr_queue_close(&w->queue[i], &w->pool)) {' '		if (0) {' 'queues opened over old ones'
mistake lga_gpu_work 'PVR71_ENGINE_NONE, i + 1, name[i]' 'PVR71_ENGINE_NONE, 1, name[i]' 'two queues with one name for the firmware'
mistake lga_gpu_work '		if (w->jobs_ms >= LGA_GPU_JOB_MS) {' '		if (w->jobs_ms >= 3 * LGA_GPU_JOB_MS) {' 'three times the wait for jobs that do not finish'
mistake lga_gpu_work '		if (!fine) {
			return "the firmware had trouble with the jobs";
		}
' '' 'jobs waited for after their queue was reset'
mistake lga_gpu_work '	if (!pvr_recovery_may_send(&w->recovery)) {
		return w->why' '	if (0) {
		return w->why' 'jobs sent to a firmware that did not come back'
mistake lga_gpu_work '!pvr_vm_settled(&w->vm); w->forget_ms = lga_gpu_work_since(w, start)) {' '!pvr_vm_settled(&w->vm); w->forget_ms += start != ~0ull) {' 'naps counted for milliseconds'
mistake lga_gpu_work 'for (w->jobs_ms = 0; ; w->jobs_ms = lga_gpu_work_since(w, start)) {' 'for (w->jobs_ms = 0; ; w->jobs_ms += start != ~0ull) {' '... for jobs as well'
mistake lga_gpu_compute '		return "the queue for shaders is dead until the GPU is restarted";' '		(void)pvr_queue_close(q, &w->pool);' 'a queue opened where the firmware still knows the dead one'
mistake lga_gpu_compute '	if (c->busy) {' '	if (0) {' 'memory given back that a shader may still write to'
mistake lga_gpu_compute '	return c->memory == 0 ? NULL : lga_gpu_compute_unmap(w, c);' '	return NULL;' 'what a failed run left behind kept'
mistake lga_gpu_compute '	if (pvr_pool_give(&w->pool, c->memory, c->pages) != 0) {' '	if (0) {' 'a shader'\''s memory never given back'
mistake lga_gpu_compute '			c->busy = false;
			return NULL;' '			return NULL;' 'memory called busy after all is written back'
mistake lga_gpu_compute '		if (slot < 0 && pvr_queue_job(q, number) == PVR_JOB_DONE && pvr_ring_drained(&q->ring)) {' '		if (slot < 0) {' 'the cache written back before the shader is done'
mistake lga_gpu_compute '			return slot < 0 ? "the shader did not finish: left with the firmware" : "the GPU'\''s cache was not written back in time";' '			return slot < 0 ? "the shader did not finish: left with the firmware" : NULL;' 'memory read that the cache was never written back to'
mistake lga_gpu_compute '			return "the shader wrote beside its target";' '			break;' 'a store beside the target passed over'
mistake lga_gpu_compute 'c->found[0] != (uint32_t)LGA_GPU_COMPUTE_VALUE || c->found[1]' 'c->found[0] != (uint32_t)LGA_GPU_COMPUTE_VALUE && c->found[1]' 'half a value called the value'
mistake lga_gpu_compute '		if (!lga_gpu_work_listen(w)) {
			return "the firmware had trouble with the shader";
		}
' '' 'a shader waited for after its queue was reset'
mistake lga_gpu_compute '{ PVR_HEAP_USC, PVR_HEAP_PDS, ' '{ PVR_HEAP_PDS, PVR_HEAP_USC, ' 'shaders and programs in each other'\''s heap'
echo "lga-gpu-work-test: $n mistakes, all caught"
