#!/bin/sh
# SPDX-License-Identifier: MIT-0
# How a PowerVR core finds memory (drivers/gpu/pvr/mmu: hakios.pvr_pool.h, hakios.pvr_mmu.h, hakios.pvr_heap.h,
# hakios.pvr_vm.h) on this machine: tools/pvr_mmu_test.c built against the headers under the address and
# undefined-behaviour sanitizers, with the GPU's own walk written separately and looking after every single store, and
# tools/pvr_fw_model.h for the firmware that is told to forget.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/pvr-mmu-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter -fsanitize=address,undefined \
		-fno-sanitize-recover=all -I "$1" -I tools tools/pvr_mmu_test.c -o "$2"
}
mkdir "$tmp/src" && cp drivers/gpu/pvr/hakios.pvr_*.h drivers/gpu/pvr/*/hakios.pvr_*.h "$tmp/src/"
build "$tmp/src" "$tmp/pvr_mmu_test"
"$tmp/pvr_mmu_test"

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
    sys.exit("pvr-mmu-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 20 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "pvr-mmu-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "pvr-mmu-test: caught: $4"
}
mistake pvr_pool '		run = pvr_pool_is_used(p, page) ? 0 : run + 1;' '		run = pvr_pool_is_used(p, page) ? run : run + 1;' 'pages given out twice across a hole'
mistake pvr_pool '	for (uint32_t page = p->first; page < p->end; page++) {' '	for (uint32_t page = p->first; page <= p->end; page++) {' 'the firmware'\''s fixed blocks given out'
mistake pvr_pool '			pvr_share_zero(p->io, start * PVR_POOL_PAGE, pages * PVR_POOL_PAGE);' '			pvr_share_zero(p->io, start * PVR_POOL_PAGE, PVR_POOL_PAGE);' 'only the first page zeroed'
mistake pvr_pool '		if (!pvr_pool_is_used(p, i)) {' '		if (0) {' 'pages given back twice'
mistake pvr_mmu '#define PVR_MMU_WRITE_BACK      0x3c00000000000000ull' '#define PVR_MMU_WRITE_BACK      0x1c00000000000000ull' 'another cache rule in the entries'
mistake pvr_mmu '#define PVR_MMU_PC_SHIFT        30u' '#define PVR_MMU_PC_SHIFT        29u' 'the catalogue read a bit too low'
mistake pvr_mmu '		return size < 5 ? 12u + 2u * size : size == 5 ? 21u : 0;' '		return 12u + 2u * size;' 'sizes there are none of'
mistake pvr_mmu '(va >> PVR_MMU_PD_SHIFT) > last) {' '(va >> PVR_MMU_PD_SHIFT) >= last) {' 'a range'\''s last 2 MiB left out'
mistake pvr_mmu '		if ((start > base && start - base < size && pvr_mmu_shift_at(ranges, start) != shift) ||
		    (after' '		if ((after' 'a page size that changes inside a heap where a range starts'
mistake pvr_mmu ' ||
		    (after > base && after - base < size && pvr_mmu_shift_at(ranges, after) != shift)) {' ') {' '... where one ends'
mistake pvr_mmu '	io->wr32(io->ctx, off + 4, (uint32_t)(entry >> 32));
	m->flush(io->ctx);
	io->wr32(io->ctx, off, (uint32_t)entry);' '	io->wr32(io->ctx, off, (uint32_t)entry);
	m->flush(io->ctx);
	io->wr32(io->ctx, off + 4, (uint32_t)(entry >> 32));' 'an entry valid before its upper half is there'
mistake pvr_mmu '	io->wr32(io->ctx, off + 4, (uint32_t)(entry >> 32));
	m->flush(io->ctx);' '	io->wr32(io->ctx, off + 4, (uint32_t)(entry >> 32));' 'no barrier between an entry'\''s halves'
mistake pvr_mmu '	io->wr32(io->ctx, off, 0);
	m->flush(io->ctx);
	io->wr32(io->ctx, off + 4, 0);' '	io->wr32(io->ctx, off + 4, 0);
	m->flush(io->ctx);
	io->wr32(io->ctx, off, 0);' 'an entry whose upper half goes first'
mistake pvr_mmu '	if ((off = pvr_mmu_child(m, (uint64_t)(pc >> 4) << 12)) == 0) {
		return PVR_MMU_BROKEN;' '	if ((off = pvr_mmu_child(m, (uint64_t)(pc >> 4) << 12)) == 0) {
		return PVR_MMU_OK;' 'an entry this did not write taken for an empty one'
mistake pvr_mmu '	return pt + (uint32_t)((va >> shift) & ((1u << (PVR_MMU_PD_SHIFT - shift)) - 1)) * 8u;' '	return pt + (uint32_t)((va >> 12) & 511u) * 8u;' '16 KiB pages looked up as if they were 4'
mistake pvr_mmu '(use == PVR_MMU_READS ? PVR_MMU_READ_ONLY : 0)' '(use == PVR_MMU_READS ? 0 : PVR_MMU_READ_ONLY)' 'read only the wrong way round'
mistake pvr_mmu '	if ((shift != 12 && shift != 14) || ((va | pa) & ((1ull << shift) - 1)) != 0 || pa == 0 ||' '	if ((shift != 12 && shift != 14) || ((va | pa) & ((1ull << shift) - 1)) != 0 ||' 'memory at address 0 mapped'
mistake pvr_mmu '			return PVR_MMU_TAKEN;' '			return PVR_MMU_OK;' 'something mapped over called done'
mistake pvr_mmu '		pvr_mmu_set(m, at, entry);
		m->flush(ctx);
		return' '		pvr_mmu_set(m, at, entry);
		return' 'a page mapped and not written out'
mistake pvr_mmu '			(void)pvr_pool_give(m->pool, pd, 1);    /* nothing ever led to it */' '			;' 'a directory lost when there is no room for a table'
mistake pvr_mmu '	pvr_mmu_set(m, pvr_mmu_pt_at(pt, va, shift), entry);
	m->flush(ctx);
	pvr_mmu_set(m, pvr_mmu_pd_at(pd, va), (m->reserved_pa + pt) | PVR_MMU_VALID);
	m->flush(ctx);
' '	pvr_mmu_set(m, pvr_mmu_pt_at(pt, va, shift), entry);
	m->flush(ctx);
	pvr_mmu_set(m, pvr_mmu_pd_at(pd, va), (m->reserved_pa + pt) | PVR_MMU_VALID);
' 'a catalogue entry before what it leads to is out'
mistake pvr_mmu '(uint32_t)((m->reserved_pa + pd) >> 12) << 4 |' '(uint32_t)((m->reserved_pa + pd) >> 12) << 5 |' 'a directory'\''s address a bit off'
mistake pvr_mmu '	for (uint64_t off = 0; off < len; off += 1ull << shift) {
		if (pvr_mmu_find' '	for (uint64_t off = 1ull << shift; off < len; off += 1ull << shift) {
		if (pvr_mmu_find' 'the first page left mapped'
mistake pvr_mmu '	m->flush(m->pool->io->ctx);
	return n;' '	return n;' 'pages unmapped and not written out'
mistake pvr_mmu '			(void)pvr_mmu_unmap(m, va, off, shift);
			return why;' '			return why;' 'half a buffer left mapped'
mistake pvr_mmu 'len > (1ull << PVR_MMU_VA_BITS) - va ||' '0 ||' 'addresses past the last one'
mistake pvr_mmu '	    pa >= PVR_MMU_PA_LIMIT || len > PVR_MMU_PA_LIMIT - pa) {' '	    pa >= PVR_MMU_PA_LIMIT) {' 'memory past the last address'
mistake pvr_mmu '				(void)pvr_pool_give(m->pool, pt, 1);' '				;' 'tables not given back at the end'
mistake pvr_mmu '(use == PVR_MMU_CORE ? PVR_MMU_CORE_ONLY : 0)' '0' 'the core'\''s lists open to shaders'
mistake pvr_mmu 'va - PVR_MMU_PAGES_BASE < PVR_MMU_PM_SIZE ? m->guarded : m->root;' '0 ? m->guarded : m->root;' '... found through the first catalogue'
mistake pvr_mmu 'if (m->guarded != 0 && va - PVR_MMU_KEEPS_BASE < PVR_MMU_PM_SIZE) {' 'if (0) {' 'what is kept of a picture missing in the second catalogue'
mistake pvr_mmu 'if (m->guarded != 0 && va - PVR_MMU_KEEPS_BASE < PVR_MMU_PM_SIZE) {' 'if (m->guarded != 0) {' 'everything in the second catalogue'
mistake pvr_mmu '		(void)pvr_pool_give(m->pool, m->guarded, 1);' '' 'the second catalogue lost'
mistake pvr_vm 'b->kind >= PVR_HEAP_KEEPS ? PVR_MMU_CORE :' 'b->kind >= PVR_HEAP_PAGES ? PVR_MMU_CORE :' 'a heap of the core'\''s own forgotten'
mistake pvr_vm 'pool->io, vm->memctx + PVR71_MC_ROOT_PAGES_PA, reserved_pa + vm->mmu.guarded' 'pool->io, vm->memctx + PVR71_MC_ROOT_PAGES_PA, reserved_pa + vm->mmu.root' 'the first catalogue told as the second'
mistake pvr_vm ' || vm->shift[kind] == 0) {' ') {' 'an address in a heap that is not there'
mistake pvr_pool 'if (run == 0 && (pa / PVR_POOL_PAGE + page) % every != 0) {' 'if (run == 0 && page % every != 0) {' 'a start aligned in the range and not in memory'
mistake pvr_heap '	uint64_t va = (h->base + align - 1) & ~(align - 1);' '	uint64_t va = h->base;' 'an address not aligned as asked'
mistake pvr_heap 'va = pvr_heap_gap(h, size + h->page, align, &link);' 'va = pvr_heap_gap(h, size, align, &link);' 'no room kept for the empty page behind a buffer'
mistake pvr_heap 'h->size - (va - h->base) >= need ? va : 0;' 'h->size - (va - h->base) + h->page >= need ? va : 0;' 'a buffer over the heap'\''s end'
mistake pvr_heap '	size = (size + h->page - 1) & ~(h->page - 1);' '' 'a size that is not whole pages'
mistake pvr_heap '	*link = r;' '	h->first = r;' 'a list that forgets what came before'
mistake pvr_mmu '	if (m->tables >= pvr_pool_left(m->pool)) {
		return PVR_MMU_FULL;
	}
' '' 'one address space with every page for tables'
mistake pvr_mmu '	m->tables += (pc & PVR_MMU_VALID) != 0 ? 1 : 2;' '	m->tables += 1;' 'directories not counted'
mistake pvr_mmu '	m->root = m->guarded = m->tables = 0;' '	m->root = m->guarded = 0;' 'tables that are gone still counted'
mistake pvr_pool 'return p->end - p->first - p->taken;' 'return p->end - p->first;' 'every page left for ever'
mistake pvr_vm '	if (f->drop && (slot' '	if (0 && (slot' 'the cache not emptied before memory goes back'
mistake pvr_vm '		f->drop = false;
	}' '	}' 'the cache emptied again and again'
mistake pvr_vm '	return f->drop || (int32_t)(holds_after' '	return (int32_t)(holds_after' 'nobody asked to empty the cache'
mistake pvr_vm '	return f->drop || (int32_t)(holds_after - f->sent) > 0;' '	return f->drop;' 'nobody asked to forget'
mistake pvr_vm '	f->drop = false;
	f->io->wr32' '	f->io->wr32' 'the cache emptied that lost its power'
mistake pvr_vm '	vm->forget->drop |= idle;' '	vm->forget->drop = idle;' 'one buffer still in use, and the others stay in the cache'
mistake pvr_vm '	b->gone_after = vm->forget->sent + 1;           /* work' '	b->gone_after = vm->forget->sent;           /* work' 'the cache not waited for'
mistake pvr_vm '	vm->forget->drop = true;
	return true;' '	return true;' 'the cache forgotten when the last job is over'
mistake pvr_vm '	if (b->state != PVR_BUFFER_LEAVING || pvr_forget_done(vm->forget, b->gone_after) != 1) {
		return false;
	}
	b->gone' '	if (b->state != PVR_BUFFER_LEAVING) {
		return false;
	}
	b->gone' 'the cache emptied while the page tables may be remembered'
mistake pvr_vm 'PVR71_VA_UNCACHED | f->word, f->sent + 1 };' 'PVR71_VA_UNCACHED | f->word, f->sent };' 'a forget command with the last one'\''s number'
mistake pvr_vm '	if (slot >= 0) {
		f->sent++;
		f->drop = false;
	}' '	f->sent++;' 'a command that did not go out counted'
mistake pvr_vm '	if ((int32_t)(f->sent - done) < 0) {
		return -1;
	}' '' 'a number never sent believed'
mistake pvr_vm '	return (int32_t)(done - n) >= 0;' '	return done >= n;' 'numbers that go round'
mistake pvr_vm '	f->sent++;                      /* also for what was changed since the last command */' '' 'a change before a power cut never holding'
mistake pvr_vm '		if (vm->shift[i] != 12 && vm->shift[i] != 14) {' '		if (vm->shift[i] == 0) {' 'a heap of pages this cannot build'
mistake pvr_vm 'reserved_pa + vm->mmu.root);' 'PVR71_RAW_HEAP_VA + vm->mmu.root);' 'the catalogue told by the GPU'\''s address for it'
mistake pvr_vm '	pool->io->wr32(pool->io->ctx, vm->memctx + PVR71_MC_REGISTER_SET, PVR71_MC_NO_SET);
' '' 'no word that the firmware picks the registers'
mistake pvr_vm '		pvr_mmu_destroy(&vm->mmu);
		return PVR_MMU_FULL;' '		return PVR_MMU_FULL;' 'tables lost when there is no room for the block'
mistake pvr_vm '	vm->holds_after = vm->forget->sent + 1;
	return' '	return' 'work allowed before a new page is known'
mistake pvr_vm '	b->gone_after = vm->holds_after = vm->forget->sent + 1;' '	b->gone_after = vm->holds_after = vm->forget->sent;' 'memory given back on an answer to an earlier question'
mistake pvr_vm '	if (b->state != PVR_BUFFER_LEAVING || pvr_forget_done(vm->forget, b->gone_after) != 1) {
		return false;
	}
	(void)pvr_heap_give' '	if (b->state != PVR_BUFFER_LEAVING) {
		return false;
	}
	(void)pvr_heap_give' 'memory given back at once'
mistake pvr_vm '	if (b->state != PVR_BUFFER_MAPPED || off > b->range.size || len > b->range.size - off) {' '	if (b->state != PVR_BUFFER_MAPPED) {' 'pages mapped past a buffer'\''s end'
mistake pvr_vm '	if (!pvr_vm_settled(vm)) {
		return false;
	}
	(void)pvr_pool_give' '	(void)pvr_pool_give' 'an address space gone while the GPU remembers it'
echo "pvr-mmu-test: $n mistakes, all caught"
