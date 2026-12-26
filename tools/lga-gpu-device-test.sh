#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's GPU for programs (drivers/soc/lga/gpu/hakios.lga_gpu_device.c) on this machine: the file as it is, over
# threads, locks and memory of the computer's (tools/xnu_threads.h), run by tools/lga_gpu_device_test.c with several
# programs at once: under the address and undefined-behaviour sanitizers, then under the thread sanitizer.
# Then the same test against copies with one mistake in each: every one has to fail, or the test would not have caught
# that mistake.
# usage: tools/lga-gpu-device-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output> <more>
	cc -O1 -g -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter $3 -fsanitize=${sanitize:-address,undefined} \
		-fno-sanitize-recover=all -I "$1" -I tools tools/lga_gpu_device_test.c -o "$2" -lpthread
}
mkdir "$tmp/src" && cp drivers/soc/lga/gpu/hakios.lga_gpu_*.h drivers/soc/lga/gpu/hakios.lga_gpu.h drivers/soc/lga/gpu/hakios.lga_gpu_device.c \
	drivers/gpu/pvr/hakios.pvr_*.h drivers/gpu/pvr/*/hakios.pvr_*.h "$tmp/src/"
for h in kern/clock kern/kern_types kern/locks kern/sched_prim kern/thread mach/mach_types mach/vm_param machine/atomic vm/vm_kern \
	sys/hakios.log sys/hakios.xnu; do
	mkdir -p "$tmp/src/${h%/*}"
	echo '#include "xnu_threads.h"' > "$tmp/src/$h.h"
done
build "$tmp/src" "$tmp/lga_gpu_device_test"
"$tmp/lga_gpu_device_test"
# the thread sanitizer wants its addresses where they are without randomness, and says nothing else when it is not so
calm=none      # the thread sanitizer cannot start under the address randomisation of some Linux kernels; macOS has no such trouble
if [ "$(uname)" = Darwin ]; then calm=; elif setarch "$(uname -m)" -R true 2>/dev/null; then calm="setarch $(uname -m) -R"; fi
if [ "$calm" != none ]; then
	sanitize=thread build "$tmp/src" "$tmp/lga_gpu_device_threads"
	$calm "$tmp/lga_gpu_device_threads"
else
	echo "lga-gpu-device-test: no thread sanitizer here"
fi

n=0
: > "$tmp/caught"
one_mistake() { # one_mistake <its number> <as below>
	m=$tmp/m$1
	cp -R "$tmp/src" "$m"
	python3 - "$m/$2" "$3" "$4" <<'PY' || return 1
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-gpu-device-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$m" "$m/test" -w || return 1
	if timeout 60 "$m/test" >/dev/null 2>&1; then
		echo "lga-gpu-device-test: NOT CAUGHT: $5" >&2
		return 1
	fi
	echo "lga-gpu-device-test: caught: $5"
	echo "$5" >> "$tmp/caught"
	rm -rf "$m"
}
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>; four at a time, for many end only by their time
	n=$((n + 1))
	one_mistake "$n" "$@" &
	if [ $((n % 4)) -eq 0 ]; then wait; fi
}
D=hakios.lga_gpu_device.c
S=hakios.pvr_shown.h
mistake $D '	lck_mtx_unlock(&shown_lock);
	thread_wakeup((event_t)&looks);' '	lck_mtx_unlock(&shown_lock);' 'who waits for a job is not woken'
mistake $D '	if (went) {
		thread_wakeup((event_t)&shown);' '	if (went) {' 'who waits for a surface is not woken'
mistake $D '	if (pvr_shown_look(&shown, c, NULL)) {
		thread_wakeup((event_t)&shown);' '	if (pvr_shown_look(&shown, c, NULL)) {' 'who waits for the surface of a program that ended is not woken'
mistake $D '	tell_shown();
	if (went) {' '	if (went) {' 'the number of surfaces being drawn never less'
mistake $D 'written->surface);
			tell_shown();' 'written->surface);' 'a surface being drawn not counted'
mistake $D '		tell_shown();
		lck_mtx_unlock(&shown_lock);
		os_atomic_store(&used' '		lck_mtx_unlock(&shown_lock);
		os_atomic_store(&used' 'a new connection told that nothing is being drawn'
mistake $D '!has_surface(c, written->surface) ? PVR_CLIENT_BAD :' '' 'any surface held back from the display'
mistake $D ' && left != 0 && surface != 0; i++' ' && left != 0; i++' 'memory that is no surface taken for one'
mistake $D 'if (c->memory[i].state == PVR_MEMORY_HELD) {
			if' 'if (c->memory[i].state != PVR_MEMORY_NONE) {
			if' 'a surface that was given up'
mistake $D 'pvr_shown_others(&shown, c)' 'pvr_shown_others(&shown, NULL)' 'its own surfaces counted'
mistake $D '!(drawn = pvr_shown_drawn(&shown, c, surface))' '!(drawn = pvr_shown_drawn(&shown, NULL, surface))' 'a program waits for its own jobs'
mistake $D '	if (pvr_shown_look(&shown, c, NULL)) {' '	if (0) {' 'surfaces of a program that ended never over'
mistake $D '		if (c->status == NULL) {
			continue;
		}' '' 'the page of a program that is gone written to'
mistake $D '	returned = NULL;
	lck_mtx_unlock(&lock);' '	returned = NULL;' 'memory given back with the lock held'
mistake $D '	m->next = returned;' '	m->next = NULL;' 'only the last piece given back'
mistake $D '		os_atomic_store(&used, true, release);
' '' 'nobody told that the GPU was used'
mistake $D '	connections--;' '' 'connections never fewer'
mistake $D '	kmem_free(kernel_map, (vm_offset_t)c, round_page(sizeof(*c)));' '' 'a connection never freed'
mistake $D '	kmem_free(kernel_map, (vm_offset_t)p->owner, (vm_size_t)p->pages * PVR_POOL_PAGE);' '' 'pages never freed'
mistake $D '	FlushPoC_DcacheRegion(va, bytes);' '' 'the zeros of new pages left in the cache'
mistake $D 'connections > CONNECTIONS_MOST ? PVR_CLIENT_NO_ROOM :' '' 'any number of connections'
mistake $D '!up ? PVR_CLIENT_ENDED : ' '' 'opened before there is a GPU'
mistake $D '	if (c->status == NULL) {
		connection_free(c);
	}
}' '}' 'a connection dropped before it was over kept for ever'
mistake $D '	if (c->status == NULL) {
		connection_free(c);
	}
}' '	connection_free(c);
}' 'a connection freed that its owner still has'
mistake $D '	if (c->gone) {
		connection_free(c);
	}' '' 'a connection dropped behind its end kept for ever'
mistake $D '	if (c->gone) {
		connection_free(c);
	}' '	connection_free(c);' 'a connection freed that the GPU still has'
mistake $D 'state = c->client.ending ? PVR_CLIENT_ENDED : pvr_client_job(&c->client, wait->job);' 'state = pvr_client_job(&c->client, wait->job);' 'waits on a connection that is closed'
mistake $D ' :
		    pvr_client_job(&c->client, written->job);' ' :
		    PVR_USER_NOT_YET;' 'surfaces of jobs that are not'
mistake $D '	if (*handle == 0) {
		memory_back(NULL, m);
	} else' '	if (*handle == 0) {
	} else' 'refused memory never given back'
mistake $D '	} else {
		*handle = 0;                            /* on its way back already */
	}' '	}' 'a handle for memory that was refused'
mistake $D '		if (why != PVR_CLIENT_LATER || slept != 0) {' '		if (why != PVR_CLIENT_LATER || 1) {' 'a full queue is an error'
mistake $D '		if (why != PVR_CLIENT_LATER || slept != 0) {' '		if (why != PVR_CLIENT_LATER) {' 'a killed program sends for ever'
mistake $D '		if (state != PVR_USER_NOT_YET || slept != 0) {' '		if (state != PVR_USER_NOT_YET) {' 'a killed program waits for ever'
mistake $D 'state == PVR_USER_NOT_YET && slept == EINTR ? EINTR : 0' '0' 'nobody told that the wait was broken off'
mistake $D 'slept = wait->ns == 0 ? ETIMEDOUT : 0' 'slept = ETIMEDOUT' 'waits never wait'
mistake $D 'busy ? LOOK_MS : IDLE_MS' 'busy ? LOOK_MS : LOOK_MS' 'the thread never rests'
mistake $D '	lck_mtx_lock(&lock);
	busy = lga_gpu_clients_look(&all);' '	lck_mtx_lock(&lock);
	busy = true;' 'nobody looks'
mistake $D '	hakios_pvr_publish();' '	thread_wakeup(&looks);' 'programs cannot find it'
mistake $D 'os_atomic_store(&c->status->failed, one->line[0].failed + one->line[1].failed, relaxed);' '' 'failed jobs not told of'
mistake $D 'why == PVR_CLIENT_NO_ROOM ? ENOMEM' 'why == PVR_CLIENT_NO_ROOM ? EINVAL' 'no room called a mistake'
wait
if [ "$(wc -l < "$tmp/caught")" -ne "$n" ]; then
	echo "lga-gpu-device-test: not every one of the $n mistakes was caught" >&2
	exit 1
fi
echo "lga-gpu-device-test: $n mistakes, all caught"
