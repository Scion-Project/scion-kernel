#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's always-on core (drivers/soc/lga/aoc), on this machine: the driver's files as they stand, built with
# tools/lga_aoc_test.c under the address and undefined-behaviour sanitizers, on real threads, against a made-up phone and a
# made-up firmware (tools/aoc_model.h), from lga_aoc=N to messages in both directions and through every failure on the way;
# once more under the thread sanitizer. Then the same with one mistake in each copy: every one has to fail, or the test would
# not have caught that mistake.
# usage: tools/lga-aoc-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
FILES="hakios.lga_aoc.c hakios.lga_aoc_hw.c hakios.lga_aoc_bells.c hakios.lga_aoc_ports.c"
SEARCH="-I drivers/soc/lga/cpm -I drivers/soc/lga/gsa -I drivers/soc/lga/board -I drivers/soc/trusty -I drivers/storage/super"
# the kernel's headers those files name: all of them tools/lga_aoc_kernel.h
for h in hakios.kern.h libkern/libkern.h vm/memory_types.h kern/clock.h kern/kalloc.h kern/locks.h kern/sched_prim.h kern/startup.h kern/thread.h kern/thread_call.h machine/atomic.h \
    machine/machine_routines.h mach/mach_time.h mach/mach_types.h mach/vm_param.h pexpert/pexpert.h sys/errno.h sys/hakios.log.h \
    sys/hakios.xnu.h sys/param.h sys/proc.h sys/random.h sys/systm.h hakios.gic.h hakios.lga_board.h; do
	mkdir -p "$tmp/kernel/$(dirname $h)"
	echo '#include "lga_aoc_kernel.h"' > "$tmp/kernel/$h"
done
# (macOS's <errno.h> is its <sys/errno.h>, which the line above hid)
printf '#include_next <sys/errno.h>\n#include "lga_aoc_kernel.h"\n' > "$tmp/kernel/sys/errno.h"
mkdir "$tmp/right"
cp drivers/soc/lga/aoc/*.h drivers/soc/lga/aoc/*.c "$tmp/right/"
# build <directory of the files> <output> <sanitizers> <more> <the only file that changed, if it is none that others name>
build() {
	files="tools/lga_aoc_test.c"
	for f in $FILES; do files="$files $1/$f"; done
	list=
	for f in $files; do
		o=$1/$(basename "$f" .c).o
		if [ -z "$5" ] || [ "$(basename "$f")" = "$5" ]; then
			cc -O1 -g -Wall -Wextra -Werror -Wno-missing-field-initializers $4 -fsanitize=$3 -fno-sanitize-recover=all -D_GNU_SOURCE \
			    -I "$tmp/kernel" -I "$1" $SEARCH -I tools -c "$f" -o "$o" || return 1
		fi
		list="$list $o"
	done
	cc -fsanitize=$3 -pthread $list -o "$2"
}
cp -r "$tmp/right" "$tmp/threads"
build "$tmp/threads" "$tmp/test-threads" thread "-Wno-unknown-warning-option -Wno-tsan -DTIME_SCALE=4" ""
build "$tmp/right" "$tmp/test" address,undefined "" ""
"$tmp/test"
# (the thread sanitizer cannot live with every random layout of memory Linux makes: this one is not random)
# (the made-up firmware is another computer: its accesses to the shared memory are not this one's threads)
printf 'race:put32\nrace:all_zero\n' > "$tmp/not-ours"
# (setarch: the thread sanitizer cannot start under the address randomisation of some Linux kernels; macOS has no such trouble)
calm=; [ "$(uname)" != Linux ] || calm="setarch -R"
TSAN_OPTIONS="suppressions=$tmp/not-ours" $calm "$tmp/test-threads" > "$tmp/threads.log" 2>&1 || { cat "$tmp/threads.log" >&2; exit 1; }
echo "lga-aoc-test: the same under the thread sanitizer"

n=0
: > "$tmp/caught"
one_mistake() { # one_mistake <its number> <as below>
	m=$tmp/m$1
	cp -r "$tmp/right" "$m"
	python3 - "$m/$2" "$3" "$4" <<'PY' || return 1
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-aoc-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	case $2 in *.c) only=$2 ;; *) only= ;; esac
	build "$m" "$m/test" address,undefined -w "$only" || return 1
	if AOC_FIRST=1 timeout 200 "$m/test" >/dev/null 2>&1; then
		echo "lga-aoc-test: NOT CAUGHT: $5" >&2
		return 1
	fi
	echo "lga-aoc-test: caught: $5"
	echo "$5" >> "$tmp/caught"
	rm -rf "$m"
}
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>; four at a time
	n=$((n + 1))
	one_mistake "$n" "$@" &
	if [ $((n % 4)) -eq 0 ]; then wait; fi
}
H=hakios.lga_aoc_hw.c
D=hakios.lga_aoc.c
B=hakios.lga_aoc_bells.c
P=hakios.lga_aoc_ports.c
I=hakios.aoc_ipc.h
F=hakios.aoc_image.h
K=hakios.aoc_params.h
# the steps and the leave each needs
mistake $D 'if (!lga_board_is_phone()) {' 'if (0) {' 'QEMU taken for the phone'
mistake $D 'why == NULL && step < LGA_AOC_STEP_START' 'why == NULL && step < LGA_AOC_STEP_IMAGE' 'started a step early'
mistake $D 'return step >= LGA_AOC_STEP_USE;' 'return step >= LGA_AOC_STEP_START;' 'used a step early'
mistake $D 'step >= LGA_AOC_STEP_ASK ?' 'step >= LGA_AOC_STEP_LOOK ?' 'the trusted service asked by a mere look'
mistake $D 'may_power = power == 1;' 'may_power = true;' 'the supplies switched on without leave'
mistake $D 'lga_aoc_hw_supplies(false)' 'lga_aoc_hw_supplies(true)' 'the supplies switched on by a mere look'
mistake $H 'if (!may) {' 'if (0) {' 'the supplies switched on whatever was said'
mistake $H 'return state == 2 || state == 3 ? NULL' 'return state != 77 ? NULL' 'registers read without power'
# the order of the start
mistake $D '	why = why != NULL ? why : state_is(AOC_ASK_STATE, AOC_EMPTY, "before");
' '' 'one that runs written over'
mistake $D '	lga_aoc_hw_release();
' '' 'the reset not let go'
mistake $D '	lga_aoc_bells_open();
' '' 'nobody listening when it starts'
mistake $D '	aoc_params_write(shared->at, lga_aoc_hw_seed());
' '' 'started without being told anything'
mistake $D 'why = state_is(AOC_ASK_START, AOC_RUNNING, "started");
	why = why != NULL ? why : wait_online(shared);' 'why = state_is(AOC_ASK_START, AOC_RUNNING, "started");' 'its tables read before it has written them'
mistake $D 'if (waited >= ONLINE_WAIT_MS) {' 'if (waited >= 100) {' 'given up too soon'
mistake $D 'if (why == NULL && state == AOC_LOADED) {' 'if (0) {' 'a refused start left in it'
mistake $D 'why == NULL && state == AOC_RUNNING) {' 'why == NULL && 0) {' 'one that crashed never shut down'
mistake $D '	if (why == NULL) {
		now_runs(false);' '	{
		now_runs(false);' 'one that does not stop taken for stopped'
mistake $D '		if (begun) {' '		if (0) {' 'nothing taken down after a failure'
mistake $D 'why = left == 0 ?' 'why = left == 77 ?' 'started again without leave'
mistake $H 'if (pmap_valid_address(AOC_MEMORY_PA + off)) {' 'if (off == 0 && pmap_valid_address(AOC_MEMORY_PA + off)) {' "the kernel's own memory written over"
mistake $H '	aoc_ipc_zero(&whole, image->body_size, header_at - image->body_size);
' '' 'old bytes left behind the image'
mistake $H '	aoc_ipc_zero(&shared, 0, shared.size);
' '' 'old bytes left in the shared memory'
mistake $H '	ml_io_unmap((vm_offset_t)whole.at, image->shared);
' '' 'the image still mapped when it is checked'
mistake $H 'aoc_ipc_out(&whole, header_at, image->header, image->header_size);' 'aoc_ipc_out(&whole, header_at, image->header, 512);' 'part of the header forgotten'
# what it is told
mistake $K '{ 0x1001, 0x00070303 },' '{ 0x1001, 0x00070403 },' "the Pixel 10 Pro's board"
mistake $K '{ 0x1009, 1 },' '{ 0x1009, 0 },' 'the voltage as the 10 Pro was told'
mistake $K '{ 0x1012, 0x10 },' '{ 0x1012, 0 },' 'no chip revision'
mistake $K '{ 0x1015, 1 },' '{ 0x1015, 0 },' "not what Android's daemon sets"
mistake $K '{ 0x100c, 0 },' '{ 0x100c, 0x9abdc000 },' 'an address for a heap Android has none for'
mistake $K 'aoc_put32(at + 16 + 12 * i, 4);' 'aoc_put32(at + 16 + 12 * i, 8);' 'a wrong length of a value'
mistake $K '#define AOC_HEAP_SENSOR         (AOC_HEAP_TPU - AOC_HEAP_SENSOR_SIZE)' '#define AOC_HEAP_SENSOR         (AOC_MEMORY_SIZE - AOC_HEAP_SENSOR_SIZE)' 'two heaps in one place'
# the image
mistake $F "return kind == 0 ? \"an image without a signature: never started\" : \"a header of a kind this kernel does not know\";" 'i->post_quantum = false;' 'an unsigned image taken'
mistake $F 'return offset <= size && length <= size - offset;' 'return offset + length <= size;' 'a length that runs over the end of a word'
mistake $F 'if (aoc_le32(settings + 4) != AOC_MEMORY_PA) {' 'if (0) {' 'an image for another place'
mistake $F 'i->body_size > i->shared - i->header_size) {' 'i->body_size > i->shared) {' "a body over its header's place"
mistake $F 'if (size < (uint64_t)i->header_size + AOC_BODY_HEADER) {' 'if (size < i->header_size) {' 'a file read behind its end'
mistake $F 'if (at == AOC_VERSION_TEXT) {' 'if (0) {' 'a version without an end'
# the shared memory
mistake $I 'return at <= m->size && bytes <= m->size - at;' 'return at + bytes <= m->size + 64;' 'a little behind the shared memory'
mistake $I 'if (c->services == 0 || c->services > AOC_SERVICES_MOST) {' 'if (0) {' 'any number of services'
mistake $I 'if (n >= AOC_BELLS) {' 'if (0) {' 'a doorbell there is not'
mistake $I '	if (s->bell_in >= AOC_BELLS) {' '	if (0) {' 'waiting for a doorbell there is not'
mistake $I 'n = n != 0 ? n : flags & 0xff;' 'n = flags & 0xff;' 'the older place of the bell not looked at'
mistake $I 's->bell_in = n == 0xff ? s->bell_out : (uint8_t)n;' 's->bell_in = s->bell_out;' 'a service with two bells heard on the wrong one'
mistake $I 'if (w->ring ? n > room - waiting : waiting == room) {' 'if (w->ring ? n > room : waiting == room) {' 'a stream written over'
mistake $I 'if (w->ring ? n > room - waiting : waiting == room) {' 'if (w->ring ? n > room - waiting : 0) {' 'a queue written over'
mistake $I '	if (waiting > room) {' '	if (0) {' 'counters that cannot be believed'
mistake $I 'if (waiting > aoc_way_room(w)) {' 'if (0) {' 'more taken than there can be'
mistake $I 'if (length > w->size - AOC_SLOT_HEADER || length > room) {' 'if (length > room) {' 'a message longer than its slot'
mistake $I 'if (length > w->size - AOC_SLOT_HEADER || length > room) {' 'if (length > w->size - AOC_SLOT_HEADER) {' 'a message longer than the room for it'
mistake $I '			aoc_way_step(m, w, AOC_TAKEN, 1);
' '' 'a message too long in the way for ever'
mistake $I '		aoc_ipc_put(m, at + 4, 0);
' '' 'the rest of the header not cleared'
mistake $I 'aoc_ipc_in(m, w->data, in + first, n - first);' 'aoc_ipc_in(m, w->data + place, in + first, n - first);' 'a stream not followed over its end'
mistake $I 'aoc_ipc_out(m, w->data, out + first, n - first);' '(void)out;' 'the end of a piece lost'
mistake $I 'aoc_way_step(m, w, AOC_SENT, w->ring ? n : 1);' 'aoc_way_step(m, w, AOC_SENT, n);' 'a message counted in bytes'
# doorbells
mistake $B 'MBA_CONFIG_AUTO_ACK | MBA_CONFIG_MSG);' 'MBA_CONFIG_MSG);' 'rings never acknowledged'
mistake $B '~MBA_CONFIG_ACK) |' '~0u) | MBA_CONFIG_ACK |' 'its own rings heard'
mistake $B '		bell_wr(bell, MBA_STATUS, status);
' '' 'a ring never cleared'
mistake $B '#define BELL_INTID(n)           (32u + (n))' '#define BELL_INTID(n)           (n)' 'interrupts of something else'
mistake $B 'if (++strays[bell] >= STRAYS_MOST) {' 'if (0) {' 'a line stuck for ever'
mistake $B 'part = blind != 0 && ms > LOOK_MS ? LOOK_MS : ms;' 'part = ms;' 'without interrupts only now and then'
mistake $B 'blind = ((1u << AOC_BELLS) - 1) & (~attached | os_atomic_load(&held, relaxed));' 'blind = 0;' 'nothing heard without interrupts'
# the ports
mistake $P 'if (!lga_aoc_may_be_used()) {' 'if (0) {' 'a port opened that never can be used'
mistake $P 'ring = !port->service.ring || port->service.push;' 'ring = true;' 'every piece of a stream rung for'
mistake $P 'ring = !port->service.ring || port->service.push;' 'ring = !port->service.ring;' 'a pushed stream not rung for'
mistake $P 'bell = port->service.bell_out;' 'bell = port->service.bell_in;' 'the wrong bell rung'
mistake $P '		ports[i].online = false;                /* all of them before the first is told */
' '' 'a port online after the crash'
mistake $P 'if (ports[i].client != NULL && ports[i].told) {' 'if (0) {' 'a client not told of the crash'
mistake $P 'p->client != NULL && p->online && (bells & (1u << p->service.bell_in)) != 0' 'p->client != NULL && p->online && bells != 0' "every client told of every bell"
mistake $P 'p = ports[i].client == NULL ? &ports[i] : NULL;' 'p = &ports[i];' 'a port given to two'
mistake $P '	lga_aoc_bells_kick();                           /* it may run already */
' '' 'a client who comes late waits for a bell'
mistake $D '} else if (in_trouble()) {' '} else if (0) {' "a client's word not taken"
mistake $D '} else if (!aoc_ipc_runs(shared)) {' '} else if (0) {' 'a firmware that is gone not noticed'
mistake $D 'if ((bells & (1u << AOC_BELL_CRASH)) != 0) {' 'if (0) {' 'its own word about its crash not heard'
mistake hakios.aoc_crash.h '#define AOC_CRASH_PARTS_NEW     112u' '#define AOC_CRASH_PARTS_NEW     108u' 'its words looked for in the wrong place'
mistake hakios.aoc_crash.h '#define AOC_CRASH_PARTS_OLD     36u' '#define AOC_CRASH_PARTS_OLD     40u' '... and in the older one'
mistake hakios.aoc_hwmgr.h 'case AOC_ASK_SHUTDOWN:  m[1] = 4; return 8;' 'case AOC_ASK_SHUTDOWN:  m[1] = 6; return 8;' 'a reset for a shutdown'
mistake hakios.aoc_hwmgr.h '	if (a[1] != 0) {' '	if (0) {' 'a refusal taken for done'
wait
if [ "$(wc -l < "$tmp/caught")" -ne "$n" ]; then
	echo "lga-aoc-test: not every one of the $n mistakes was caught" >&2
	exit 1
fi
echo "lga-aoc-test: $n mistakes, all caught"
