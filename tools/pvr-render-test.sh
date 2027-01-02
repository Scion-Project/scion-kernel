#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Pictures for a PowerVR core, the places for their triangles and the lists of free pages (drivers/gpu/pvr/render) on
# this machine: tools/pvr_render_test.c built against the headers under the address and undefined-behaviour sanitizers
# and run against tools/pvr_fw_model.h's firmware and tools/pvr_draw_model.h's sorting unit.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/pvr-render-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter -fsanitize=address,undefined \
		-fno-sanitize-recover=all -I "$1" -I tools tools/pvr_render_test.c -o "$2"
}
mkdir "$tmp/src" && cp drivers/gpu/pvr/hakios.pvr_*.h drivers/gpu/pvr/*/hakios.pvr_*.h "$tmp/src/"
build "$tmp/src" "$tmp/pvr_render_test"
"$tmp/pvr_render_test"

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
    sys.exit("pvr-render-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$m" "$m/test" || return 1
	if timeout 60 "$m/test" >/dev/null 2>&1; then
		echo "pvr-render-test: NOT CAUGHT: $5" >&2
		return 1
	fi
	echo "pvr-render-test: caught: $5"
	echo "$5" >> "$tmp/caught"
	rm -rf "$m"
}
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>; four at a time
	n=$((n + 1))
	one_mistake "$n" "$@" &
	if [ $((n % 4)) -eq 0 ]; then wait; fi
}
N='pvr_fwif_71_render'
mistake $N '#define PVR71_TG_LISTS          0x58u' '#define PVR71_TG_LISTS          0x60u' 'the lists where a reset'\''s copy goes'
mistake $N '#define PVR71_CMD_LIST_GROWN    0x2abc006cu' '#define PVR71_CMD_LIST_GROWN    0x2abc006bu' 'an answer nobody asked for'
mistake $N '#define PVR71_FS_TOP            0x8u' '#define PVR71_FS_TOP            0xcu' 'the last entry in the word behind'
mistake $N '#define PVR71_TG_DISCARD        0x800u' '#define PVR71_TG_DISCARD        0x400u' 'a broken picture drawn'
F=pvr_freelist
mistake $F '(l->size.most - behind - p->pages) * 4u;' '(behind) * 4u;' 'a table filled from its start'
mistake $F '(uint32_t)(l->io->address(l->io->ctx, p, i) >> 12));' '(uint32_t)(l->io->address(l->io->ctx, p, 0) >> 12) + i);' 'pages taken to lie one behind the other'
mistake $F '	pvr_freelist_enter(l, p, l->given);
' '' 'new pages that are in no table'
mistake $F 'pages > l->size.most - l->given ||' '0 ||' 'more entries than the table has'
mistake $F 'table + (l->size.most - l->given + l->ready) * 4u);' 'table + (l->size.most - l->given) * 4u);' 'the pages kept back in use at once'
mistake $F 'PVR71_FS_TOP, l->given - l->ready - 1);' 'PVR71_FS_TOP, l->given - l->ready);' 'one entry more than there is'
mistake $F 'PVR71_FL_CURRENT, l->given - l->ready);' 'PVR71_FL_CURRENT, l->given);' 'the firmware told of the pages kept back as in use'
mistake $F 'return (part < l->size.grow ? part : l->size.grow) & ~7u;' 'return part < l->size.grow ? part : l->size.grow;' 'a start that is no multiple of 32 bytes'
mistake $F '((s->most | s->first | s->grow) & 31u) == 0 &&' '' 'a size that is not counted in 32'
mistake $F '(s->grow == 0 || (s->most - s->first) / s->grow < PVR_FREELIST_BLOCKS)' '1' 'a list that grows more often than it can remember'
mistake $F '	if (!pvr_vm_gone(l->vm, &l->buffer)) {
		return false;
	}
' '	(void)pvr_vm_gone(l->vm, &l->buffer);
' 'pages given back while the core finds their table'
mistake $F '		l->io->give(l->io->ctx, &l->back[i]);' '		if (i == 0) l->io->give(l->io->ctx, &l->back[i]);' 'the pages of a list that grew lost'
mistake $F '	l->ready = came != 0 ? pvr_freelist_ready(l) : 0;' '	l->ready = pvr_freelist_ready(l);' 'pages kept back that are in use'
mistake $F '	answer[2] = l->given;' '	answer[2] = l->given - l->ready;' 'the answer without the pages kept back'
mistake $F '	answer[1] = came;' '	answer[1] = l->size.grow;' 'an answer that promises pages there are not'
mistake $F '		behind += l->back[i].pages;
' '' 'a table written again with every block at the end'
mistake $F '	pvr_freelist_start(l);
	for (' '	for (' 'the states left as the reset left them'
mistake $F ' & ~PVR71_TG_HAS_TRIANGLES) |' ') |' 'triangles that are lost still said to be there'
mistake $F 'i < 2 && l->targets' 'i < 1 && l->targets' 'only one half said to be broken'
L=pvr_lists
mistake $L '	return ++a->last_id;' '	return 1;' 'two lists with one number'
mistake $L '			*at = l->next;
' '' 'a list found after it is gone'
mistake $L '((uint64_t)high << 32 | low)' 'low' 'half of a number compared'
mistake $L '		if (l == NULL) {
			return PVR_LISTS_LOST;
		}
' '		if (l == NULL) {
			return PVR_LISTS_ANSWERED;
		}
' 'a firmware left waiting'
mistake $L '		if (n > PVR71_LISTS_AT_ONCE) {' '		if (n > PVR71_LISTS_AT_ONCE + 1) {' 'more numbers than a message has'
mistake $L '| (l == NULL ? PVR71_LIST_FAILED : 0);' ';' 'a list nobody has said to be mended'
mistake $L '		answer[0] = n;
' '' 'an answer about no list'
G=pvr_let_go
mistake $G '		if (answer == 0) {
			return PVR_LET_GO_LATER;
		}
' '' 'no answer taken for an error'
mistake $G '		if (answer != (PVR71_RTN_EXECUTED | PVR71_RTN_BUSY)) {' '		if (1) {' 'busy taken for an error'
mistake $G 'return answer == PVR71_RTN_EXECUTED ?' 'return (answer & PVR71_RTN_EXECUTED) ?' 'an error taken for a yes'
P=pvr_tiles
mistake $P '	while (side < most) {' '	while (side * 2 < most) {' 'half as large as the picture'
mistake $P '((side * side) << samples_log2) * 8u' '(side * side) * 8u' 'regions for one sample'
mistake $P 't->side >= side && t->samples_log2 >= samples_log2;' 't->side >= side;' 'a place for fewer samples taken'
mistake pvr_pages 'first + (uint32_t)(off / PVR_POOL_PAGE)' 'first' 'the same memory behind every address'
mistake $P 't->keeps_at.range.va + half * PVR_TILES_USED_BYTES' 't->keeps_at.range.va' 'one list of used pages for both halves'
mistake $P 'state = PVR_TILES_STATES + half * PVR71_TS_BYTES;' 'state = PVR_TILES_STATES;' 'one state for both halves'
mistake $P '	pvr_lists_add(lists, &t->own);
' '' 'a list the firmware may ask about not known'
mistake $P '	t->own.targets = t->block;
' '' 'a list whose pictures are not known'
mistake $P '		.sorted = { word, n + 1 },' '		.sorted = { word, n + 2 },' 'the first half said to be the second'
mistake $P '.regions = t->memory_at.range.va + half * pvr_tiles_regions(t->side, t->samples_log2),' '.regions = t->memory_at.range.va,' 'one set of regions for both halves'
mistake $P '	t->next ^= 1;
' '' 'every picture in the same half'
mistake $P '	t->times[t->next]++;
' '' 'a word waited for that never comes'
mistake $P '(!known || t->used == 0)' '(1)' 'a place given up without asking'
mistake $P '(!known || t->used == 0)' '(t->used == 0)' 'a firmware asked that does not know'
mistake $P 'last ? PVR71_CLEAN_TARGET_LAST : PVR71_CLEAN_TARGET' 'PVR71_CLEAN_TARGET' 'the small list never let go of'
mistake $P 't->block + last * PVR71_SZ_TARGET, t' 't->block, t' 'the first half asked for twice'
mistake $P '!pvr_vm_gone(t->vm, &t->keeps_at) || !pvr_vm_gone(t->vm, &t->memory_at) ||' '' 'memory given back that the GPU may still know'
mistake $P '		(void)pvr_pool_give(pool, t->keeps, PVR_TILES_KEEPS_PAGES);' '		;' 'the core'\''s part lost'
D=pvr_draw
mistake pvr_queue 'cx + PVR71_CX_DEADLINE, PVR_QUEUE_DEADLINE_MS);' 'cx + PVR71_CX_DEADLINE, 0);' 'a deadline of nothing'
mistake $D 'i * PVR_PAGES_TOGETHER, i == PVR_DRAW_ZEROS);' 'i * PVR_PAGES_TOGETHER, false);' 'zeros a shader can write to'
mistake $D 'range.va + PVR_DRAW_PIXEL_STATE);' 'range.va);' 'two states in one place'
mistake $D 'if (rests && (idle == NULL || t->side < idle->side)) {' 'if (rests) {' 'not the smallest that will do'
mistake $D '(int32_t)(t->used - busy->used) < 0' '(int32_t)(t->used - busy->used) > 0' 'the one that waits longest'
mistake $D '		} else if (t->phase == PVR_TILES_OPEN && rests) {' '		} else if (t->phase == PVR_TILES_OPEN) {' 'a place given up that has a picture'
mistake $D '			pvr_tiles_leave(none, false);
' '' 'what there was memory for lost'
mistake $D '	pvr_pass_fragment_spill(d->spills, p);
' '' 'nothing to draw with when the lists are full'
mistake $D 'PVR71_VA_UNCACHED | turn->target;' 'PVR71_VA_UNCACHED | (turn->target & ~0x100u);' 'the first half in every command'
mistake $D '	d->sorts[PVR71_PJ_LET_GO + 1] = turn->free.value;
' '' 'the wrong moment at which a half is free'
mistake $D '.partial = turn.sorted, ' '.before = turn.sorted, ' 'a partial picture that waits for the whole'
mistake $D 'p->spill.images > p->end.images ? d->spills : NULL' 'd->spills' 'a command for full lists nobody needs'
mistake $D '.before = turn.free, ' '' 'a half used while the last picture has it'
mistake $D '!pvr_tiles_fit(place, pvr_tiles_side(p->width, p->height), p->samples_log2)' '0' 'a picture larger than its place'
mistake $D '	pvr_tiles_taken(place, *number);
' '' 'a place that is never used'
mistake $D '	(void)pvr_queue_kill(&d->geometry);
' '' 'one of two contexts killed'
mistake $D '(!known || d->fragment.sent == 0) {' '(1) {' 'the contexts'\'' memory given back under the firmware'
mistake $D '	gone = pvr_draw_tidy(d, s) == PVR_LET_GO_DONE && pvr_freelist_left(&d->everyone);' '	gone = pvr_freelist_left(&d->everyone);' 'the places forgotten at the end'
mistake $D '		d->io->give(d->io->ctx, &d->memory);' '		;' 'the contexts'\'' memory lost'
mistake $D 'PVR71_CLEAN_LIST, d->everyone.block' 'PVR71_CLEAN_CONTEXT, d->everyone.block' 'a list called a context'
wait
if [ "$(wc -l < "$tmp/caught")" -ne "$n" ]; then
	echo "pvr-render-test: not every one of the $n mistakes was caught" >&2
	exit 1
fi
echo "pvr-render-test: $n mistakes, all caught"
