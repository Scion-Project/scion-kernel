/* SPDX-License-Identifier: MIT-0 */
/*
 * A small model of the part of a PowerVR 71.x core that keeps triangles, for the tests: behind tools/pvr_fw_model.h's
 * firmware it takes pages from the lists of free ones as a picture needs them, asks for more, colours what there is
 * when there are no more, and gives the pages back. It draws nothing. It is written from the layout's description and
 * shares no line with the headers under test; what the hardware or the firmware would trip over counts in `draw.wrong`.
 */
#ifndef PVR_DRAW_MODEL_H
#define PVR_DRAW_MODEL_H

#include "pvr_fw_model.h"

#define DRAW_TAKEN      40000

static struct {
	unsigned wrong, sorted, coloured, spilled, grown, answers, discarded;
	const struct pvr_share *share;
	bool (*is_page)(uint64_t pa);           /* memory the kernel gave for this */
	uint32_t want;                          /* pages the next picture's triangles need */
	uint32_t need;                          /* ... and the one that is being sorted still does */
	uint32_t asked, asks;                   /* the list a request is out for, and the context that needs it */
	bool refused;                           /* its answer was that there are no more */
	uint32_t taken[DRAW_TAKEN];             /* page numbers in use, and whose */
	uint32_t of[DRAW_TAKEN], n_taken;
	uint32_t shift;
	uint32_t last_free, last_id;            /* the last geometry job's word, and its context's number */
	uint32_t orders[4096], n_orders;        /* 1: sorted, 2: coloured, 3: part of it coloured; << 28 | the job's number */
} draw;

#define DRAW_WRONG(x) do { if (x) { draw.wrong++; if (draw.wrong < 10) printf("pvr_draw_model: line %d: %s\n", __LINE__, #x); } } while (0)

/* a GPU address to one in memory, by the catalogue the core's sorting unit uses or the one for everybody. 0: none */
static uint64_t
draw_walk(uint32_t cx, uint64_t va, bool unit, uint64_t *entry)
{
	const uint32_t mc = fw_at(m(cx + 0x68), 0x40);
	const uint64_t root = m64(mc + (unit && m64(mc + 0x38) != 0 ? 0x38 : 0)) - fw.reserved_pa;
	uint64_t e;

	if (va >> 40) return 0;
	e = m((uint32_t)root + (uint32_t)(va >> 30 & 1023) * 4);
	if (!(e & 1)) return 0;
	e = m64((uint32_t)(((e & 0xfffffff0) << 8) - fw.reserved_pa) + (uint32_t)(va >> 21 & 511) * 8);
	if (!(e & 1)) return 0;
	e = m64((uint32_t)((e & 0xffffffffe0) - fw.reserved_pa) + (uint32_t)((va & 0x1fffff) >> draw.shift) * 8);
	if (!(e & 1)) return 0;
	if (entry != NULL) *entry = e;
	return (e & 0xfffffff000 & ~((1ull << draw.shift) - 1)) + (va & ((1u << draw.shift) - 1));
}

/* memory that only the sorting unit may write: marked so, and with two catalogues not to be found by the first where it
 * is not needed. Its offset in the reserved range */
static uint32_t
draw_unit(uint32_t cx, uint64_t va)
{
	uint64_t entry = 0;
	const uint64_t pa = draw_walk(cx, va, true, &entry);

	DRAW_WRONG(pa < fw.reserved_pa || pa >= fw.reserved_pa + PVR71_RAW_SIZE || !(entry >> 62 & 1));
	DRAW_WRONG(va >= 0xfa40000000 && m64(fw_at(m(cx + 0x68), 0x40) + 0x38) != 0 && draw_walk(cx, va, false, NULL) != 0);
	return pa < fw.reserved_pa || pa >= fw.reserved_pa + PVR71_RAW_SIZE ? PVR71_MAIN_HEAP : (uint32_t)(pa - fw.reserved_pa);
}

/* an entry of a list's table by its place in the table */
static uint32_t
draw_entry(uint32_t cx, uint32_t list, uint32_t place)
{
	return draw_unit(cx, m64(list) + 4ull * place);
}

/* the list as the core finds it: its two states agree, and every page it can have is there once */
static void
draw_check_list(uint32_t cx, uint32_t list, bool all)
{
	const uint32_t most = m(list + 0x18), have = m(list + 0x20), ready = m(list + 0x34), state = draw_unit(cx, m64(list + 8));
	uint32_t held = 0;

	for (uint32_t i = 0; i < draw.n_taken; i++) held += draw.of[i] == list;
	DRAW_WRONG(have == 0 || have + ready > most || m64(list + 0x10) != 0 || (m64(list + 0x28) >> 63) || m64(list + 0x28) == 0);
	DRAW_WRONG(m64(list) % 128 || m64(list + 8) % 128);
	DRAW_WRONG(m64(state) != m64(list) + (uint64_t)(most - have) * 4 || (m64(state) & 31));
	DRAW_WRONG(m(state + 8) != have - 1 - held || m(state + 12) || m(state + 16));
	if (!all || held != 0) return;
	for (uint32_t i = most - have - ready; i < most; i += 1 + i % 7) {
		const uint32_t page = m(draw_entry(cx, list, i));
		DRAW_WRONG(!draw.is_page((uint64_t)page << 12));
		for (uint32_t k = i + 1; k < most && k < i + 6; k++) DRAW_WRONG(m(draw_entry(cx, list, k)) == page && page != 0);
	}
}

/* pages taken from the end of what is in use, as many as there are */
static uint32_t
draw_take(uint32_t cx, uint32_t list, uint32_t pages)
{
	const uint32_t state = draw_unit(cx, m64(list + 8));
	uint32_t n = 0;

	for (; n < pages && m(state + 8) != 0xffffffffu; n++) {
		const uint32_t at = draw_unit(cx, m64(state) + 4ull * m(state + 8)), page = m(at);
		DRAW_WRONG(!draw.is_page((uint64_t)page << 12) || draw.n_taken == DRAW_TAKEN);
		for (uint32_t i = 0; i < draw.n_taken && i < 3000; i++) DRAW_WRONG(draw.taken[i] == page);
		if (draw.n_taken == DRAW_TAKEN) return n;
		draw.of[draw.n_taken] = list;
		draw.taken[draw.n_taken++] = page;
		mem[at / 4] = 0;                        /* so that one read again later shows */
		mem[(state + 8) / 4]--;
	}
	return n;
}

/* all pages of a picture back into the two lists it had them from */
static void
draw_give(uint32_t cx, uint32_t target)
{
	uint32_t kept = 0;

	for (uint32_t i = 0; i < draw.n_taken; i++) {
		const uint32_t list = draw.of[i];
		if (list == fw_at(m(target + 0x58), 0x48) || list == fw_at(m(target + 0x5c), 0x48)) {
			const uint32_t state = draw_unit(cx, m64(list + 8));
			mem[(state + 8) / 4]++;
			mem[draw_unit(cx, m64(state) + 4ull * m(state + 8)) / 4] = draw.taken[i];
		} else {
			draw.of[kept] = list;
			draw.taken[kept++] = draw.taken[i];
		}
	}
	draw.n_taken = kept;
}

/* the pages kept back of a list put to use, and the kernel asked for more */
static void
draw_ask(uint32_t cx, uint32_t list)
{
	const uint32_t state = draw_unit(cx, m64(list + 8)), ready = m(list + 0x34);
	const uint32_t say[4] = { 0x2abc0067, 0, m(list + 0x28), m(list + 0x2c) };

	pvr_share_w64(&(const struct pvr_share_io){ wr32, rd32, NULL }, state, m64(state) - 4ull * ready);
	fw.unflushed = 0;
	mem[(state + 8) / 4] += ready;
	mem[(list + 0x20) / 4] += ready;
	mem[(list + 0x34) / 4] = 0;
	mem[(list + 0x30) / 4] = 1;
	draw.asked = list;
	draw.asks = cx;
	draw.grown++;
	DRAW_WRONG(!fw_say(draw.share, say, 4));
}

/* the kernel's answers */
static bool
draw_answer(uint32_t cmd)
{
	const uint32_t list = draw.asked;

	draw.answers++;
	if (m(cmd) == 0x2abc006d) {
		return true;                            /* the test looks at it */
	}
	DRAW_WRONG(fw_at(m(cmd + 8), 0x48) != list || m(cmd + 12) > m(list + 0x1c));
	DRAW_WRONG(m(cmd + 16) != m(list + 0x20) + m(cmd + 12) || m(cmd + 20) > m(cmd + 12) || m(cmd + 20) % 8);
	if (list == 0) return false;
	draw.refused = m(cmd + 12) == 0;
	{
		const uint32_t cx = draw.asks, state = draw_unit(cx, m64(list + 8)), more = m(cmd + 12) - m(cmd + 20);
		uint64_t base = m64(state) - 4ull * more;
		mem[state / 4] = (uint32_t)base;
		mem[state / 4 + 1] = (uint32_t)(base >> 32);
		mem[(state + 8) / 4] += more;           /* what it had was used up: it starts from 0 */
		mem[(list + 0x20) / 4] += more;
		mem[(list + 0x34) / 4] = m(cmd + 20);
		mem[(list + 0x30) / 4] = 0;
		/* the new entries lie under what was used: the core finds them by the same counting down */
		for (uint32_t i = 0; i < more; i++) {
			const uint32_t to = draw_unit(cx, base + 4ull * i);
			DRAW_WRONG(!draw.is_page((uint64_t)m(to) << 12));
		}
	}
	draw.asked = 0;
	return true;
}

/* what both halves' commands say of the target */
static void
draw_check_target(uint32_t cx, uint32_t body, uint32_t target, uint32_t size, uint32_t want)
{
	DRAW_WRONG(size != want || m(body) == 0 || (target & 0xff) || m(target + 0x8c) != 1);
	DRAW_WRONG(draw_walk(cx, m64(target + 0x98), false, NULL) == 0 || (m64(target + 0x98) & 0xfff));
	const uint32_t state = draw_unit(cx, m64(target + 0x50)), other = target ^ 0x100;
	DRAW_WRONG((m64(target + 0x50) & 0x7f) || (m64(state + 8) & 0x1f) || m64(state + 24) != 0);
	(void)draw_unit(cx, m64(state + 8));
	(void)draw_unit(cx, m64(state + 8) + 0x1fff);
	DRAW_WRONG(m64(target + 0x50) == m64(other + 0x50) || m64(state + 8) == m64(draw_unit(cx, m64(other + 0x50)) + 8));
	for (int i = 0; i < 0x50; i += 4) DRAW_WRONG(m(target + i) != 0);
}

static uint32_t
draw_other(uint32_t cx)
{
	for (uint32_t i = 0; i < fw.n_contexts; i++) if (fw.context[i] == cx) return i;
	DRAW_WRONG(true);
	return 0;
}

/* the lists are full: what there is is coloured, by the command that waits for this in the other ring */
static void
draw_spill(uint32_t cx, uint32_t target)
{
	const uint32_t slot = draw_other(cx + 0x1e0), ctl = fw_at(m(cx + 0x1e0), 0x20), ring = fw_at(m(cx + 0x1e4), 0x8000), mask = m(ctl + 0xc);
	uint32_t r = m(ctl + 4);

	for (int i = 0; r != fw.end[slot] && i < 8; i++) {
		const uint32_t type = m(ring + r);
		if (type == 0x2abc00d4) {               /* these it does wait for */
			for (uint32_t k = 0; k < m(ring + r + 4); k += 8) DRAW_WRONG(m(fw_at(m(ring + r + 16 + k), 4)) != m(ring + r + 20 + k));
		}
		if (type == 0x2abc80cc) {
			DRAW_WRONG(m(ring + r + 20) - 0x40000000u != target);
			DRAW_WRONG(!fw.colour(cx + 0x1e0, ring + r + 16, m(ring + r + 4), true));
			return;
		}
		if (type == 0x2abc80cb) break;          /* the last command does it: it stores everything anyway */
		r = (r + 16 + m(ring + r + 4)) & mask;
	}
	DRAW_WRONG(m(ring + r) != 0x2abc80cb);
	draw_give(cx, target);
	draw.orders[draw.n_orders++ % 4096] = 3u << 28;
}

static bool
draw_sort(uint32_t cx, uint32_t body, uint32_t size)
{
	const uint32_t target = fw_at(m(body + 4), 0x100), own = fw_at(m(target + 0x58), 0x48), every = fw_at(m(target + 0x5c), 0x48);
	const uint32_t word = fw_at(m(body + 0xa0), 4);

	if (draw.asked != 0) return false;
	if (draw.need == 0) {
		draw.need = draw.want + 1;
		draw_check_target(cx, body, target, size, 176);
		draw_check_list(cx, own, true);
		draw_check_list(cx, every, draw.n_taken == 0);
		DRAW_WRONG(own == every || m(own + 0x18) != m(own + 0x20) || m(target + 0x6c) & 4);
		DRAW_WRONG(m(word) != m(body + 0xa4) || (m(word) & 1) || (draw.last_free == word && draw.last_id == m(cx + 0x6c)));
		DRAW_WRONG(draw_walk(cx, m64(body + 0x10), false, NULL) == 0 || draw_walk(cx, m64(body + 0x48), false, NULL) == 0 || draw_walk(cx, m64(body + 0x50), false, NULL) == 0);
		DRAW_WRONG(draw_walk(cx, m64(cx + 0xf0), false, NULL) == 0 || draw_walk(cx, m64(cx + 0xf8), false, NULL) == 0 || m(cx + 0x48) != 5000);
		draw.last_free = word;
		draw.last_id = m(cx + 0x6c);
	}
	for (;;) {
		draw.need -= draw_take(cx, every, draw.need);
		if (draw.need == 0) break;
		if (!draw.refused && m(every + 0x1c) != 0) {
			draw_ask(cx, every);
			return false;
		}
		draw.refused = false;
		draw.need -= draw_take(cx, own, draw.need);
		if (draw.need == 0) break;
		draw_spill(cx, target);
	}
	draw.refused = false;
	mem[(target + 0x6c) / 4] = (m(target + 0x6c) & ~0x1000u) | 4;
	draw.sorted++;
	draw.orders[draw.n_orders++ % 4096] = 1u << 28 | m(body);
	return true;
}

static bool
draw_colour(uint32_t cx, uint32_t body, uint32_t size, bool spill)
{
	const uint32_t target = fw_at(m(body + 4), 0x100);

	draw_check_target(cx, body, target, size, 592);
	DRAW_WRONG(draw_walk(cx, m64(body + 0x90), false, NULL) == 0 || draw_walk(cx, m64(cx + 0xf0), false, NULL) == 0 || draw_walk(cx, m64(cx + 0xf0) + 0x1fff, false, NULL) == 0);
	draw_give(cx, target);
	draw.orders[draw.n_orders++ % 4096] = (spill ? 3u : 2u) << 28 | m(body);
	if (spill) {
		draw.spilled++;
		return true;
	}
	if (m(target + 0x6c) & 0x800) {
		draw.discarded++;
	} else {
		DRAW_WRONG(!(m(target + 0x6c) & 4));
	}
	mem[(target + 0x6c) / 4] &= ~0x804u;
	draw.coloured++;
	return true;
}

static void
draw_there(const struct pvr_share *s, bool (*is_page)(uint64_t pa), uint32_t shift)
{
	memset(&draw, 0, sizeof(draw));
	draw.share = s;
	draw.is_page = is_page;
	draw.shift = shift;
	fw.sort = draw_sort;
	fw.colour = draw_colour;
	fw.answer = draw_answer;
}

#endif
