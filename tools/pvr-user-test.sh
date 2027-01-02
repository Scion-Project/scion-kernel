#!/bin/sh
# SPDX-License-Identifier: MIT-0
# What programs can ask of a PowerVR core, and what becomes of it (drivers/gpu/pvr/user, drivers/gpu/pvr/compute) on this
# machine: tools/pvr_user_test.c built against the headers under the address and undefined-behaviour sanitizers and run
# against tools/pvr_fw_model.h's firmware and tools/pvr_draw_model.h's sorting unit.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/pvr-user-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter -fsanitize=address,undefined \
		-fno-sanitize-recover=all -I "$1" -I tools tools/pvr_user_test.c -o "$2"
}
mkdir "$tmp/src" && cp drivers/gpu/pvr/hakios.pvr_*.h drivers/gpu/pvr/*/hakios.pvr_*.h "$tmp/src/"
build "$tmp/src" "$tmp/pvr_user_test"
"$tmp/pvr_user_test"

n=0
: > "$tmp/caught"
one_mistake() { # one_mistake <its number> <as below>
	m=$tmp/m$1
	mkdir "$m" && cp "$tmp/src/"*.h "$m/" || return 1
	python3 - "$m/hakios.$2.h" "$3" "$4" <<'PY' || return 1
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("pvr-user-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$m" "$m/test" || return 1
	if timeout 60 "$m/test" >/dev/null 2>&1; then
		echo "pvr-user-test: NOT CAUGHT: $5" >&2
		return 1
	fi
	echo "pvr-user-test: caught: $5"
	echo "$5" >> "$tmp/caught"
	rm -rf "$m"
}
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>; four at a time
	n=$((n + 1))
	one_mistake "$n" "$@" &
	if [ $((n % 4)) -eq 0 ]; then wait; fi
}
mistake pvr_take 'from->samples_log2 > 3 ||' 'from->samples_log2 > 256 ||' 'samples cut to size'
mistake pvr_take 'from->pixel_words > PVR_PASS_PIXEL_WORDS ||' '' 'pixel words cut to size'
mistake pvr_take '(from->flags & ~PVR_USER_PASS_FLAGS) != 0 ||' '' 'a flag nobody knows'
mistake pvr_take 'from->vertex_shared > PVR_TAKE_SHARED_MOST ||' '' 'more registers than there are'
mistake pvr_take 'va - base < size &&' '' 'an address behind its heap'
mistake pvr_take ' && (va & (align - 1)) == 0;' ';' 'an address in between'
mistake pvr_take '	    !pvr_take_in(from->root, PVR_HEAP_GENERAL_BASE, PVR_HEAP_GENERAL_SIZE, 16)) {' '	    false) {' 'a list anywhere'
mistake pvr_take 'return (state & ~PVR_TAKE_IMAGE_BITS) == 0 && ' 'return ' 'bits of an image nobody knows'
mistake pvr_take '(state >> 8 & 1) != 0 && ' '' 'an image without its bit'
mistake pvr_take 'w[2] == height - 1 && w[3] == width - 1' 'w[2] == height - 1' 'an image wider than the picture'
mistake pvr_take 'w[2] == height - 1 && w[3] == width - 1' 'w[3] == width - 1' 'an image higher than the picture'
mistake pvr_take ' && w[4] == 0 &&' ' &&' 'a word that is always zero'
mistake pvr_take 'w[5] >= width - 1 && ' '' 'rows that are shorter than the picture'
mistake pvr_take ' && w[5] < PVR_TAKE_ROW_MOST;' ';' 'rows without an end'
mistake pvr_take '	if (from->images > PVR_STORES_MOST) {' '	if (from->images > 100) {' 'more images than there can be'
mistake pvr_take '	to->program = from->program;
' '' 'no program at a tile'\''s end'
mistake pvr_take 'from->shared_data_words <= PVR_TAKE_SHARED_MOST && ' '' 'more shared words than registers'
mistake pvr_take ' && from->shared_registers <= PVR_TAKE_SHARED_MOST;' ';' 'more shared registers than there are'
mistake pvr_take 'return !to->loads && !to->stores && va == 0;' 'return !to->loads && !to->stores;' 'an address for no image'
mistake pvr_take 'return !to->loads && !to->stores && va == 0;' 'return true;' 'an image that is not there loaded'
mistake pvr_take '	return pvr_take_in(va, PVR_HEAP_GENERAL_BASE, PVR_HEAP_GENERAL_SIZE, 16);' '	return true;' 'a depth image in the core'\''s own memory'
mistake pvr_take 'from->depth_kind > PVR_DEPTH_32F_STENCIL_8 || ' '' 'a depth format that is none'
mistake pvr_take 'from->stencil_clear > 0xff || ' '' 'a stencil value cut to size'
mistake pvr_take 'from->depth_bytes > PVR_TAKE_LAYER_MOST ||' '' 'a depth image without an end'
mistake pvr_take '(from->depth_width != 0 && from->depth_width < from->width)' 'false' 'a depth image narrower than the picture'
mistake pvr_take '(from->depth_height != 0 && from->depth_height < from->height)' 'false' 'a depth image lower than the picture'
mistake pvr_take 'from->depth_width > PVR_PASS_SIDE_MOST || ' '' 'a depth image too wide'
mistake pvr_take 'PVR_USER_STENCIL, PVR_USER_STENCIL_LOADS, PVR_USER_STENCIL_STORES' 'PVR_USER_STENCIL, PVR_USER_STENCIL_STORES, PVR_USER_STENCIL_LOADS' 'a stencil loaded for stored'
mistake pvr_take '	    pvr_take_stores(&to->spill, &from->spill, from->width, from->height) &&
' '	    pvr_take_stores(&to->spill, &from->end, from->width, from->height) &&
' 'the wrong images when the lists are full'
mistake pvr_take 'pvr_take_background(&to->again, &from->again)' 'pvr_take_background(&to->again, &from->background)' 'the wrong start when the lists were full'
mistake pvr_take ' && pvr_pass_valid(to);' ';' 'scratch that is none'
mistake pvr_line 'return l->sent = l->base + number;' 'return l->sent = number;' 'a new queue'\''s jobs named like the old one'\''s'
mistake pvr_line 'place > l->over && place <= l->sent' 'place <= l->sent' 'jobs that are over no longer over'
mistake pvr_line 'place > l->over && place <= l->sent' 'place > l->over' 'jobs done that were never sent'
mistake pvr_line '		l->over = l->gone = place;' '		l->over = place;' 'memory never free'
mistake pvr_line '	l->over = l->sent;
' '	l->over = l->gone = l->sent;
' 'memory free while the firmware has the job'
mistake pvr_line '.first = l->over + 1;' '.first = l->over;' 'a job that was done said to have failed'
mistake pvr_line '	l->base = l->gone = l->sent;' '	l->gone = l->sent;' 'places that start again'
mistake pvr_line '	l->base = l->gone = l->sent;' '	l->base = l->sent;' 'memory kept for ever after a hang'
mistake pvr_line 'i < PVR_LINE_FAILS && ' '' 'failures read from behind their end'
mistake pvr_line 'l->failed += l->sent - l->over;' 'l->failed++;' 'failures counted, not jobs'
mistake pvr_compute 'i == PVR_COMPUTE_ZEROS)' 'false)' 'zeros a shader can write to'
mistake pvr_compute '.state = stack + PVR_COMPUTE_STATE' '.state = stack' 'the stack over the state'
mistake pvr_compute '		c->over = c->writing;' '		c->over = c->queue.done;
		c->writing = 0;
		return false;' '... jobs over that were done since'
mistake pvr_compute '	if (c->writing != 0 && pvr_kccb_result(io, s, c->slot) != 0) {' '	if (c->writing != 0) {' 'over before the cache is written back'
mistake pvr_compute 'if (c->phase == PVR_COMPUTE_CONTEXT_GOES && (!known || c->queue.sent == 0)) {' 'if (c->phase == PVR_COMPUTE_CONTEXT_GOES && (c->queue.sent == 0)) {' 'a new firmware asked about an old context'
mistake pvr_compute 'if (c->phase == PVR_COMPUTE_CONTEXT_GOES && (!known || c->queue.sent == 0)) {' 'if (c->phase == PVR_COMPUTE_CONTEXT_GOES) {' 'a context thrown away that the firmware knows'
mistake pvr_compute '		gone = pvr_vm_gone(c->vm, &c->piece[i]) && gone;' '		(void)pvr_vm_gone(c->vm, &c->piece[i]);' 'the stack given back too early'
mistake pvr_compute '		c->io->give(c->io->ctx, &c->memory);' '		;' 'the stack never given back'
mistake pvr_client 'm->last[i] = c->line[i].sent;' 'm->last[i] = c->line[i].over;' 'memory taken from jobs on their way'
mistake pvr_client 'm->last[PVR_USER_PICTURES] <= c->line[PVR_USER_PICTURES].gone &&' 'm->last[PVR_USER_PICTURES] <= c->line[PVR_USER_PICTURES].over &&' 'memory taken from a picture that hung'
mistake pvr_client 'm->last[PVR_USER_COMPUTE] <= c->line[PVR_USER_COMPUTE].gone' 'true' 'memory taken from compute'
mistake pvr_client 'm->state == PVR_MEMORY_DROPPED && pvr_vm_release(&c->vm, &m->at);' 'm->state == PVR_MEMORY_DROPPED;' 'memory given back before the cache is empty'
mistake pvr_client 'return m->state == PVR_MEMORY_DROPPED && pvr_vm_release' 'return pvr_vm_release' 'memory given back once the page tables are forgotten'
mistake pvr_client '		pvr_client_after_all(c, m, PVR_MEMORY_LEFT);    /* also those sent since the program gave it up */' '		m->state = PVR_MEMORY_LEFT;' 'a job that named it late not waited for'
mistake pvr_client '	} else if (m->state == PVR_MEMORY_LEFT && idle && pvr_vm_drop' '	} else if (m->state == PVR_MEMORY_LEFT && pvr_vm_drop' 'the cache emptied under a job'
mistake pvr_client 'pvr_vm_unmap(&c->vm, &m->at, false);' 'pvr_vm_unmap(&c->vm, &m->at, true);' 'the cache emptied for nothing'
mistake pvr_client '		*at = m->next;
' '		*at = 0;
' 'the others that go forgotten'
mistake pvr_client '		c->bytes -= size;
' '' 'bytes counted for ever'
mistake pvr_client '((pa | len) & (PVR_PAGES_BYTES - 1)) != 0' 'len < PVR_PAGES_BYTES' 'memory not in whole pages'
mistake pvr_client '(size & (PVR_PAGES_BYTES - 1)) != 0 || ' '' 'half a page'
mistake pvr_client '	if (size > PVR_CLIENT_BYTES_MOST - c->bytes) {' '	if (size > PVR_CLIENT_BYTES_MOST) {' 'more memory than a connection can have'
mistake pvr_client '	if (heap >= PVR_USER_HEAPS || ' '	if (heap > PVR_USER_HEAPS || ' 'a heap that is not a program'\''s'
mistake pvr_client '	if (m->state != PVR_MEMORY_NONE) {
		return PVR_CLIENT_NO_ROOM;' '	if (0) {
		return PVR_CLIENT_NO_ROOM;' 'a handle given twice'
mistake pvr_client 'handle != 0 && handle <= PVR_CLIENT_MEMORIES' 'handle != 0 && handle <= PVR_CLIENT_MEMORIES + 1' 'one handle too many'
mistake pvr_client 'PVR_HEAP_LISTS, PVR_HEAP_RECORDS,' 'PVR_HEAP_RECORDS, PVR_HEAP_LISTS,' 'lists where records belong'
mistake pvr_client '		pvr_client_goes(c, *handle);' '		m->state = PVR_MEMORY_HELD;' 'half a memory left there'
mistake pvr_client ' || place > c->line[q].sent) {
			return false;' ') {
			return false;' 'a wait for a job that is not there'
mistake pvr_client '		if (q >= PVR_USER_QUEUES || place == 0 ||' '		if (place == 0 ||' 'a wait for a queue that is none'
mistake pvr_client '		if (place > c->line[q].over) {' '		if (place + 1 > c->line[q].over) {' 'a wait for what is over'
mistake pvr_client '&c->draw.fragment, &c->compute.queue };' '&c->draw.geometry, &c->compute.queue };' 'a picture done when its triangles are sorted'
mistake pvr_client '	*c->ids += n;
' '' 'one number for all contexts'
mistake pvr_client 'pvr_client_ids(c, 2))' 'pvr_client_ids(c, 1))' 'a number for two contexts'
mistake pvr_client '!(c->vm.mmu.guarded != 0 || c->trusted) || ' '' 'a program'\''s pictures with the lists open to it'
mistake pvr_client '!pvr_client_waits(c, &job->vertices, vertices, &sorts.n) || !pvr_client_waits(c, &job->pixels, pixels, &colours.n)' '!pvr_client_waits(c, &job->pixels, vertices, &sorts.n) || !pvr_client_waits(c, &job->vertices, pixels, &colours.n)' 'the halves'\'' waits the other way round'
mistake pvr_client '	if (!pvr_vm_settled(&c->vm)) {
		return PVR_CLIENT_LATER;
	}
	return pvr_client_answer(pvr_draw' '	return pvr_client_answer(pvr_draw' 'a picture before its memory is there'
mistake pvr_client '	if (!pvr_vm_settled(&c->vm)) {
		return PVR_CLIENT_LATER;
	}
	flags = ' '	flags = ' 'a grid before its memory is there'
mistake pvr_client '!pvr_scratch_valid(job->grid.scratch) ||' '' 'scratch for compute that is none'
mistake pvr_client '	    (job->grid.flags & ~PVR_USER_GRID_FLAGS) != 0 || ' '	    ' 'what a grid cannot say'
mistake pvr_client '(job->grid.flags & PVR_USER_GRID_ATOMICS) != 0 ? PVR71_CJ_ATOMICS : 0' 'false ? PVR71_CJ_ATOMICS : 0' 'atomics of a grid not told'
mistake pvr_client '(job->grid.flags & PVR_USER_GRID_WAITS) != 0 ? PVR71_CJ_GROUP_WAITS : 0' 'false ? PVR71_CJ_GROUP_WAITS : 0' 'large groups that wait not told'
mistake pvr_take '	to->atomics = (from->flags & PVR_USER_PASS_ATOMICS) != 0;' '' 'atomics of a picture not told'
mistake pvr_client '!pvr_take_in(job->grid.list, PVR_HEAP_GENERAL_BASE, PVR_HEAP_GENERAL_SIZE, 32) || ' '' 'a grid'\''s list anywhere'
mistake pvr_client 'c->hangs >= PVR_CLIENT_HANGS' 'false' 'hangs without an end'
mistake pvr_client 'job->size != sizeof(*job) || ' '' 'a job of another size'
mistake pvr_client 'place > c->line[q].over ? PVR_USER_NOT_YET : ' '' 'done before it is'
mistake pvr_client 'pvr_line_failed(&c->line[q], place) ? PVR_USER_FAILED : PVR_USER_DONE' 'PVR_USER_DONE' 'no word of what failed'
mistake pvr_client '		draw = pvr_draw_tidy(&c->draw, s);
' '' 'places given up and never gone'
mistake pvr_client 'c->draw.geometry.dead || c->draw.fragment.dead || c->ending' 'c->ending' 'a queue that hung for ever'
mistake pvr_client 'c->draw.geometry.dead || c->draw.fragment.dead || c->ending' 'c->draw.geometry.dead || c->draw.fragment.dead' 'the queues of a program that went'
mistake pvr_client '		if (c->compute.queue.dead || c->ending) {' '		if (c->ending) {' 'compute that hung for ever'
mistake pvr_client 'id == c->draw.geometry.id || id == c->draw.fragment.id' 'id == c->draw.fragment.id' 'a hang while the triangles are sorted'
mistake pvr_client '		pvr_line_fail(&c->line[PVR_USER_PICTURES]);
' '' 'pictures that hung never over'
mistake pvr_client '		pvr_line_done(&c->line[PVR_USER_COMPUTE], c->compute.over);
		pvr_line_fail' '		pvr_line_done(&c->line[PVR_USER_COMPUTE], c->compute.queue.done);
		pvr_line_fail' 'a grid done whose memory was not written back'
mistake pvr_client 'pvr_client_draws(c, culprit) || pvr_client_computes(c, culprit);' 'culprit != 0;' 'blamed for what others did'
mistake pvr_client 'pvr_client_draws(c, culprit) || pvr_client_computes(c, culprit);' 'pvr_client_draws(c, culprit);' 'grids that hang not counted'
mistake pvr_client '	pvr_draw_leave(&c->draw, false);
	if (c->compute' '	pvr_draw_leave(&c->draw, true);
	if (c->compute' 'a new firmware asked about old pictures'
mistake pvr_client '		pvr_compute_leave(&c->compute, false);
	}
	c->stuck' '		pvr_compute_leave(&c->compute, true);
	}
	c->stuck' '... about old grids'
mistake pvr_client '	if (c->ending || c->hangs >= PVR_CLIENT_HANGS) {' '	if (c->hangs >= PVR_CLIENT_HANGS) {' 'work for a program that went'
mistake pvr_client '	if (c->ending) {
		return PVR_CLIENT_ENDED;' '	if (0) {
		return PVR_CLIENT_ENDED;' 'memory for a program that went'
mistake pvr_client '	c->ending = true;
' '' 'an end that is none'
mistake pvr_shown ' || s->n == PVR_SHOWN_MOST) {' ' || s->n == PVR_SHOWN_MOST + 1) {' 'one surface too many'
mistake pvr_shown 'his >= PVR_SHOWN_EACH || ' 'his > PVR_SHOWN_MOST || ' 'one program with every place'
mistake pvr_shown 'his += s->one[i].who == who;' 'his++;' 'the others'\'' places counted as his'
mistake pvr_shown 's->one[i].who != who || ' '' 'the surfaces of others over too'
mistake pvr_shown 'over == NULL || ' '' 'a program that ended asked for its jobs'
mistake pvr_shown '	s->n = kept;' '' 'surfaces never over'
mistake pvr_shown 'kept != s->n;' 'false;' 'nobody told that one is over'
mistake pvr_shown '			s->one[kept++] = s->one[i];' '			kept++;' 'the wrong ones kept'
mistake pvr_shown 's->one[i].surface == surface' 's->one[i].surface == surface && i == 0' 'only the first looked at'
mistake pvr_shown ' && s->one[i].who != who' '' 'a program held up by its own jobs'
mistake pvr_shown 'n += s->one[i].who != who' 'n++' 'its own counted among those of others'
wait
if [ "$(wc -l < "$tmp/caught")" -ne "$n" ]; then
	echo "pvr-user-test: not every one of the $n mistakes was caught" >&2
	exit 1
fi
echo "pvr-user-test: $n mistakes, all caught"
