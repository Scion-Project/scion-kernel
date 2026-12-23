#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Several programs over the Pixel 10's one GPU firmware (drivers/soc/lga/gpu/hakios.lga_gpu_clients.h) on this machine:
# tools/lga_gpu_clients_test.c built against the headers under the address and undefined-behaviour sanitizers and run
# against the phone, the firmware and the core of tools/lga_gpu_phone_model.h and tools/pvr_draw_model.h.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/lga-gpu-clients-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter -fsanitize=address,undefined \
		-fno-sanitize-recover=all -I "$1" -I tools tools/lga_gpu_clients_test.c -o "$2"
}
mkdir "$tmp/src" && cp drivers/soc/lga/gpu/hakios.lga_gpu_*.h drivers/gpu/pvr/hakios.pvr_*.h drivers/gpu/pvr/*/hakios.pvr_*.h "$tmp/src/"
build "$tmp/src" "$tmp/lga_gpu_clients_test"
"$tmp/lga_gpu_clients_test"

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
    sys.exit("lga-gpu-clients-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "lga-gpu-clients-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	rm -rf "$tmp/m$n"
	echo "lga-gpu-clients-test: caught: $4"
}
C=lga_gpu_clients
W=lga_gpu_work
mistake $C '		(void)pvr_client_kill(c, everyone, id, culprit);' '' 'programs not told of a reset'
mistake $C 'pvr_client_kill(c, everyone, id, culprit)' 'pvr_client_kill(c, everyone, id, id)' 'blamed for a reset that was for somebody else'
mistake $C 'pvr_client_kill(c, everyone, id, culprit)' 'pvr_client_kill(c, true, id, culprit)' 'everybody'\''s jobs given up for one'
mistake $C '		pvr_client_restarted(c);' '' 'the new firmware asked about the old one'\''s contexts'
mistake $C '.ids = LGA_GPU_QUEUES }' '.ids = 0 }' 'two contexts with one number'
mistake $C '	if (!pvr_recovery_may_send(&w->recovery)) {
		return PVR_CLIENT_ENDED;
	}
	why = pvr_client_open' '	why = pvr_client_open' 'a new program on a GPU that is lost'
mistake $C '	if (why == 0) {
		c->next' '	if (1) {
		c->next' 'a connection that was never made in the list'
mistake $C 'w->guarded, &w->lists' 'true, &w->lists' 'a second catalogue the firmware does not know'
mistake $C '(int32_t)(c->vm.holds_after - w->forget.sent) > 0' '(int32_t)(c->vm.holds_after - w->forget.sent) > 1' 'nobody told to forget'
mistake $C '	if (!pvr_recovery_may_send(&w->recovery)) {
		return PVR_CLIENT_ENDED;
	}
	why = pvr_client_submit' '	why = pvr_client_submit' 'a job for a GPU that is lost'
mistake $C '	why = pvr_client_submit(c, &w->boot->share, job);
	hw->flush(hw->share.ctx);' '	why = pvr_client_submit(c, &w->boot->share, job);' 'a job announced before it is all in memory'
mistake $C '	if (lga_gpu_clients_forget(g) || why == 0) {
		hw->ring(hw->share.ctx);' '	if (lga_gpu_clients_forget(g) || why == 0) {' 'a job without the ring'
mistake $C '		stuck |= c->stuck;' '' 'a context the firmware does not know left at that'
mistake $C '			*at = c->next;' '			at = &c->next;' 'one that is gone still looked at'
mistake $C '			g->io->gone(g->io->ctx, c);' '' 'nobody told that one is gone'
mistake $C '	if (hw->share.rd32(hw->share.ctx, s->kccb_ctl + PVR71_CCB_WRITE) != before) {
		hw->ring(hw->share.ctx);' '	if (0) {' 'what a look sent without the ring'
mistake $C '	if (hw->share.rd32(hw->share.ctx, s->kccb_ctl + PVR71_CCB_WRITE) != before) {' '	if (1) {' 'the firmware woken for nothing'
mistake $C ' || now - g->looked_ms > LGA_GPU_REST_MS) {' ') {' 'a rest taken for a standstill'
mistake $C 'w->recovery.generation + w->recovery.mends;' 'w->recovery.generation + w->recovery.mends + g->work->hw->boot->share.rd32(NULL, w->boot->share.kccb_ctl + PVR71_CCB_READ);' 'a "not yet" said for ever taken for something going on'
mistake $C '	if (sum != g->moved || !' '	if (!' 'work that goes on taken for a standstill'
mistake $C 'now - g->moved_ms >= LGA_GPU_STILL_MS' 'now - g->moved_ms >= 100 * LGA_GPU_STILL_MS' 'a firmware that stands still waited for'
mistake $C 'now - g->moved_ms >= LGA_GPU_STILL_MS' 'now - g->moved_ms >= LGA_GPU_STILL_MS / 10' 'not enough time for a long job'
mistake $C '		lga_gpu_work_act(w, pvr_recovery_restart(&w->recovery));' '		(void)pvr_recovery_restart(&w->recovery);' 'a restart that nobody does'
mistake $C '	(void)lga_gpu_work_listen(w);
	if (!pvr_recovery_may_send(&w->recovery)) {
		return false;
	}' '	if (!pvr_recovery_may_send(&w->recovery)) {
		return false;
	}' 'messages not read in a look'
mistake $C '	if (!pvr_recovery_may_send(&w->recovery)) {
		return false;
	}' '' 'a GPU that is lost looked after'
mistake $W '		case PVR_LISTS_ANSWERED:
			w->hw->boot->ring(io->ctx);
			continue;' '		case PVR_LISTS_ANSWERED:
			continue;' 'pages for triangles given and nobody told'
mistake $W '		case PVR_LISTS_LOST:
			lga_gpu_work_act(w, pvr_recovery_restart(&w->recovery));
			continue;' '		case PVR_LISTS_LOST:
			continue;' 'a firmware that waits for an answer for ever'
mistake $W '		w->guests.reset(w->guests.ctx, everyone, id, w->culprit);' '' 'nobody else told of a reset'
mistake $W '		w->guests.restarted(w->guests.ctx);' '' '... nor of a restart'
mistake $W 'w->guests.reset(w->guests.ctx, everyone, id, w->culprit);
	}
	w->culprit = 0;' 'w->guests.reset(w->guests.ctx, everyone, id, w->culprit);
	}' 'the last one to blame blamed for the next reset too'
mistake $W '		w->culprit = pvr_fwmsg_culprit(&m);' '' 'nobody ever to blame'
mistake pvr_fwmsg '(reason == 1 || reason == 3 || reason == 24 || reason == 25) ?' 'true ?' 'to blame for what another one did'
echo "lga-gpu-clients-test: $n mistakes, all caught"
