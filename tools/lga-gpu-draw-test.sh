#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The first pictures the kernel draws on the Pixel 10's GPU (drivers/soc/lga/gpu/hakios.lga_gpu_draw.h) on this machine:
# tools/lga_gpu_draw_test.c built against the headers under the address and undefined-behaviour sanitizers and run
# against the phone, the firmware and the core of tools/lga_gpu_phone_model.h and tools/pvr_draw_model.h.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/lga-gpu-draw-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter -fsanitize=address,undefined \
		-fno-sanitize-recover=all -I "$1" -I tools tools/lga_gpu_draw_test.c -o "$2"
}
mkdir "$tmp/src" && cp drivers/soc/lga/gpu/hakios.lga_gpu_*.h drivers/gpu/pvr/hakios.pvr_*.h drivers/gpu/pvr/*/hakios.pvr_*.h "$tmp/src/"
build "$tmp/src" "$tmp/lga_gpu_draw_test"
"$tmp/lga_gpu_draw_test"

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
    sys.exit("lga-gpu-draw-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "lga-gpu-draw-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	rm -rf "$tmp/m$n"
	echo "lga-gpu-draw-test: caught: $4"
}
D=lga_gpu_draw
mistake $D '	((struct lga_gpu_draw_piece *)owner)->out = false;' '	(void)owner;' 'memory that came back still taken for lent'
mistake $D '	((struct lga_gpu_draw *)ctx)->gone = true;' '	(void)ctx;' 'the end never seen'
mistake $D 'lga_gpu_draw_off(d, piece) + off, word' 'lga_gpu_draw_off(d, 0) + off, word' 'all of the job in one piece'
mistake $D 'PVR_TRIANGLE_PIECES) + 4 * at)' 'PVR_TRIANGLE_PIECES) + at / 4 * 4)' 'the look goes along a quarter of the picture'
mistake $D '(PVR_TRIANGLE_PIECES * PVR_TRIANGLE_PIECE + own + PVR_PAGES_BYTES)' '(PVR_TRIANGLE_PIECES * PVR_TRIANGLE_PIECE + PVR_PAGES_BYTES)' 'too little memory for the picture'
mistake $D 'i, LGA_GPU_DRAW_BEFORE);' 'i, PVR_TRIANGLE_BLUE);' 'a memory that looks right before anything is drawn'
mistake $D '4ull * to->stride * to->height + PVR_PAGES_BYTES - 1' '4ull * to->stride * to->height' 'the last page of the frame left out'
mistake $D '4ull * to->stride * to->height' '4ull * to->width * to->height' 'the frame taken for as narrow as what is seen'
mistake $D 'd->piece[i].size, !picture, &' 'd->piece[i].size, picture, &' 'the job can be written to, and the picture not'
mistake $D 'picture ? PVR_USER_GENERAL : i, d' 'PVR_USER_GENERAL, d' 'everything in one heap'
mistake $D ' + (to->pa & (PVR_PAGES_BYTES - 1))' '' 'a frame that starts in a page drawn at the start of the page'
mistake $D '		} else if (why != PVR_CLIENT_LATER) {' '		} else if (why == PVR_CLIENT_LATER) {' 'no patience'
mistake $D '			sent++;' '			sent = pictures;' 'one picture instead of many'
mistake $D '	while ((state = pvr_client_job(&d->client, d->job.number)) == PVR_USER_NOT_YET) {' '	while ((state = pvr_client_job(&d->client, d->job.number)) == PVR_USER_NOT_YET && 0) {' 'nobody waits for the picture'
mistake $D 'state != PVR_USER_DONE || d->client.line[PVR_USER_PICTURES].failed != 0' 'state == PVR_USER_NOT_YET' 'a picture that was given up called done'
mistake $D 'state != PVR_USER_DONE || d->client.line[PVR_USER_PICTURES].failed != 0' 'state != PVR_USER_DONE' 'one that was given up among many not seen'
mistake $D '	hw->ring(hw->share.ctx);
	while (pvr_kccb_result' '	while (pvr_kccb_result' 'the cache written back without the ring'
mistake $D '		if (lga_gpu_work_since(w, start) >= LGA_GPU_JOB_MS) {' '		if (0) {' 'waits for ever for the cache'
mistake $D '	if (why == NULL || !lga_gpu_draw_write_back(d) ||' '	if (why == NULL || 1 ||' 'a picture in the cache called a failure'
mistake $D '!lga_gpu_draw_write_back(d) || pvr_triangle_look(t, to->read, to->ctx, &again) != NULL' '!lga_gpu_draw_write_back(d) || (pvr_triangle_look(t, to->read, to->ctx, &again), 0)' 'a wrong picture called late'
mistake $D '	d->late = true;' '' 'nobody told that the cache had it'
mistake $D '	d->seen = again;' '' 'what was seen first said of the picture that came late'
mistake $D '	lga_gpu_clients_end(&d->all, &d->client);' '' 'nothing given back'
mistake $D '!d->gone && pvr_recovery_may_send(&w->recovery) &&' '!d->gone &&' 'waits for a GPU that is lost'
mistake $D '	return pvr_pool_give(&w->pool, d->memory, d->pages) == 0;' '	return true;' 'the memory kept'
mistake $D '		if (!d->gone || d->piece[i].out) {
			return false;
		}' '' 'memory given to others while the GPU may write to it'
mistake $D '		(void)pvr_pool_give(&w->pool, d->memory, d->pages);
		return "no room for an address' '		return "no room for an address' 'memory lost when there is no address space'
mistake $D '&d->client, memory, true)' '&d->client, memory, false)' 'a program'\''s rights for the kernel'\''s own'
echo "lga-gpu-draw-test: $n mistakes, all caught"
